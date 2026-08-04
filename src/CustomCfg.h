#pragma once

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/PrettyPrinter.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/StmtCXX.h"

#include "llvm/Support/JSON.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace parser::custom {

enum class CoverageKind { Branch, MCDC };

enum class NodeKind {
  BeginFlag,
  EndFlag,
  OpenScope,
  CloseScope,
  AdditionalOpenScope,
  AdditionalCloseScope,
  Forward,
  Simple,
  Return,
  Throw,
  Break,
  Continue,
  GoTo,
  MarkFlag,
  ConditionIf,
  ConditionFor,
  ConditionWhile,
  ConditionDo,
  ConditionElement,
  Case,
  Default,
  Switch,
};

struct CfgNode {
  int id = -1;
  NodeKind kind = NodeKind::Simple;
  std::string content;
  CfgNode *true_target = nullptr;
  CfgNode *false_target = nullptr;
  std::vector<CfgNode *> multi_targets;
  CfgNode *parent = nullptr;
  const clang::Stmt *ast = nullptr;
  llvm::json::Object location;
  std::string stable_id;
  bool special = false;
};

class CfgGraph {
public:
  CfgNode *begin_node = nullptr;
  CfgNode *end_node = nullptr;
  std::vector<CfgNode *> nodes;

  CfgNode *create_node(NodeKind kind, const clang::Stmt *ast, std::string content);
  void assign_ids();
  void set_parents();

private:
  std::vector<std::unique_ptr<CfgNode>> owned_;
};

class CfgBuilder {
public:
  CfgBuilder(clang::ASTContext *ctx, const clang::FunctionDecl *decl);

  std::unique_ptr<CfgGraph> build(CoverageKind kind);

private:
  clang::ASTContext *ctx_;
  const clang::FunctionDecl *decl_;
  clang::PrintingPolicy policy_;
  CfgGraph *graph_ = nullptr;
  std::unordered_map<std::string, CfgNode *> labels_;

  CfgNode *create_forward(const clang::Stmt *ast = nullptr);
  static CfgNode *next_concrete(CfgNode *node);
  static void set_branch(CfgNode *from, CfgNode *to);
  static void set_true(CfgNode *from, CfgNode *to);
  static void set_false(CfgNode *from, CfgNode *to);

  std::string stmt_text(const clang::Stmt *stmt) const;
  void attach_metadata(CfgNode *node, const clang::Stmt *stmt);
  bool is_macro_statement(const clang::Stmt *stmt) const;
  const clang::Expr *normalize_condition(const clang::Expr *expr) const;

  void visit_block(const clang::Stmt *block, CfgNode *begin, CfgNode *end, CfgNode *brk,
                   CfgNode *cont, CfgNode *thr, CfgNode *parent);
  void visit_statement(const clang::Stmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *brk,
                       CfgNode *cont, CfgNode *thr, CfgNode *parent);
  void visit_if(const clang::IfStmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *brk,
                CfgNode *cont, CfgNode *thr, CfgNode *parent);
  void visit_for(const clang::ForStmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *brk,
                 CfgNode *cont, CfgNode *thr, CfgNode *parent);
  void visit_range_for(const clang::CXXForRangeStmt *stmt, CfgNode *begin, CfgNode *end,
                       CfgNode *brk, CfgNode *cont, CfgNode *thr, CfgNode *parent);
  void visit_while(const clang::WhileStmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *brk,
                   CfgNode *cont, CfgNode *thr, CfgNode *parent);
  void visit_do(const clang::DoStmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *brk,
                CfgNode *cont, CfgNode *thr, CfgNode *parent);
  void visit_switch(const clang::SwitchStmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *brk,
                    CfgNode *cont, CfgNode *thr, CfgNode *parent);
  void visit_try(const clang::CXXTryStmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *brk,
                 CfgNode *cont, CfgNode *thr, CfgNode *parent);
  void visit_condition(const clang::Expr *cond, CfgNode *begin, CfgNode *true_target,
                       CfgNode *false_target, CfgNode *parent, NodeKind kind);
  void visit_simple(const clang::Stmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *thr,
                    CfgNode *parent);

  CfgNode *open_scope(const clang::Stmt *ast);
  CfgNode *close_scope(const clang::Stmt *ast, CfgNode *end);

  void link_and_collect(CfgNode *root, std::vector<CfgNode *> &out);
  void remove_forwards(std::vector<CfgNode *> &nodes);
  void resolve_forward_locations(std::vector<CfgNode *> &nodes);
  void fix_parents(std::vector<CfgNode *> &nodes);

  void split_sub_conditions(CfgGraph &graph);
  bool is_complex_condition(const CfgNode *node) const;
  void split_complex_condition(CfgNode *node, CfgGraph &graph);
};

llvm::json::Value cfg_to_json(const CfgGraph &graph, clang::ASTContext *ctx,
                              const clang::FunctionDecl *decl, CoverageKind kind);

} // namespace parser::custom