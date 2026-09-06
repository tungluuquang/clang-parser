#include "CompilationService.h"

#include "ASTCache.h"
#include "ASTExtractor.h"
#include "PathUtils.h"

#include "clang/Basic/Diagnostic.h"
#include "clang/Frontend/FrontendActions.h"
#include "clang/Tooling/ArgumentsAdjusters.h"
#include "clang/Tooling/Tooling.h"

#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

namespace parser {

class CollectingDiagnosticConsumer : public clang::DiagnosticConsumer {
public:
  std::string take_messages() { return std::exchange(messages_, {}); }

  void HandleDiagnostic(clang::DiagnosticsEngine::Level level,
                        const clang::Diagnostic &info) override {
    if (level == clang::DiagnosticsEngine::Ignored) {
      return;
    }

    llvm::SmallString<256> message;
    info.FormatDiagnostic(message);
    messages_.append(message.str());
    messages_.push_back('\n');
  }

private:
  std::string messages_;
};

static clang::tooling::ArgumentsAdjuster
make_path_remap_adjuster(const PathRemap &remap) {
  if (remap.empty()) {
    return [](const clang::tooling::CommandLineArguments &args, llvm::StringRef) {
      return args;
    };
  }

  return [remap](const clang::tooling::CommandLineArguments &args, llvm::StringRef) {
    clang::tooling::CommandLineArguments adjusted;
    adjusted.reserve(args.size());
    for (const std::string &arg : args) {
      if (arg.size() >= remap.from_prefix.size() &&
          arg.compare(0, remap.from_prefix.size(), remap.from_prefix) == 0) {
        adjusted.push_back(remap.to_prefix + arg.substr(remap.from_prefix.size()));
      } else {
        adjusted.push_back(arg);
      }
    }
    return adjusted;
  };
}

static clang::tooling::ArgumentsAdjuster make_emit_ast_adjuster(
    const std::string &ast_path, const std::string &resource_dir,
    const std::vector<std::string> &fallback_language_args,
    const std::string &pch_file) {
  return [ast_path, resource_dir, fallback_language_args,
          pch_file](const clang::tooling::CommandLineArguments &args,
                    llvm::StringRef filename) {
    clang::tooling::CommandLineArguments adjusted;
    if (args.empty()) {
      return adjusted;
    }

    adjusted.push_back(args[0]);
    adjusted.push_back("-emit-ast");
    adjusted.push_back("-o");
    adjusted.push_back(ast_path);
    if (!pch_file.empty() && llvm::sys::fs::exists(pch_file)) {
      adjusted.push_back("-include-pch");
      adjusted.push_back(pch_file);
    }
    if (!resource_dir.empty()) {
      adjusted.push_back("-resource-dir");
      adjusted.push_back(resource_dir);
    }
    adjusted.push_back("-Wno-everything");

    // LibTooling does NOT auto-bootstrap the standard library & system header
    // search paths the way the clang++ driver does. Import the exact set that
    // `clang++ -E -v` reports so `#include <initializer_list>` etc. resolve.
    // These are -isystem so project -I flags (verified from the compile DB or
    // the per-file fallback) still take precedence.
    const auto sys_includes = system_include_args();
    adjusted.insert(adjusted.end(), sys_includes.begin(), sys_includes.end());

    bool has_language = false;
    bool skip_next = false;
    for (size_t i = 1; i < args.size(); ++i) {
      if (skip_next) {
        skip_next = false;
        continue;
      }
      if (args[i] == "-o") {
        skip_next = true;
        continue;
      }
      if (args[i] == "-c" || args[i] == "-fsyntax-only" || args[i] == "-S") {
        continue;
      }
      if (args[i] == "-x") {
        has_language = true;
      }
      adjusted.push_back(args[i]);
    }

    if (!has_language && !fallback_language_args.empty()) {
      for (const auto &lang_arg : fallback_language_args) {
        adjusted.push_back(lang_arg);
      }
    }

    (void)filename;
    return adjusted;
  };
}

CompilationService::CompilationService(ParserContext &context) : context_(context) {}

std::vector<std::string>
CompilationService::resolve_compile_args(clang::tooling::CompilationDatabase &compilations,
                                         const std::string &source_path) {
  std::string lookup_path = context_.remap_path(source_path);
  auto commands = compilations.getCompileCommands(lookup_path);
  if (commands.empty()) {
    commands = compilations.getCompileCommands(source_path);
  }
  if (commands.empty()) {
    return {};
  }
  return commands.front().CommandLine;
}

bool CompilationService::ensure_ast_cache(clang::tooling::CompilationDatabase &compilations,
                                          const std::string &source_path,
                                          std::string &ast_path_out) {
  std::vector<std::string> compile_args = resolve_compile_args(compilations, source_path);
  std::string command_hash = command_hash_from_args(compile_args);

  std::string ast_filename = cache_filename(source_path, command_hash);
  // Absolute cache path: the frontend -o for the .ast resolves relative paths
  // against a different cwd inside ClangTool, so a relative cache-dir silently
  // produced no .ast file (only .meta). Canonicalize here.
  llvm::SmallString<256> cache_abs(context_.cache_dir);
  llvm::sys::fs::make_absolute(cache_abs);
  std::string ast_path = std::string(cache_abs) + "/" + ast_filename;
  std::string failed_path = failed_path_for(ast_path);
  ast_path_out = ast_path;

  if (is_cache_valid(source_path, ast_path, command_hash, context_.pch_hash,
                     context_.parser_version, context_.environment_id)) {
    return true;
  }

  if (is_failed_cache_valid(source_path, failed_path, command_hash)) {
    auto record = read_failed_record(failed_path);
    ParserError error;
    error.kind = ErrorKind::CompileError;
    error.source_path = source_path;
    error.exit_code = record ? record->exit_code : 1;
    error.stderr_output = record ? record->stderr_output : "previous compile failure";
    error.message = "Skipped cached compile failure for " + source_path;
    context_.errors.add(std::move(error));
    return false;
  }

  if (is_compiler_generated_stub(source_path)) {
    ParserError error;
    error.kind = ErrorKind::CompileError;
    error.source_path = source_path;
    error.message = "Skipped compiler-generated stub file";
    context_.errors.add(std::move(error));
    return false;
  }

  std::error_code ec = llvm::sys::fs::create_directories(context_.cache_dir);
  if (ec) {
    ParserError error;
    error.kind = ErrorKind::IOError;
    error.source_path = source_path;
    error.message = "Failed to create cache directory: " + ec.message();
    context_.errors.add(std::move(error));
    return false;
  }

  llvm::errs() << "  [Cache] Compiling AST cache for: "
               << llvm::sys::path::filename(source_path) << "\n";

  std::vector<std::string> single_source = {context_.remap_path(source_path)};
  clang::tooling::ClangTool build_tool(compilations, single_source);
  build_tool.appendArgumentsAdjuster(make_path_remap_adjuster(context_.path_remap));
  build_tool.appendArgumentsAdjuster(make_emit_ast_adjuster(
      ast_path, context_.resource_dir, language_args(source_path),
      context_.pch_file));

  CollectingDiagnosticConsumer diagnostics;
  build_tool.setDiagnosticConsumer(&diagnostics);

  int build_result =
      build_tool.run(clang::tooling::newFrontendActionFactory<clang::GeneratePCHAction>().get());
  std::string diagnostic_output = diagnostics.take_messages();

  if (build_result != 0) {
    FailedCacheRecord record;
    record.source_path = source_path;
    record.command_hash = command_hash;
    record.stderr_output = diagnostic_output;
    record.exit_code = build_result;
    get_file_mtime(source_path, record.source_mtime);
    write_failed_record(failed_path, record);

    ParserError error;
    error.kind = ErrorKind::CompileError;
    error.source_path = source_path;
    error.exit_code = build_result;
    error.stderr_output = diagnostic_output;
    error.message = "Failed to compile AST for " + source_path;
    context_.errors.add(std::move(error));
    llvm::errs() << "Warning: Failed to compile AST for: " << source_path << "\n";
    return false;
  }

  llvm::sys::fs::remove(failed_path);

  CacheMeta meta;
  meta.source_path = source_path;
  meta.command_hash = command_hash;
  meta.pch_hash = context_.pch_hash;
  meta.parser_version = context_.parser_version;
  meta.environment_id = context_.environment_id;
  get_file_mtime(source_path, meta.source_mtime);
  write_cache_meta(meta_path_for(ast_path), meta);
  return true;
}

class ParseActionFactory : public clang::tooling::FrontendActionFactory {
public:
  explicit ParseActionFactory(ParserContext &context) : context_(context) {}

