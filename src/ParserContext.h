#pragma once

#include "Errors.h"

#include "llvm/Support/JSON.h"

#include <chrono>
#include <string>
#include <vector>

namespace parser {

struct PathRemap {
  std::string from_prefix;
  std::string to_prefix;

  bool empty() const { return from_prefix.empty() || to_prefix.empty(); }
};

class ParserContext {
public:
  std::string cache_dir = "./output/ast";
  std::string output_dir;          // root dir for separated output artifacts
  std::string cfg_output_dir;
  std::string index_output_dir;
  std::string target_function;
  std::string resource_dir;
  PathRemap path_remap;
  std::string parser_version = "1.4.0";
  std::string schema_version = "1.0";
  std::string project_id;
  std::string pch_file;
  std::string pch_hash;
  std::string llvm_version;
  std::string environment_id;
  bool cfg_all = true;
  std::string cfg_engine = "clang";
  std::string cfg_coverage = "branch";
  bool include_anonymous = false;
  bool full_ast = false;
  // Khi true, bỏ qua AST cache/PCH và parse trực tiếp source files.
  bool no_cache = false;
  std::vector<std::string> enabled_extractors;

  std::chrono::steady_clock::time_point started_at = std::chrono::steady_clock::now();
  std::vector<std::string> source_files;
  std::vector<std::string> compile_args;

  llvm::json::Array results;
  ErrorCollector errors;

  std::string remap_path(const std::string &path) const;
  bool should_build_cfg_for(const std::string &qualified_name) const;
};

} // namespace parser