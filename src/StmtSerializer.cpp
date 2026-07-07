#include "StmtSerializer.h"

#include "clang/AST/Expr.h"
#include "clang/AST/StmtCXX.h"

#include "llvm/Support/raw_ostream.h"

namespace parser {

static std::string stmt_to_text(const clang::Stmt *stmt, clang::PrintingPolicy &policy) {
  std::string text;
  llvm::raw_string_ostream os(text);
  stmt->printPretty(os, nullptr, policy);
  os.flush();
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
    text.pop_back();
  }
  return text;
}

llvm::json::Object serialize_stmt(clang::ASTContext *ctx, const clang::Stmt *stmt,
                                  NodeRegistry &registry, clang::PrintingPolicy &policy,
                                  int depth) {
  llvm::json::Object obj;
  if (!stmt) {
    return obj;
  }

  obj["node_id"] = static_cast<int64_t>(registry.id_for(stmt));
  obj["kind"] = stmt->getStmtClassName();
  obj["text"] = stmt_to_text(stmt, policy);
  obj["location"] = location_to_json(ctx, stmt->getBeginLoc(), stmt->getEndLoc());
  if (std::string stable_id = stable_id_for_stmt(ctx, stmt); !stable_id.empty()) {
    obj["stable_id"] = std::move(stable_id);
  }

  if (depth >= 2) {
    return obj;
  }

  llvm::json::Array children;
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt)) {
    if (const clang::Expr *callee = call->getCallee()) {
      children.push_back(serialize_stmt(ctx, callee, registry, policy, depth + 1));
    }
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      if (const clang::Expr *arg = call->getArg(i)) {
        children.push_back(serialize_stmt(ctx, arg, registry, policy, depth + 1));
      }
    }
  } else if (const auto *binop = llvm::dyn_cast<clang::BinaryOperator>(stmt)) {
    children.push_back(serialize_stmt(ctx, binop->getLHS(), registry, policy, depth + 1));
    children.push_back(serialize_stmt(ctx, binop->getRHS(), registry, policy, depth + 1));
    obj["opcode"] = binop->getOpcodeStr();
  } else if (const auto *if_stmt = llvm::dyn_cast<clang::IfStmt>(stmt)) {
    if (const clang::Stmt *cond = if_stmt->getCond()) {
      children.push_back(serialize_stmt(ctx, cond, registry, policy, depth + 1));
    }
    if (const clang::Stmt *then_stmt = if_stmt->getThen()) {
      children.push_back(serialize_stmt(ctx, then_stmt, registry, policy, depth + 1));
    }
    if (const clang::Stmt *else_stmt = if_stmt->getElse()) {
      children.push_back(serialize_stmt(ctx, else_stmt, registry, policy, depth + 1));
    }
  } else if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(stmt)) {
    if (const clang::Expr *val = ret->getRetValue()) {
      children.push_back(serialize_stmt(ctx, val, registry, policy, depth + 1));
    }
  } else if (const auto *decl_stmt = llvm::dyn_cast<clang::DeclStmt>(stmt)) {
    for (const clang::Decl *decl : decl_stmt->decls()) {
      if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl)) {
        llvm::json::Object var_obj;
        var_obj["kind"] = "VarDecl";
        var_obj["name"] = var->getNameAsString();
        var_obj["type"] = var->getType().getAsString();
        attach_decl_usr(var_obj, var);
        if (!var_obj.getString("stable_id")) {
          llvm::json::Object location =
              location_to_json(ctx, var->getBeginLoc(), var->getEndLoc());
          var_obj["location"] = llvm::json::Value(std::move(location));
          if (const auto *loc_obj = var_obj.getObject("location")) {
            var_obj["stable_id"] = stable_id_for_location("VarDecl", *loc_obj);
          }
        }
        if (const clang::Expr *init = var->getInit()) {
          var_obj["init"] = serialize_stmt(ctx, init, registry, policy, depth + 1);
        }
        children.push_back(std::move(var_obj));
      }
    }
  }

  if (!children.empty()) {
    obj["children"] = std::move(children);
  }
  return obj;
}

} // namespace parser