#include "StmtSerializer.h"

#include "TypeAutogen.h"

#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/StmtCXX.h"

#include "llvm/ADT/APInt.h"
#include "llvm/Support/raw_ostream.h"

namespace parser {

namespace {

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

static void attach_value_kind(llvm::json::Object &obj, const clang::Expr *expr) {
  if (expr->isGLValue()) {
    obj["value_kind"] = "lvalue";
  } else if (expr->isXValue()) {
    obj["value_kind"] = "xvalue";
  } else {
    obj["value_kind"] = "rvalue";
  }
}

// Gắn thông tin kiểu của một biểu thức vào JSON object (3 tier):
//   "type"           — as-written, vd `decltype(0)`
//   "canonical_type" — Clang bóc hết sugar, vd `int`
//   "effective_type" — CHỈ resolve placeholder, giữ typedef (tier tự viết)
//                      — chỉ emit khi khác "type" (xem effective_type_str)
static void attach_expr_type(llvm::json::Object &obj, const clang::Expr *expr,
                             clang::ASTContext *ctx,
                             const clang::PrintingPolicy &policy) {
  clang::QualType type = expr->getType();
  if (!type.isNull()) {
    obj["type"] = type.getAsString();
    clang::QualType canonical = type.getCanonicalType();
    if (!canonical.isNull()) {
      obj["canonical_type"] = canonical_type_str(canonical, policy);
    }
    if (std::string eff = effective_type_str(type, *ctx, policy); !eff.empty()) {
      obj["effective_type"] = std::move(eff);
    }
  }
  attach_value_kind(obj, expr);
}

// Bóc ImplicitCast/Paren quanh một expr trước khi lấy DeclRef/name — dùng
// THAY cho bản tự viết: helper chuẩn của Clang xử lý đầy đủ hơn (cả
// MaterializeTemporaryExpr, CXXDefaultArgExpr... các node ngầm khác).
static const clang::Expr *peel_implicit_casts(const clang::Expr *expr) {
  if (!expr) {
    return nullptr;
  }
  return expr->IgnoreParenImpCasts();
}

static void attach_decl_ref(llvm::json::Object &obj, const clang::DeclRefExpr *decl_ref,
                            const clang::PrintingPolicy &policy) {
  const clang::ValueDecl *decl = decl_ref->getDecl();
  if (!decl) {
    return;
  }
  obj["ref_name"] = decl->getNameAsString();
  clang::QualType type = decl_ref->getType();
  if (!type.isNull()) {
    obj["ref_type"] = type.getAsString();
    clang::QualType canonical = type.getCanonicalType();
    if (!canonical.isNull()) {
      obj["ref_canonical_type"] = canonical_type_str(canonical, policy);
    }
  }
  if (std::string usr = usr_for_decl(decl); !usr.empty()) {
    obj["ref_usr"] = std::move(usr);
  }
}

static void attach_member_expr(llvm::json::Object &obj, const clang::MemberExpr *member,
                               const clang::PrintingPolicy &policy) {
  if (const clang::ValueDecl *member_decl = member->getMemberDecl()) {
    obj["member_name"] = member_decl->getNameAsString();
    if (std::string usr = usr_for_decl(member_decl); !usr.empty()) {
      obj["member_usr"] = std::move(usr);
    }
  }
  if (const clang::Expr *base = member->getBase()) {
    clang::QualType type = base->getType();
    if (!type.isNull()) {
      obj["base_type"] = type.getAsString();
      clang::QualType canonical = type.getCanonicalType();
      if (!canonical.isNull()) {
        obj["base_canonical_type"] = canonical_type_str(canonical, policy);
      }
    }
  }
  obj["is_arrow"] = member->isArrow();
}

static void attach_call_expr(llvm::json::Object &obj, const clang::CallExpr *call) {
  if (const clang::FunctionDecl *callee = call->getDirectCallee()) {
    if (std::string usr = usr_for_decl(callee); !usr.empty()) {
      obj["callee_usr"] = std::move(usr);
    }
    obj["callee_name"] = callee->getQualifiedNameAsString();
  }

  llvm::json::Array arg_types;
  for (unsigned i = 0; i < call->getNumArgs(); ++i) {
    if (const clang::Expr *arg = call->getArg(i)) {
      arg_types.push_back(arg->getType().getAsString());
    }
  }
  if (!arg_types.empty()) {
    obj["arg_types"] = std::move(arg_types);
  }
}

static void attach_binary_operator(llvm::json::Object &obj, const clang::BinaryOperator *binop) {
  obj["opcode"] = binop->getOpcodeStr();
  llvm::json::Array operand_types;
  if (const clang::Expr *lhs = binop->getLHS()) {
    operand_types.push_back(lhs->getType().getAsString());
  }
  if (const clang::Expr *rhs = binop->getRHS()) {
    operand_types.push_back(rhs->getType().getAsString());
  }
  if (!operand_types.empty()) {
    obj["operand_types"] = std::move(operand_types);
  }
}

static void attach_integer_literal(llvm::json::Object &obj, const clang::IntegerLiteral *literal,
                                   clang::UnaryOperatorKind unary_op = clang::UO_Plus) {
  llvm::APInt value = literal->getValue();
  if (unary_op == clang::UO_Minus) {
    value = -value;
  }
  const bool is_signed = literal->getType()->isSignedIntegerOrEnumerationType() ||
                         unary_op == clang::UO_Minus;
  std::string text;
  llvm::raw_string_ostream stream(text);
  value.print(stream, is_signed);
  stream.flush();
  obj["value"] = text;
}

static void attach_floating_literal(llvm::json::Object &obj,
                                  const clang::FloatingLiteral *literal) {
  llvm::json::Object value_obj;
  if (literal->getValue().isNaN()) {
    value_obj["kind"] = "nan";
  } else if (literal->getValue().isInfinity()) {
    value_obj["kind"] = literal->getValue().isNegative() ? "negative_infinity" : "infinity";
  } else {
    llvm::SmallString<32> buffer;
    literal->getValue().toString(buffer);
    value_obj["kind"] = "finite";
    value_obj["text"] = buffer.str().str();
  }
  obj["value"] = std::move(value_obj);
}

static void attach_stmt_kind_metadata(llvm::json::Object &obj, const clang::Stmt *stmt,
                                      const clang::PrintingPolicy &policy) {
  const clang::Expr *expr = llvm::dyn_cast<clang::Expr>(stmt);
  if (expr) {
    expr = peel_implicit_casts(expr);
  }

  if (const auto *decl_ref = llvm::dyn_cast_or_null<clang::DeclRefExpr>(expr)) {
    attach_decl_ref(obj, decl_ref, policy);
  } else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(stmt)) {
    attach_member_expr(obj, member, policy);
  } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt)) {
    attach_call_expr(obj, call);
  } else if (const auto *binop = llvm::dyn_cast<clang::BinaryOperator>(stmt)) {
    attach_binary_operator(obj, binop);
  } else if (const auto *literal =
                 llvm::dyn_cast_or_null<clang::IntegerLiteral>(expr ? expr : stmt)) {
    attach_integer_literal(obj, literal);
  } else if (const auto *literal = llvm::dyn_cast<clang::FloatingLiteral>(stmt)) {
    attach_floating_literal(obj, literal);
  } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt)) {
    const clang::UnaryOperatorKind opcode = unary->getOpcode();
    if (opcode != clang::UO_Plus && opcode != clang::UO_Minus) {
      return;
    }
    if (const clang::Expr *sub = peel_implicit_casts(unary->getSubExpr())) {
      if (const auto *literal = llvm::dyn_cast<clang::IntegerLiteral>(sub)) {
        attach_integer_literal(obj, literal, opcode);
      }
    }
  }
}

} // namespace

