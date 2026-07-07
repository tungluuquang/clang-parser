#include "MacroExtractor.h"

#include "SourceUtils.h"

#include "clang/Lex/MacroInfo.h"
#include "clang/Lex/PPCallbacks.h"
#include "clang/Lex/Preprocessor.h"

namespace parser {

namespace {

bool is_user_macro(const clang::IdentifierInfo *id, const clang::MacroInfo *info,
                   clang::SourceManager &sm) {
  if (!id || !info || info->isBuiltinMacro()) {
    return false;
  }
  llvm::StringRef name = id->getName();
  if (name.startswith("__")) {
    return false;
  }
  if (info->getDefinitionLoc().isValid() && sm.isInSystemHeader(info->getDefinitionLoc())) {
    return false;
  }
  return true;
}

} // namespace

MacroExtractor::~MacroExtractor() = default;

class MacroExtractor::MacroTracker : public clang::PPCallbacks {
public:
  explicit MacroTracker(clang::SourceManager &sm) : sm_(sm) {}

  void MacroDefined(const clang::Token &macro_name_tok, const clang::MacroDirective *directive) override {
    if (!directive) {
      return;
    }
    const clang::MacroInfo *info = directive->getMacroInfo();
    if (!is_user_macro(macro_name_tok.getIdentifierInfo(), info, sm_)) {
      return;
    }

    const std::string name = macro_name_tok.getIdentifierInfo()->getName().str();
    const clang::SourceLocation loc = macro_name_tok.getLocation();
    const std::string file = sm_.getFilename(loc).str();
    const int64_t line = static_cast<int64_t>(sm_.getSpellingLineNumber(loc));

    llvm::json::Object obj;
    obj["name"] = name;
    obj["line"] = line;
    obj["file"] = file;
    obj["is_function_like"] = info->isFunctionLike();
    obj["stable_id"] = stable_id_for_macro_def(name, file, line, loc, sm_);
    definitions_.push_back(std::move(obj));
  }

  void MacroExpands(const clang::Token &macro_name_tok, const clang::MacroDefinition &definition,
                    clang::SourceRange range, const clang::MacroArgs *args) override {
    (void)definition;
    (void)args;

    const std::string name = macro_name_tok.getIdentifierInfo()->getName().str();
    const clang::SourceLocation loc = range.getBegin();
    const std::string file = sm_.getFilename(loc).str();
    const int64_t line = static_cast<int64_t>(sm_.getSpellingLineNumber(loc));

    llvm::json::Object obj;
    obj["name"] = name;
    obj["line"] = line;
    obj["file"] = file;
    obj["stable_id"] = stable_id_for_macro_expand(name, file, line);
    expansions_.push_back(std::move(obj));
  }

  llvm::json::Object take_macros() {
    llvm::json::Object macros;
    macros["definitions"] = std::move(definitions_);
    macros["expansions"] = std::move(expansions_);
    return macros;
  }

private:
  clang::SourceManager &sm_;
  llvm::json::Array definitions_;
  llvm::json::Array expansions_;
};

void MacroExtractor::on_begin_source_file(clang::CompilerInstance &ci) {
  preprocessor_ = &ci.getPreprocessor();
  source_manager_ = &ci.getSourceManager();
  auto tracker = std::make_unique<MacroTracker>(ci.getSourceManager());
  tracker_ = tracker.get();
  ci.getPreprocessor().addPPCallbacks(std::move(tracker));
}

void MacroExtractor::collect_from_preprocessor(llvm::json::Array &definitions) {
  if (!preprocessor_ || !source_manager_) {
    return;
  }

  for (const auto &macro : preprocessor_->macros()) {
    const clang::IdentifierInfo *id = macro.first;
    const clang::MacroDirective *directive = macro.second.getLatest();
    const clang::MacroInfo *info = directive ? directive->getMacroInfo() : nullptr;
    if (!is_user_macro(id, info, *source_manager_)) {
      continue;
    }

    const std::string name = id->getName().str();
    const clang::SourceLocation loc = info->getDefinitionLoc();

    llvm::json::Object obj;
    obj["name"] = name;
    if (loc.isValid()) {
      const std::string file = source_manager_->getFilename(loc).str();
      const int64_t line = static_cast<int64_t>(source_manager_->getSpellingLineNumber(loc));
      obj["line"] = line;
      obj["file"] = file;
      obj["stable_id"] = stable_id_for_macro_def(name, file, line, loc, *source_manager_);
    } else {
      obj["stable_id"] = stable_id_for_macro_def(name, "", 0, loc, *source_manager_);
    }
    obj["is_function_like"] = info->isFunctionLike();
    definitions.push_back(std::move(obj));
  }
}

void MacroExtractor::merge_into(llvm::json::Object &file_result) {
  llvm::json::Object macros;
  if (tracker_) {
    macros = tracker_->take_macros();
  } else {
    macros["definitions"] = llvm::json::Array{};
    macros["expansions"] = llvm::json::Array{};
  }

  llvm::json::Array *definitions = macros.getArray("definitions");
  if (!definitions || definitions->empty()) {
    llvm::json::Array fallback_definitions;
    collect_from_preprocessor(fallback_definitions);
    macros["definitions"] = std::move(fallback_definitions);
  }

  file_result["macros"] = std::move(macros);
}

} // namespace parser