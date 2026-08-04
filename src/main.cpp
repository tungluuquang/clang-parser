#include "ASTExtractor.h"
#include "CLI.h"
#include "ClangResource.h"
#include "CompilationService.h"
#include "JSONSerializer.h"
#include "OutputIndex.h"
#include "OutputWriter.h"
#include "ParserContext.h"

#include "clang/Tooling/CommonOptionsParser.h"

#include "llvm/Config/llvm-config.h"
#include "llvm/Support/raw_ostream.h"

#include <chrono>
#include <ctime>
#include <iostream>
#include <iomanip>
#include <sstream>

namespace {

std::string utc_timestamp() {
  auto now = std::chrono::system_clock::now();
  std::time_t t = std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
  gmtime_r(&t, &tm);
  std::ostringstream os;
  os << std::put_time(&tm, "%Y-%m-%dT%H:%M:%SZ");
  return os.str();
}

} // namespace

int main(int argc, const char **argv) {
  auto expected_parser = clang::tooling::CommonOptionsParser::create(
      argc, argv, parser::ToolCategory);
  if (!expected_parser) {
    llvm::errs() << expected_parser.takeError();
    return 1;
  }

  parser::ParserContext context;
  parser::populate_context(context);
  context.resource_dir = parser::detect_clang_resource_dir();
  context.llvm_version = LLVM_VERSION_STRING;

  parser::CompilationService service(context);
  int result = service.run(expected_parser.get());

  auto ended_at = std::chrono::steady_clock::now();
  auto duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
      ended_at - context.started_at);

  llvm::json::Object metadata;
  metadata["schema_version"] = context.schema_version;
  metadata["parser_version"] = context.parser_version;
  metadata["project_id"] = context.project_id;
  metadata["llvm_version"] = context.llvm_version;
  metadata["environment_id"] = context.environment_id;
  metadata["timestamp"] = utc_timestamp();
  metadata["duration_ms"] = static_cast<int64_t>(duration_ms.count());
  metadata["files_parsed"] = static_cast<int64_t>(context.results.size());
  metadata["errors"] = static_cast<int64_t>(context.errors.errors().size());
  metadata["target_function"] = context.target_function;
  metadata["cfg_all"] = context.cfg_all;
  metadata["cfg_engine"] = context.cfg_engine;
  metadata["cfg_coverage"] = context.cfg_coverage;
  metadata["full_ast"] = context.full_ast;

  llvm::json::Array enabled_extractors;
  for (const auto &name : context.enabled_extractors) {
    enabled_extractors.push_back(name);
  }
  metadata["enabled_extractors"] = std::move(enabled_extractors);

  llvm::json::Array compile_args;
  for (const auto &arg : context.compile_args) {
    compile_args.push_back(arg);
  }
  metadata["compile_args"] = std::move(compile_args);

  llvm::json::Array source_files;
  for (const auto &file : context.source_files) {
    source_files.push_back(file);
  }
  metadata["source_files"] = std::move(source_files);

  // ── Output: separated files (preferred) or stdout envelope (fallback) ──
  if (!context.output_dir.empty()) {
    // Separated-output mode: write named artifact files into output_dir.
    // Each concern gets its own file: symbols.json, cfg.json, diagnostics.json,
    // includes.json, macros.json, metadata.json, index.json
    parser::write_separated_outputs(context, metadata, context.output_dir);
    // Emit a compact status line to stdout so the caller can sanity-check
    llvm::json::Object status;
    status["ok"] = (result == 0);
    status["output_dir"] = context.output_dir;
    status["files_parsed"] = static_cast<int64_t>(context.results.size());
    std::cout << parser::serialize_pretty(llvm::json::Value(std::move(status))) << "\n";
  } else {
    // Legacy stdout-envelope mode (used by integration tests & manual runs)
    llvm::json::Object index = parser::build_output_index(context, metadata);
    parser::write_output_index(context, metadata);

    llvm::json::Object envelope;
    envelope["metadata"] = llvm::json::Object(metadata);
    envelope["index"] = std::move(index);
    envelope["results"] = std::move(context.results);

    std::cout << parser::serialize_pretty(llvm::json::Value(std::move(envelope))) << "\n";
  }

  return result;
}