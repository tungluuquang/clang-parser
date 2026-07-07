#pragma once

#include "IExtractor.h"

namespace clang {
class Preprocessor;
class SourceManager;
} // namespace clang

namespace parser {

class MacroExtractor : public IExtractor {
public:
  ~MacroExtractor() override;

  std::string name() const override { return "macros"; }
  void on_begin_source_file(clang::CompilerInstance &ci) override;
  void merge_into(llvm::json::Object &file_result) override;

private:
  class MacroTracker;
  void collect_from_preprocessor(llvm::json::Array &definitions);

  MacroTracker *tracker_ = nullptr;
  clang::Preprocessor *preprocessor_ = nullptr;
  clang::SourceManager *source_manager_ = nullptr;
};

} // namespace parser