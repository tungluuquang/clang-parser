#pragma once

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/Basic/SourceLocation.h"

#include "llvm/Support/JSON.h"

#include <string>

namespace parser {

llvm::json::Object location_to_json(clang::ASTContext *ctx, clang::SourceLocation begin,
                                    clang::SourceLocation end = clang::SourceLocation());

bool is_user_location(clang::ASTContext *ctx, clang::SourceLocation loc);
bool is_anonymous_name(llvm::StringRef name);
bool should_skip_decl(llvm::StringRef name, bool include_anonymous);

std::string get_function_kind(const clang::FunctionDecl *decl);
std::string usr_for_decl(const clang::Decl *decl);
std::string usr_for_macro(llvm::StringRef name, clang::SourceLocation loc,
                          const clang::SourceManager &sm);
void attach_decl_usr(llvm::json::Object &obj, const clang::Decl *decl);
std::string stable_id_for_location(llvm::StringRef kind, const llvm::json::Object &location);
std::string stable_id_for_stmt(clang::ASTContext *ctx, const clang::Stmt *stmt);
std::string stable_id_for_include(llvm::StringRef from_file, llvm::StringRef to_file, int64_t line);
std::string stable_id_for_macro_def(llvm::StringRef name, llvm::StringRef file, int64_t line,
                                    clang::SourceLocation loc, const clang::SourceManager &sm);
std::string stable_id_for_macro_expand(llvm::StringRef name, llvm::StringRef file, int64_t line);
std::string sanitize_filename(llvm::StringRef name);

} // namespace parser