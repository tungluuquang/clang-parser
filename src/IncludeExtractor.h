#pragma once

#include "IExtractor.h"

namespace parser {

class IncludeExtractor : public IExtractor {
public:
  explicit IncludeExtractor(std::string filepath);
  ~IncludeExtractor() override;

  std::string name() const override { return "includes"; }
  void on_begin_source_file(clang::CompilerInstance &ci) override;
  void merge_into(llvm::json::Object &file_result) override;

private:
  class IncludeTracker;
  std::string filepath_;
  IncludeTracker *tracker_ = nullptr;
};

} // namespace parser