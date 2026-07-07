#include "SourceUtils.h"

#include "clang/AST/DeclCXX.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/Support/Path.h"

#include <algorithm>
#include <cctype>

namespace parser {

llvm::json::Object location_to_json(clang::ASTContext *ctx, clang::SourceLocation begin,
                                    clang::SourceLocation end) {
  llvm::json::Object loc_obj;
  if (!begin.isValid()) {
    return loc_obj;
  }

  clang::SourceManager &sm = ctx->getSourceManager();
  if (auto file_ref = sm.getFileEntryRefForID(sm.getFileID(begin))) {
    loc_obj["file"] = file_ref->getName().str();
  }

  clang::PresumedLoc presumed = sm.getPresumedLoc(begin);
  if (presumed.isValid()) {
    loc_obj["line"] = static_cast<int64_t>(presumed.getLine());
    loc_obj["column"] = static_cast<int64_t>(presumed.getColumn());
    loc_obj["offset"] = static_cast<int64_t>(sm.getFileOffset(begin));
  }

  clang::SourceLocation end_loc = end.isValid() ? end : begin;
  clang::PresumedLoc end_presumed = sm.getPresumedLoc(end_loc);
  if (end_presumed.isValid()) {
    loc_obj["end_line"] = static_cast<int64_t>(end_presumed.getLine());
    loc_obj["end_column"] = static_cast<int64_t>(end_presumed.getColumn());
  }

  return loc_obj;
}

bool is_user_location(clang::ASTContext *ctx, clang::SourceLocation loc) {
  if (!loc.isValid()) {
    return false;
  }
  clang::FullSourceLoc full(loc, ctx->getSourceManager());
  return full.isValid() && !full.isInSystemHeader();
}

bool is_anonymous_name(llvm::StringRef name) {
  if (name.empty()) {
    return true;
  }
  return name.contains("anonymous") || name.contains("(unnamed") ||
         name.contains("(anonymous");
}

bool should_skip_decl(llvm::StringRef name, bool include_anonymous) {
  if (include_anonymous) {
    return false;
  }
  return is_anonymous_name(name);
}

std::string get_function_kind(const clang::FunctionDecl *decl) {
  if (llvm::isa<clang::CXXConstructorDecl>(decl)) {
    return "constructor";
  }
  if (llvm::isa<clang::CXXDestructorDecl>(decl)) {
    return "destructor";
  }
  if (llvm::isa<clang::CXXConversionDecl>(decl)) {
    return "conversion_operator";
  }
  if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(decl)) {
    if (method->isVirtual()) {
      return "virtual_method";
    }
    return "method";
  }
  if (decl->isOverloadedOperator()) {
    return "operator";
  }
  if (decl->getDeclContext()->isFunctionOrMethod()) {
    return "local_function";
  }
  return "function";
}

std::string sanitize_filename(llvm::StringRef name) {
  std::string safe = name.str();
  for (char &ch : safe) {
    if (!std::isalnum(static_cast<unsigned char>(ch)) && ch != '_' && ch != '-' && ch != '.') {
      ch = '_';
    }
  }
  return safe;
}

} // namespace parser