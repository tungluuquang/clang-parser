#include "CLI.h"

#include "IExtractor.h"

#include "clang/Tooling/CommonOptionsParser.h"

#include <cstdlib>

namespace parser {

llvm::cl::OptionCategory ToolCategory("clang-parser options");
llvm::cl::extrahelp CommonHelp(clang::tooling::CommonOptionsParser::HelpMessage);

llvm::cl::opt<std::string> TargetFunction(
    "func",
    llvm::cl::desc("Only generate CFG for the specified function (fully qualified name)"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> OutputDir(
    "output-dir",
    llvm::cl::desc("Root directory for separated output artifacts (symbols.json, cfg.json, etc.)"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> CfgOutputDir(
    "cfg-out",
    llvm::cl::desc("Directory to write the individual function CFG JSON files"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> IndexOutputDir(
    "index-out",
    llvm::cl::desc("Directory to write the unified parse index.json"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> CacheOutputDir(
    "cache-dir",
    llvm::cl::desc("Directory to save the serialized AST (.ast) cache files"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<bool> NoCache(
    "no-cache",
    llvm::cl::desc("Skip the AST cache/PCH step and parse source files directly"),
    llvm::cl::init(false),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> PathRemapOption(
    "path-remap",
    llvm::cl::desc("Remap source paths as FROM:TO (also reads PARSER_PATH_REMAP env)"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<bool> CfgAll(
    "cfg-all",
    llvm::cl::desc("Build CFG for all functions when -func is not set"),
    llvm::cl::init(true),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> CfgEngine(
    "cfg-engine",
    llvm::cl::desc("CFG builder engine: clang (default) or custom"),
    llvm::cl::init("clang"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> CfgCoverage(
    "cfg-coverage",
    llvm::cl::desc("Coverage CFG shape for custom engine: branch or mcdc"),
    llvm::cl::init("branch"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<bool> IncludeAnonymous(
    "include-anonymous",
    llvm::cl::desc("Include anonymous/unnamed AST entities in output"),
    llvm::cl::init(false),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<bool> FullAst(
    "full-ast",
    llvm::cl::desc("Serialize the complete function body AST (unlimited depth) into "
                   "functions[].body for functions matching -func (or all when -func is unset)"),
    llvm::cl::init(false),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> ProjectId(
    "project-id",
    llvm::cl::desc("Project identifier for cache partitioning and metadata"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> PchFile(
    "pch-file",
    llvm::cl::desc("Precompiled header (.pch) to include when building AST cache"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> EnvironmentId(
    "env-id",
    llvm::cl::desc("Environment identifier for partition and validity checks"),
    llvm::cl::cat(ToolCategory));

llvm::cl::opt<std::string> ExtractorsOption(
    "extractors",
    llvm::cl::desc("Comma-separated extractor plugins: cursor,includes,macros,diags"),
    llvm::cl::cat(ToolCategory));

static bool parse_path_remap(const std::string &value, parser::PathRemap &remap) {
  auto pos = value.find(':');
  if (pos == std::string::npos || pos == 0 || pos == value.size() - 1) {
    return false;
  }
  remap.from_prefix = value.substr(0, pos);
  remap.to_prefix = value.substr(pos + 1);
  return true;
}

void populate_context(ParserContext &context) {
  if (!OutputDir.empty()) {
    context.output_dir = OutputDir.getValue();
  }
  if (!CacheOutputDir.empty()) {
    context.cache_dir = CacheOutputDir.getValue();
  }
  if (!CfgOutputDir.empty()) {
    context.cfg_output_dir = CfgOutputDir.getValue();
  }
  if (!IndexOutputDir.empty()) {
    context.index_output_dir = IndexOutputDir.getValue();
  } else if (!CfgOutputDir.empty()) {
    context.index_output_dir = CfgOutputDir.getValue();
  }
  if (!TargetFunction.empty()) {
    context.target_function = TargetFunction.getValue();
  }
  context.cfg_all = CfgAll;
  context.cfg_engine = CfgEngine.getValue();
  context.cfg_coverage = CfgCoverage.getValue();
  context.include_anonymous = IncludeAnonymous;
  context.full_ast = FullAst;
  context.no_cache = NoCache;
  if (!ProjectId.empty()) {
    context.project_id = ProjectId.getValue();
  }
  if (!PchFile.empty()) {
    context.pch_file = PchFile.getValue();
  }
  if (!EnvironmentId.empty()) {
    context.environment_id = EnvironmentId.getValue();
  }
  context.enabled_extractors = parse_extractor_names(ExtractorsOption.getValue());

  std::string remap_value;
  if (!PathRemapOption.empty()) {
    remap_value = PathRemapOption.getValue();
  } else if (const char *env = std::getenv("PARSER_PATH_REMAP")) {
    remap_value = env;
  }

  if (!remap_value.empty()) {
    parse_path_remap(remap_value, context.path_remap);
  }
}

} // namespace parser