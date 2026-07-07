#pragma once

#include "ParserContext.h"

#include "clang/AST/ASTContext.h"
#include "clang/Frontend/CompilerInstance.h"

#include "llvm/Support/JSON.h"

#include <memory>
#include <string>
#include <vector>

namespace parser {

class IExtractor {
public:
  virtual ~IExtractor() = default;

  virtual std::string name() const = 0;
  virtual void on_begin_source_file(clang::CompilerInstance &ci) {}
  virtual void on_translation_unit(clang::ASTContext &ctx) {}
  virtual void merge_into(llvm::json::Object &file_result) = 0;
};

std::vector<std::string> default_extractor_names();
std::vector<std::string> parse_extractor_names(const std::string &spec);
bool is_extractor_enabled(const ParserContext &context, const std::string &name);

std::vector<std::unique_ptr<IExtractor>>
create_extractors(ParserContext &context, const std::string &filepath);

} // namespace parser