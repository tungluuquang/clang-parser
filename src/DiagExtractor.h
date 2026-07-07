#pragma once

#include "IExtractor.h"

namespace parser {

class DiagExtractor : public IExtractor {
public:
  ~DiagExtractor() override;

  std::string name() const override { return "diags"; }
  void on_begin_source_file(clang::CompilerInstance &ci) override;
  void merge_into(llvm::json::Object &file_result) override;

private:
  class DiagCollector;
  DiagCollector *collector_ = nullptr;
};

} // namespace parser