#pragma once

#include "clang/AST/ASTContext.h"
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
std::string sanitize_filename(llvm::StringRef name);

} // namespace parser