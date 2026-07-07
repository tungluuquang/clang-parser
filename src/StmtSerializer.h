#pragma once

#include "NodeRegistry.h"
#include "SourceUtils.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Stmt.h"

#include "llvm/Support/JSON.h"

namespace parser {

llvm::json::Object serialize_stmt(clang::ASTContext *ctx, const clang::Stmt *stmt,
                                  NodeRegistry &registry, clang::PrintingPolicy &policy,
                                  int depth = 0);

} // namespace parser