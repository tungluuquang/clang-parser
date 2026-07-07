#pragma once

#include "IExtractor.h"

#include "NodeRegistry.h"

namespace parser {

class CursorExtractor : public IExtractor {
public:
  CursorExtractor(ParserContext &context, std::string filepath);
  ~CursorExtractor() override;

  std::string name() const override { return "cursor"; }
  void on_translation_unit(clang::ASTContext &ctx) override;
  void merge_into(llvm::json::Object &file_result) override;

private:
  class ParseVisitor;
  ParserContext &context_;
  std::string filepath_;
  NodeRegistry registry_;
  std::unique_ptr<ParseVisitor> visitor_;
};

} // namespace parser