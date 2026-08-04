#pragma once

#include "NodeRegistry.h"
#include "SourceUtils.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Stmt.h"

#include "llvm/Support/JSON.h"

namespace parser {

// Default subtree depth for CFG statement serialization. Full-AST mode
// (-full-ast) passes a much larger max_depth to keep the complete tree.
inline constexpr int kMaxStmtDepth = 3;

// Serialize a statement/expression into JSON. Children are emitted up to
// `max_depth` levels. When `max_depth` exceeds kMaxStmtDepth (full-AST mode),
// node kinds without a dedicated handler fall back to a generic walk over
// Stmt::children(), producing the complete AST subtree.
llvm::json::Object serialize_stmt(clang::ASTContext *ctx, const clang::Stmt *stmt,
                                  NodeRegistry &registry, clang::PrintingPolicy &policy,
                                  int depth = 0, int max_depth = kMaxStmtDepth);

} // namespace parser