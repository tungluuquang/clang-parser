#include "IncludeExtractor.h"

#include "SourceUtils.h"

#include "clang/Lex/PPCallbacks.h"
#include "clang/Lex/Preprocessor.h"

#include <set>

namespace parser {

IncludeExtractor::IncludeExtractor(std::string filepath) : filepath_(std::move(filepath)) {}

IncludeExtractor::~IncludeExtractor() = default;

class IncludeExtractor::IncludeTracker : public clang::PPCallbacks {
public:
  IncludeTracker(clang::SourceManager &sm, std::string source_file)
      : sm_(sm), source_file_(std::move(source_file)) {}

  void InclusionDirective(clang::SourceLocation hash_loc, const clang::Token &include_token,
                          llvm::StringRef file_name, bool is_angled,
                          clang::CharSourceRange filename_range,
                          clang::OptionalFileEntryRef file, llvm::StringRef search_path,
                          llvm::StringRef relative_path, const clang::Module *imported,
                          clang::SrcMgr::CharacteristicKind file_kind) override {
    (void)include_token;
    (void)filename_range;
    (void)file;
    (void)search_path;
    (void)relative_path;
    (void)imported;
    (void)file_kind;

    const bool is_system = sm_.isInSystemHeader(hash_loc) || is_angled;
    const int64_t line = static_cast<int64_t>(sm_.getSpellingLineNumber(hash_loc));
    const std::string to_file = file_name.str();
    const std::string stable_id = stable_id_for_include(source_file_, to_file, line);

    llvm::json::Object inc;
    inc["from"] = source_file_;
    inc["path"] = to_file;
    inc["line"] = line;
    inc["kind"] = is_system ? "system" : "user";
    inc["angled"] = is_angled;
    inc["stable_id"] = stable_id;
    includes_.push_back(std::move(inc));

    nodes_.insert(to_file);
    nodes_.insert(source_file_);
    llvm::json::Object edge;
    edge["from"] = source_file_;
    edge["to"] = to_file;
    edge["line"] = line;
    edge["kind"] = is_system ? "system" : "user";
    edge["stable_id"] = stable_id;
    edges_.push_back(std::move(edge));
  }

  llvm::json::Array take_includes() { return std::move(includes_); }

  llvm::json::Object take_deps() {
    llvm::json::Object deps;
    llvm::json::Array nodes;
    for (const auto &node : nodes_) {
      llvm::json::Object obj;
      obj["path"] = node;
      nodes.push_back(std::move(obj));
    }
    deps["nodes"] = std::move(nodes);
    deps["edges"] = std::move(edges_);
    return deps;
  }

private:
  clang::SourceManager &sm_;
  std::string source_file_;
  llvm::json::Array includes_;
  llvm::json::Array edges_;
  std::set<std::string> nodes_;
};

void IncludeExtractor::on_begin_source_file(clang::CompilerInstance &ci) {
  auto tracker = std::make_unique<IncludeTracker>(ci.getSourceManager(), filepath_);
  tracker_ = tracker.get();
  ci.getPreprocessor().addPPCallbacks(std::move(tracker));
}

void IncludeExtractor::merge_into(llvm::json::Object &file_result) {
  if (!tracker_) {
    return;
  }
  file_result["includes"] = tracker_->take_includes();
  file_result["deps"] = tracker_->take_deps();
}

} // namespace parser