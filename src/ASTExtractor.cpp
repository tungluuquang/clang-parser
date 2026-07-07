#include "ASTExtractor.h"

#include "IExtractor.h"

#include "clang/Frontend/ASTConsumers.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/FrontendAction.h"

namespace parser {

class ParseConsumer : public clang::ASTConsumer {
public:
  ParseConsumer(std::string filepath, ParserContext &context,
                std::vector<std::unique_ptr<IExtractor>> extractors)
      : filepath_(std::move(filepath)), context_(context),
        extractors_(std::move(extractors)) {}

  void HandleTranslationUnit(clang::ASTContext &ctx) override {
    for (const auto &extractor : extractors_) {
      extractor->on_translation_unit(ctx);
    }

    llvm::json::Object root;
    root["file"] = filepath_;
    root["extractors"] = enabled_extractor_names(context_);
    for (const auto &extractor : extractors_) {
      extractor->merge_into(root);
    }
    context_.results.push_back(std::move(root));
  }

private:
  static llvm::json::Array enabled_extractor_names(const ParserContext &context) {
    llvm::json::Array names;
    for (const auto &name : context.enabled_extractors) {
      names.push_back(name);
    }
    return names;
  }

  std::string filepath_;
  ParserContext &context_;
  std::vector<std::unique_ptr<IExtractor>> extractors_;
};

class ParseAction : public clang::ASTFrontendAction {
public:
  explicit ParseAction(ParserContext &context) : context_(context) {}

  bool BeginSourceFileAction(clang::CompilerInstance &ci) override {
    const std::string filepath = getCurrentFile().str();
    extractors_ = create_extractors(context_, filepath);
    for (const auto &extractor : extractors_) {
      extractor->on_begin_source_file(ci);
    }
    return true;
  }

  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &ci, llvm::StringRef file) override {
    (void)ci;
    return std::make_unique<ParseConsumer>(file.str(), context_, std::move(extractors_));
  }

private:
  ParserContext &context_;
  std::vector<std::unique_ptr<IExtractor>> extractors_;
};

std::unique_ptr<clang::FrontendAction> create_parse_action(ParserContext &context) {
  return std::make_unique<ParseAction>(context);
}

} // namespace parser