#pragma once

#include "ParserContext.h"

#include "clang/Tooling/CommonOptionsParser.h"

namespace parser {

class CompilationService {
public:
  explicit CompilationService(ParserContext &context);

  int run(clang::tooling::CommonOptionsParser &options_parser);

private:
  ParserContext &context_;

  std::vector<std::string>
  resolve_compile_args(clang::tooling::CompilationDatabase &compilations,
                       const std::string &source_path);
  bool ensure_ast_cache(clang::tooling::CompilationDatabase &compilations,
                        const std::string &source_path, std::string &ast_path_out);
  int parse_ast_files(const std::vector<std::string> &ast_files);
};

} // namespace parser