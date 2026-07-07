#include "DiagExtractor.h"

#include "clang/Basic/Diagnostic.h"

namespace parser {

DiagExtractor::~DiagExtractor() = default;

class DiagExtractor::DiagCollector : public clang::DiagnosticConsumer {
public:
  DiagCollector(clang::DiagnosticConsumer *chain, clang::SourceManager &sm)
      : chain_(chain), sm_(sm) {}

  void HandleDiagnostic(clang::DiagnosticsEngine::Level level,
                        const clang::Diagnostic &info) override {
    if (level != clang::DiagnosticsEngine::Ignored) {
      llvm::SmallString<256> message;
      info.FormatDiagnostic(message);

      llvm::json::Object diag;
      diag["severity"] = severity_name(level);
      diag["message"] = message.str().str();
      if (info.getLocation().isValid()) {
        diag["file"] = sm_.getFilename(info.getLocation()).str();
        diag["line"] = static_cast<int64_t>(sm_.getSpellingLineNumber(info.getLocation()));
        diag["column"] = static_cast<int64_t>(sm_.getSpellingColumnNumber(info.getLocation()));
      }
      diagnostics_.push_back(std::move(diag));
    }

    if (chain_) {
      chain_->HandleDiagnostic(level, info);
    }
  }

  llvm::json::Array take_diagnostics() { return std::move(diagnostics_); }

private:
  static const char *severity_name(clang::DiagnosticsEngine::Level level) {
    switch (level) {
    case clang::DiagnosticsEngine::Warning:
      return "warning";
    case clang::DiagnosticsEngine::Error:
    case clang::DiagnosticsEngine::Fatal:
      return "error";
    case clang::DiagnosticsEngine::Remark:
      return "remark";
    case clang::DiagnosticsEngine::Note:
      return "note";
    default:
      return "unknown";
    }
  }

  clang::DiagnosticConsumer *chain_;
  clang::SourceManager &sm_;
  llvm::json::Array diagnostics_;
};

void DiagExtractor::on_begin_source_file(clang::CompilerInstance &ci) {
  auto collector = std::make_unique<DiagCollector>(
      ci.getDiagnostics().getClient(), ci.getSourceManager());
  collector_ = collector.get();
  ci.getDiagnostics().setClient(collector.release(), true);
}

void DiagExtractor::merge_into(llvm::json::Object &file_result) {
  if (!collector_) {
    return;
  }
  file_result["diagnostics"] = collector_->take_diagnostics();
}

} // namespace parser