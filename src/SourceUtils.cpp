#include "SourceUtils.h"

#include "clang/AST/DeclCXX.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Index/USRGeneration.h"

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

std::string usr_for_decl(const clang::Decl *decl) {
  if (!decl) {
    return {};
  }
  llvm::SmallString<256> buffer;
  // true means the generated USR should be ignored.
  if (clang::index::generateUSRForDecl(decl, buffer)) {
    return {};
  }
  return std::string(buffer);
}

std::string usr_for_macro(llvm::StringRef name, clang::SourceLocation loc,
                          const clang::SourceManager &sm) {
  if (!loc.isValid()) {
    return {};
  }
  llvm::SmallString<256> buffer;
  if (clang::index::generateUSRForMacro(name, loc, sm, buffer)) {
    return {};
  }
  return std::string(buffer);
}

void attach_decl_usr(llvm::json::Object &obj, const clang::Decl *decl) {
  if (std::string usr = usr_for_decl(decl); !usr.empty()) {
    obj["usr"] = usr;
    obj["stable_id"] = std::move(usr);
  }
}

std::string stable_id_for_location(llvm::StringRef kind, const llvm::json::Object &location) {
  std::string file;
  int64_t line = 0;
  int64_t column = 0;
  int64_t offset = 0;
  if (auto value = location.getString("file")) {
    file = value->str();
  }
  if (auto value = location.getInteger("line")) {
    line = *value;
  }
  if (auto value = location.getInteger("column")) {
    column = *value;
  }
  if (auto value = location.getInteger("offset")) {
    offset = *value;
  }
  return (kind + "|" + file + "|" + std::to_string(line) + "|" + std::to_string(column) + "|" +
          std::to_string(offset))
      .str();
}

std::string stable_id_for_stmt(clang::ASTContext *ctx, const clang::Stmt *stmt) {
  if (!stmt) {
    return {};
  }
  llvm::json::Object location = location_to_json(ctx, stmt->getBeginLoc(), stmt->getEndLoc());
  return stable_id_for_location(stmt->getStmtClassName(), location);
}

std::string stable_id_for_include(llvm::StringRef from_file, llvm::StringRef to_file,
                                 int64_t line) {
  return ("include|" + from_file + "|" + to_file + "|" + std::to_string(line)).str();
}

std::string stable_id_for_macro_def(llvm::StringRef name, llvm::StringRef file, int64_t line,
                                    clang::SourceLocation loc, const clang::SourceManager &sm) {
  if (std::string usr = usr_for_macro(name, loc, sm); !usr.empty()) {
    return usr;
  }
  return ("macro|" + name + "|" + file + "|" + std::to_string(line)).str();
}

std::string stable_id_for_macro_expand(llvm::StringRef name, llvm::StringRef file, int64_t line) {
  return ("macro_expand|" + name + "|" + file + "|" + std::to_string(line)).str();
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