llvm::json::Object serialize_stmt(clang::ASTContext *ctx, const clang::Stmt *stmt,
                                  NodeRegistry &registry, clang::PrintingPolicy &policy,
                                  int depth, int max_depth) {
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

  if (const auto *expr = llvm::dyn_cast<clang::Expr>(stmt)) {
    attach_expr_type(obj, expr, ctx, policy);
  }
  attach_stmt_kind_metadata(obj, stmt, policy);

  if (depth >= max_depth) {
    return obj;
  }

  llvm::json::Array children;
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(stmt)) {
    if (const clang::Expr *callee = call->getCallee()) {
      children.push_back(serialize_stmt(ctx, callee, registry, policy, depth + 1, max_depth));
    }
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      if (const clang::Expr *arg = call->getArg(i)) {
        children.push_back(serialize_stmt(ctx, arg, registry, policy, depth + 1, max_depth));
      }
    }
  } else if (const auto *binop = llvm::dyn_cast<clang::BinaryOperator>(stmt)) {
    children.push_back(serialize_stmt(ctx, binop->getLHS(), registry, policy, depth + 1, max_depth));
    children.push_back(serialize_stmt(ctx, binop->getRHS(), registry, policy, depth + 1, max_depth));
  } else if (const auto *if_stmt = llvm::dyn_cast<clang::IfStmt>(stmt)) {
    if (const clang::Stmt *cond = if_stmt->getCond()) {
      children.push_back(serialize_stmt(ctx, cond, registry, policy, depth + 1, max_depth));
    }
    if (const clang::Stmt *then_stmt = if_stmt->getThen()) {
      children.push_back(serialize_stmt(ctx, then_stmt, registry, policy, depth + 1, max_depth));
    }
    if (const clang::Stmt *else_stmt = if_stmt->getElse()) {
      children.push_back(serialize_stmt(ctx, else_stmt, registry, policy, depth + 1, max_depth));
    }
  } else if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(stmt)) {
    if (const clang::Expr *val = ret->getRetValue()) {
      children.push_back(serialize_stmt(ctx, val, registry, policy, depth + 1, max_depth));
    }
  } else if (const auto *decl_stmt = llvm::dyn_cast<clang::DeclStmt>(stmt)) {
    for (const clang::Decl *decl : decl_stmt->decls()) {
      if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl)) {
        llvm::json::Object var_obj;
        var_obj["kind"] = "VarDecl";
        var_obj["name"] = var->getNameAsString();
        clang::QualType type = var->getType();
        if (!type.isNull()) {
          var_obj["type"] = type.getAsString();
          clang::QualType canonical = type.getCanonicalType();
          if (!canonical.isNull()) {
            var_obj["canonical_type"] = canonical_type_str(canonical, policy);
          }
          if (std::string tc = type_constraint_for(type); !tc.empty()) {
            var_obj["type_constraint"] = std::move(tc);
          }
          if (std::string eff = effective_type_str(type, *ctx, policy);
              !eff.empty()) {
            var_obj["effective_type"] = std::move(eff);
          }
        }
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
          var_obj["init"] = serialize_stmt(ctx, init, registry, policy, depth + 1, max_depth);
        }
        children.push_back(std::move(var_obj));
      }
    }
  } else if (max_depth > kMaxStmtDepth) {
    // Full-AST mode: kinds without a dedicated handler (CompoundStmt, loops,
    // switch, casts, unary ops, ...) are walked generically so the subtree is
    // complete. Dedicated branches above keep richer ordering/detail.
    for (const clang::Stmt *child : stmt->children()) {
      if (child) {
        children.push_back(serialize_stmt(ctx, child, registry, policy, depth + 1, max_depth));
      }
    }
  }

  if (!children.empty()) {
    obj["children"] = std::move(children);
  }
  return obj;
}

} // namespace parser