  std::unique_ptr<clang::FrontendAction> create() override {
    return create_parse_action(context_);
  }

private:
  ParserContext &context_;
};

int CompilationService::parse_ast_files(const std::vector<std::string> &ast_files) {
  if (ast_files.empty()) {
    return 0;
  }

  llvm::errs() << "  [Cache] Parsing using " << ast_files.size()
               << " precompiled AST files...\n";

  clang::tooling::FixedCompilationDatabase dummy_db(".", std::vector<std::string>());
  clang::tooling::ClangTool final_tool(dummy_db, ast_files);
  // parse_ast_files cũng cần system include headers (cho extractors xử lý
  // #include directives), dù .ast đã được build với PCH adjuster.
  final_tool.appendArgumentsAdjuster(
      [](const clang::tooling::CommandLineArguments &args,
         llvm::StringRef) {
        clang::tooling::CommandLineArguments adjusted = args;
        auto sys = system_include_args();
        adjusted.insert(adjusted.end(), sys.begin(), sys.end());
        return adjusted;
      });
  ParseActionFactory factory(context_);
  return final_tool.run(&factory);
}

int CompilationService::run(clang::tooling::CommonOptionsParser &options_parser) {
  auto &compilations = options_parser.getCompilations();
  std::vector<std::string> ast_files;
  std::vector<std::string> source_paths = options_parser.getSourcePathList();
  context_.source_files = source_paths;

  // Bỏ PCH/AST-cache: parse source files trực tiếp bằng parser action (giống
  // clang++ driver). Tránh lỗi đọc lại .ast qua FixedCompilationDatabase và
  // tránh cả việc giữ toàn bộ AST native trong bộ nhớ qua 2 pass.
  if (context_.no_cache) {
    clang::tooling::ClangTool direct_tool(compilations, source_paths);
    direct_tool.appendArgumentsAdjuster(make_path_remap_adjuster(context_.path_remap));
    // LibTooling không tự thêm standard library / system header paths như
    // clang++ driver. Import chúng (dạng -isystem) để #include <initializer_list>,
    // <vector>, ... resolve được.
    direct_tool.appendArgumentsAdjuster(
        [](const clang::tooling::CommandLineArguments &args, llvm::StringRef) {
          clang::tooling::CommandLineArguments adjusted = args;
          auto sys = system_include_args();
          adjusted.insert(adjusted.end(), sys.begin(), sys.end());
          return adjusted;
        });
    ParseActionFactory factory(context_);
    int result = direct_tool.run(&factory);

    if (context_.errors.has_compile_errors()) {
      llvm::errs() << "WARNING: Some files failed during parse/compile.\n";
    }
    return result;
  }

  for (const auto &src : source_paths) {
    if (!llvm::StringRef(src).ends_with(".ast") && context_.compile_args.empty()) {
      context_.compile_args = resolve_compile_args(compilations, src);
    }
    if (llvm::StringRef(src).ends_with(".ast")) {
      ast_files.push_back(src);
      continue;
    }

    std::string ast_path;
    if (ensure_ast_cache(compilations, src, ast_path)) {
      ast_files.push_back(ast_path);
    }
  }

  int result = parse_ast_files(ast_files);

  if (context_.errors.has_compile_errors()) {
    llvm::errs() << "WARNING: Some files failed during parse/compile.\n";
  }

  return result;
}

} // namespace parser