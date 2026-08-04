#include "CustomCfg.h"

#include "SourceUtils.h"

#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <functional>
#include <unordered_set>

namespace parser::custom {

namespace {

bool is_condition_kind(NodeKind kind) {
  return kind == NodeKind::ConditionIf || kind == NodeKind::ConditionFor ||
         kind == NodeKind::ConditionWhile || kind == NodeKind::ConditionDo ||
         kind == NodeKind::ConditionElement;
}

bool is_special_kind(NodeKind kind) {
  return kind == NodeKind::BeginFlag || kind == NodeKind::EndFlag ||
         kind == NodeKind::OpenScope || kind == NodeKind::CloseScope ||
         kind == NodeKind::AdditionalOpenScope || kind == NodeKind::AdditionalCloseScope ||
         kind == NodeKind::Forward || kind == NodeKind::MarkFlag;
}

const char *node_kind_name(NodeKind kind) {
  switch (kind) {
  case NodeKind::BeginFlag:
    return "BeginFlagCfgNode";
  case NodeKind::EndFlag:
    return "EndFlagCfgNode";
  case NodeKind::OpenScope:
    return "ScopeCfgNode";
  case NodeKind::CloseScope:
    return "ScopeCfgNode";
  case NodeKind::AdditionalOpenScope:
    return "AdditionalScopeCfgNode";
  case NodeKind::AdditionalCloseScope:
    return "AdditionalScopeCfgNode";
  case NodeKind::Forward:
    return "ForwardCfgNode";
  case NodeKind::Simple:
    return "SimpleCfgNode";
  case NodeKind::Return:
    return "ReturnNode";
  case NodeKind::Throw:
    return "ThrowCfgNode";
  case NodeKind::Break:
    return "BreakCfgNode";
  case NodeKind::Continue:
    return "ContinueCfgNode";
  case NodeKind::GoTo:
    return "GoToCfgNode";
  case NodeKind::MarkFlag:
    return "MarkFlagCfgNode";
  case NodeKind::ConditionIf:
    return "ConditionIfCfgNode";
  case NodeKind::ConditionFor:
    return "ConditionForCfgNode";
  case NodeKind::ConditionWhile:
    return "ConditionWhileCfgNode";
  case NodeKind::ConditionDo:
    return "ConditionDoCfgNode";
  case NodeKind::ConditionElement:
    return "ConditionElementCfgNode";
  case NodeKind::Case:
    return "CaseCfgNode";
  case NodeKind::Default:
    return "DefaultCaseCfgNode";
  case NodeKind::Switch:
    return "SwitchCfgNode";
  }
  return "CfgNode";
}

} // namespace

CfgNode *CfgGraph::create_node(NodeKind kind, const clang::Stmt *ast, std::string content) {
  auto node = std::make_unique<CfgNode>();
  node->kind = kind;
  node->ast = ast;
  node->content = std::move(content);
  node->special = is_special_kind(kind);
  CfgNode *raw = node.get();
  owned_.push_back(std::move(node));
  return raw;
}

void CfgGraph::assign_ids() {
  for (size_t i = 0; i < nodes.size(); ++i) {
    nodes[i]->id = static_cast<int>(i);
  }
}

void CfgGraph::set_parents() {
  for (CfgNode *node : nodes) {
    if (node->kind == NodeKind::Return) {
      continue;
    }
    if (node->true_target) {
      node->true_target->parent = node;
    }
    if (node->false_target && node->false_target != node->true_target) {
      node->false_target->parent = node;
    }
    for (CfgNode *target : node->multi_targets) {
      if (target) {
        target->parent = node;
      }
    }
  }
}

CfgBuilder::CfgBuilder(clang::ASTContext *ctx, const clang::FunctionDecl *decl)
    : ctx_(ctx), decl_(decl), policy_(ctx->getLangOpts()) {
  policy_.Indentation = 2;
}

std::unique_ptr<CfgGraph> CfgBuilder::build(CoverageKind kind) {
  if (!decl_->hasBody()) {
    return nullptr;
  }

  auto graph = std::make_unique<CfgGraph>();
  graph_ = graph.get();
  labels_.clear();

  CfgNode *begin = graph->create_node(NodeKind::BeginFlag, decl_->getBody(), "Begin");
  CfgNode *end = graph->create_node(NodeKind::EndFlag, decl_->getBody(), "End");
  graph->begin_node = begin;
  graph->end_node = end;
  set_branch(end, begin);

  visit_block(decl_->getBody(), begin, end, nullptr, nullptr, end, begin);

  link_and_collect(begin, graph->nodes);
  remove_forwards(graph->nodes);
  resolve_forward_locations(graph->nodes);
  fix_parents(graph->nodes);
  graph->set_parents();
  graph->assign_ids();

  if (kind == CoverageKind::MCDC) {
    split_sub_conditions(*graph);
    graph->assign_ids();
    graph->set_parents();
  }

  graph_ = nullptr;
  return graph;
}

CfgNode *CfgBuilder::create_forward(const clang::Stmt *ast) {
  return graph_->create_node(NodeKind::Forward, ast, "");
}

CfgNode *CfgBuilder::next_concrete(CfgNode *node) {
  while (node && node->kind == NodeKind::Forward && node->location.empty()) {
    node = node->true_target;
  }
  return node;
}

void CfgBuilder::set_branch(CfgNode *from, CfgNode *to) {
  if (!from) {
    return;
  }
  from->true_target = to;
  from->false_target = to;
}

void CfgBuilder::set_true(CfgNode *from, CfgNode *to) {
  if (from) {
    from->true_target = to;
  }
}

void CfgBuilder::set_false(CfgNode *from, CfgNode *to) {
  if (from) {
    from->false_target = to;
  }
}

std::string CfgBuilder::stmt_text(const clang::Stmt *stmt) const {
  if (!stmt) {
    return "";
  }
  std::string text;
  llvm::raw_string_ostream os(text);
  stmt->printPretty(os, nullptr, policy_);
  os.flush();
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
    text.pop_back();
  }
  return text;
}

void CfgBuilder::attach_metadata(CfgNode *node, const clang::Stmt *stmt) {
  if (!node || !stmt) {
    return;
  }
  node->ast = stmt;
  node->location = location_to_json(ctx_, stmt->getBeginLoc(), stmt->getEndLoc());
  if (std::string stable = stable_id_for_stmt(ctx_, stmt); !stable.empty()) {
    node->stable_id = std::move(stable);
  }
}

bool CfgBuilder::is_macro_statement(const clang::Stmt *stmt) const {
  if (!stmt) {
    return false;
  }
  const clang::SourceManager &sm = ctx_->getSourceManager();
  clang::SourceLocation begin = stmt->getBeginLoc();
  if (!begin.isValid()) {
    return false;
  }
  return sm.isMacroBodyExpansion(begin) || sm.isMacroArgExpansion(begin);
}

const clang::Expr *CfgBuilder::normalize_condition(const clang::Expr *expr) const {
  const clang::Expr *current = expr;
  while (current) {
    if (const auto *paren = llvm::dyn_cast<clang::ParenExpr>(current)) {
      current = paren->getSubExpr();
      continue;
    }
    if (const auto *cleanup = llvm::dyn_cast<clang::ExprWithCleanups>(current)) {
      current = cleanup->getSubExpr();
      continue;
    }
    if (const auto *materialized = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(current)) {
      current = materialized->getSubExpr();
      continue;
    }
    break;
  }
  return current;
}

CfgNode *CfgBuilder::open_scope(const clang::Stmt *ast) {
  CfgNode *node = graph_->create_node(NodeKind::OpenScope, ast, "{");
  attach_metadata(node, ast);
  return node;
}

CfgNode *CfgBuilder::close_scope(const clang::Stmt *ast, CfgNode *end) {
  CfgNode *node = graph_->create_node(NodeKind::CloseScope, ast, "}");
  attach_metadata(node, ast);
  set_branch(node, end);
  return node;
}

void CfgBuilder::visit_block(const clang::Stmt *block_stmt, CfgNode *begin, CfgNode *end,
                             CfgNode *brk, CfgNode *cont, CfgNode *thr, CfgNode *parent) {
  const auto *compound = llvm::dyn_cast<clang::CompoundStmt>(block_stmt);
  if (!compound) {
    visit_statement(block_stmt, begin, end, brk, cont, thr, parent);
    return;
  }

  std::vector<const clang::Stmt *> children;
  for (const clang::Stmt *child : compound->body()) {
    children.push_back(child);
  }

  CfgNode *scope_in = open_scope(block_stmt);
  CfgNode *scope_out = close_scope(block_stmt, end);
  set_branch(begin, scope_in);

  if (children.empty()) {
    set_branch(scope_in, scope_out);
    return;
  }

  std::vector<CfgNode *> points;
  points.reserve(children.size() + 1);
  points.push_back(scope_in);
  for (size_t i = 1; i < children.size(); ++i) {
    points.push_back(create_forward(children[i]));
  }
  points.push_back(scope_out);

  for (size_t i = 0; i < children.size(); ++i) {
    visit_statement(children[i], points[i], points[i + 1], brk, cont, thr, parent);
  }
}

void CfgBuilder::visit_simple(const clang::Stmt *stmt, CfgNode *begin, CfgNode *end,
                              CfgNode *thr, CfgNode *parent) {
  NodeKind kind = NodeKind::Simple;
  CfgNode *target = end;

  if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(stmt)) {
    kind = NodeKind::Return;
    target = graph_->end_node;
    (void)ret;
  } else if (llvm::isa<clang::CXXThrowExpr>(stmt)) {
    kind = NodeKind::Throw;
    target = thr ? thr : graph_->end_node;
  }

  CfgNode *node = graph_->create_node(kind, stmt, stmt_text(stmt));
  attach_metadata(node, stmt);
  node->parent = parent;
  set_branch(begin, node);
  set_branch(node, target);
}

void CfgBuilder::visit_condition(const clang::Expr *cond, CfgNode *begin, CfgNode *true_target,
                                 CfgNode *false_target, CfgNode *parent, NodeKind kind) {
  const clang::Expr *normalized = normalize_condition(cond);
  CfgNode *node = graph_->create_node(kind, normalized, stmt_text(normalized));
  attach_metadata(node, normalized);
  node->parent = parent;
  set_branch(begin, node);
  set_true(node, true_target);
  set_false(node, false_target);
}

void CfgBuilder::visit_if(const clang::IfStmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *brk,
                          CfgNode *cont, CfgNode *thr, CfgNode *parent) {
  (void)brk;
  (void)cont;
  (void)thr;

  if (const clang::Stmt *init = stmt->getInit()) {
    CfgNode *after_init = create_forward(stmt);
    visit_statement(init, begin, after_init, nullptr, nullptr, thr, parent);
    begin = after_init;
  }

  CfgNode *after_true = create_forward(stmt->getThen());
  CfgNode *after_false = create_forward(stmt->getElse());

  if (const clang::Stmt *cond_decl = stmt->getConditionVariableDeclStmt()) {
    visit_statement(cond_decl, begin, after_true, nullptr, nullptr, thr, parent);
    CfgNode *cond_node =
        graph_->create_node(NodeKind::ConditionIf, cond_decl, stmt_text(cond_decl));
    attach_metadata(cond_node, cond_decl);
    cond_node->parent = parent;
    set_branch(begin, cond_node);
    set_true(cond_node, after_true);
    set_false(cond_node, after_false);
  } else if (const clang::Expr *cond = stmt->getCond()) {
    visit_condition(cond, begin, after_true, after_false, parent, NodeKind::ConditionIf);
  } else {
    set_branch(begin, after_true);
  }

  visit_statement(stmt->getThen(), after_true, end, nullptr, nullptr, thr, parent);
  visit_statement(stmt->getElse(), after_false, end, nullptr, nullptr, thr, parent);
}

void CfgBuilder::visit_for(const clang::ForStmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *brk,
                           CfgNode *cont, CfgNode *thr, CfgNode *parent) {
  (void)cont;
  (void)thr;

  CfgNode *scope_in =
      graph_->create_node(NodeKind::AdditionalOpenScope, stmt, "{");
  attach_metadata(scope_in, stmt);
  CfgNode *scope_out =
      graph_->create_node(NodeKind::AdditionalCloseScope, stmt, "}");
  attach_metadata(scope_out, stmt);
  set_branch(scope_out, end);

  CfgNode *before_init = create_forward(stmt);
  CfgNode *before_cond = create_forward(stmt);
  CfgNode *before_body = create_forward(stmt);
  CfgNode *after_body = create_forward(stmt);

  set_branch(begin, scope_in);
  set_branch(scope_in, before_init);
  visit_statement(stmt->getInit(), before_init, before_cond, scope_out, after_body, thr, parent);

  if (const clang::Expr *cond = stmt->getCond()) {
    visit_condition(cond, before_cond, before_body, scope_out, parent, NodeKind::ConditionFor);
  } else {
    set_branch(before_cond, before_body);
  }

  visit_statement(stmt->getBody(), before_body, after_body, scope_out, after_body, thr, parent);

  if (const clang::Expr *inc = stmt->getInc()) {
    CfgNode *inc_node = graph_->create_node(NodeKind::Simple, inc, stmt_text(inc));
    attach_metadata(inc_node, inc);
    set_branch(after_body, inc_node);
    set_branch(inc_node, before_cond);
  } else {
    set_branch(after_body, before_cond);
  }
}

void CfgBuilder::visit_range_for(const clang::CXXForRangeStmt *stmt, CfgNode *begin, CfgNode *end,
                                 CfgNode *brk, CfgNode *cont, CfgNode *thr, CfgNode *parent) {
  (void)brk;
  (void)cont;
  (void)thr;

  CfgNode *scope_in =
      graph_->create_node(NodeKind::AdditionalOpenScope, stmt, "{");
  attach_metadata(scope_in, stmt);
  CfgNode *scope_out =
      graph_->create_node(NodeKind::AdditionalCloseScope, stmt, "}");
  attach_metadata(scope_out, stmt);
  set_branch(scope_out, end);

  CfgNode *before_cond = create_forward(stmt);
  CfgNode *before_body = create_forward(stmt);

  set_branch(begin, scope_in);
  set_branch(scope_in, before_cond);

  if (const clang::Stmt *range_decl = stmt->getLoopVarStmt()) {
    visit_condition(llvm::dyn_cast<clang::Expr>(range_decl), before_cond, before_body, scope_out,
                    parent, NodeKind::ConditionFor);
  } else if (const clang::Expr *range_init = stmt->getRangeInit()) {
    visit_condition(range_init, before_cond, before_body, scope_out, parent, NodeKind::ConditionFor);
  } else {
    set_branch(before_cond, before_body);
  }

  visit_statement(stmt->getBody(), before_body, scope_out, scope_out, scope_in, thr, parent);
}

void CfgBuilder::visit_while(const clang::WhileStmt *stmt, CfgNode *begin, CfgNode *end,
                             CfgNode *brk, CfgNode *cont, CfgNode *thr, CfgNode *parent) {
  (void)cont;
  (void)thr;

  CfgNode *before_cond = create_forward(stmt);
  CfgNode *before_body = create_forward(stmt->getBody());

  set_branch(begin, before_cond);

  if (const clang::Expr *cond = stmt->getCond()) {
    visit_condition(cond, before_cond, before_body, end, parent, NodeKind::ConditionWhile);
  } else {
    set_branch(before_cond, before_body);
  }

  if (stmt->getBody()) {
    visit_statement(stmt->getBody(), before_body, before_cond, end, before_cond, thr, parent);
  } else {
    set_branch(before_body, before_cond);
  }
}

void CfgBuilder::visit_do(const clang::DoStmt *stmt, CfgNode *begin, CfgNode *end, CfgNode *brk,
                          CfgNode *cont, CfgNode *thr, CfgNode *parent) {
  (void)brk;
  (void)cont;
  (void)thr;

  CfgNode *before_do = create_forward(stmt);
  CfgNode *before_cond = create_forward(stmt->getCond());

  set_branch(begin, before_do);
  visit_statement(stmt->getBody(), before_do, before_cond, end, before_cond, thr, parent);

  if (const clang::Expr *cond = stmt->getCond()) {
    visit_condition(cond, before_cond, before_do, end, parent, NodeKind::ConditionDo);
  } else {
    set_branch(before_cond, end);
  }
}

void CfgBuilder::visit_switch(const clang::SwitchStmt *stmt, CfgNode *begin, CfgNode *end,
                              CfgNode *brk, CfgNode *cont, CfgNode *thr, CfgNode *parent) {
  (void)cont;
  (void)thr;

  const clang::Stmt *body = stmt->getBody();
  const auto *compound = llvm::dyn_cast<clang::CompoundStmt>(body);
  if (!compound) {
    visit_simple(stmt, begin, end, thr, parent);
    return;
  }

  CfgNode *scope_in = open_scope(body);
  CfgNode *scope_out = close_scope(body, end);
  set_branch(begin, scope_in);

  CfgNode *switch_node =
      graph_->create_node(NodeKind::Switch, stmt->getCond(), stmt_text(stmt->getCond()));
  attach_metadata(switch_node, stmt->getCond());
  set_branch(scope_in, switch_node);

  std::vector<const clang::Stmt *> children;
  for (const clang::Stmt *child : compound->body()) {
    children.push_back(child);
  }
  if (children.empty()) {
    set_branch(switch_node, scope_out);
    return;
  }

  std::vector<CfgNode *> points(children.size() + 1, nullptr);
  CfgNode *last_case = nullptr;
  for (size_t i = 0; i < children.size(); ++i) {
    const clang::Stmt *child = children[i];
    if (llvm::isa<clang::CaseStmt>(child) || llvm::isa<clang::DefaultStmt>(child)) {
      points[i] = switch_node;
      last_case = nullptr;
    } else if (points[i] == nullptr) {
      points[i] = last_case ? last_case : switch_node;
    }
    if (i + 1 == children.size()) {
      points[i + 1] = scope_out;
    } else if (points[i + 1] == nullptr) {
      points[i + 1] = create_forward(children[i + 1]);
    }
    visit_statement(child, points[i], points[i + 1], scope_out, nullptr, thr, parent);
    if (llvm::isa<clang::CaseStmt>(child) || llvm::isa<clang::DefaultStmt>(child)) {
      last_case = points[i];
    }
  }
}

void CfgBuilder::visit_try(const clang::CXXTryStmt *stmt, CfgNode *begin, CfgNode *end,
                           CfgNode *brk, CfgNode *cont, CfgNode *thr, CfgNode *parent) {
  (void)brk;
  (void)cont;

  CfgNode *start_try = graph_->create_node(NodeKind::MarkFlag, stmt, "start try");
  attach_metadata(start_try, stmt);
  CfgNode *end_catch = graph_->create_node(NodeKind::MarkFlag, stmt, "end catch");
  attach_metadata(end_catch, stmt);
  set_branch(end_catch, end);

  CfgNode *catch_entry = create_forward(stmt);
  set_branch(begin, start_try);
  visit_block(stmt->getTryBlock(), start_try, catch_entry, nullptr, nullptr, catch_entry, parent);
  set_branch(catch_entry, thr ? thr : graph_->end_node);

  for (unsigned i = 0; i < stmt->getNumHandlers(); ++i) {
    const clang::CXXCatchStmt *handler = stmt->getHandler(i);
    const bool catch_all = handler->getExceptionDecl() == nullptr;
    std::string label = catch_all ? "catch (...)" : "catch";
    CfgNode *label_node = graph_->create_node(NodeKind::MarkFlag, handler, label);
    attach_metadata(label_node, handler);
    set_branch(catch_entry, label_node);

    if (catch_all) {
      visit_block(handler->getHandlerBlock(), label_node, end_catch, nullptr, nullptr,
                  graph_->end_node, parent);
      break;
    }

    CfgNode *next_catch = create_forward(handler);
    visit_block(handler->getHandlerBlock(), label_node, end_catch, nullptr, nullptr,
                graph_->end_node, parent);
    set_false(label_node, next_catch);
    catch_entry = next_catch;
  }
}

void CfgBuilder::visit_statement(const clang::Stmt *stmt, CfgNode *begin, CfgNode *end,
                                 CfgNode *brk, CfgNode *cont, CfgNode *thr, CfgNode *parent) {
  if (!stmt || llvm::isa<clang::NullStmt>(stmt)) {
    set_branch(begin, end);
    return;
  }

  if (is_macro_statement(stmt)) {
    visit_simple(stmt, begin, end, thr, parent);
    return;
  }

  if (const auto *compound = llvm::dyn_cast<clang::CompoundStmt>(stmt)) {
    visit_block(compound, begin, end, brk, cont, thr, parent);
    return;
  }
  if (const auto *if_stmt = llvm::dyn_cast<clang::IfStmt>(stmt)) {
    visit_if(if_stmt, begin, end, brk, cont, thr, parent);
    return;
  }
  if (const auto *for_stmt = llvm::dyn_cast<clang::ForStmt>(stmt)) {
    visit_for(for_stmt, begin, end, brk, cont, thr, parent);
    return;
  }
  if (const auto *range_for = llvm::dyn_cast<clang::CXXForRangeStmt>(stmt)) {
    visit_range_for(range_for, begin, end, brk, cont, thr, parent);
    return;
  }
  if (const auto *while_stmt = llvm::dyn_cast<clang::WhileStmt>(stmt)) {
    visit_while(while_stmt, begin, end, brk, cont, thr, parent);
    return;
  }
  if (const auto *do_stmt = llvm::dyn_cast<clang::DoStmt>(stmt)) {
    visit_do(do_stmt, begin, end, brk, cont, thr, parent);
    return;
  }
  if (const auto *switch_stmt = llvm::dyn_cast<clang::SwitchStmt>(stmt)) {
    visit_switch(switch_stmt, begin, end, brk, cont, thr, parent);
    return;
  }
  if (const auto *try_stmt = llvm::dyn_cast<clang::CXXTryStmt>(stmt)) {
    visit_try(try_stmt, begin, end, brk, cont, thr, parent);
    return;
  }
  if (const auto *break_stmt = llvm::dyn_cast<clang::BreakStmt>(stmt)) {
    CfgNode *node = graph_->create_node(NodeKind::Break, break_stmt, "break");
    attach_metadata(node, break_stmt);
    set_branch(begin, node);
    set_branch(node, brk ? brk : end);
    return;
  }
  if (const auto *continue_stmt = llvm::dyn_cast<clang::ContinueStmt>(stmt)) {
    CfgNode *node = graph_->create_node(NodeKind::Continue, continue_stmt, "continue");
    attach_metadata(node, continue_stmt);
    set_branch(begin, node);
    set_branch(node, cont ? cont : end);
    return;
  }
  if (const auto *goto_stmt = llvm::dyn_cast<clang::GotoStmt>(stmt)) {
    const std::string label_name = goto_stmt->getLabel()->getNameAsString();
    CfgNode *&label_node = labels_[label_name];
    if (!label_node) {
      label_node = graph_->create_node(NodeKind::MarkFlag, goto_stmt, label_name + ":");
    }
    CfgNode *node = graph_->create_node(NodeKind::GoTo, goto_stmt, "goto " + label_name);
    attach_metadata(node, goto_stmt);
    set_branch(begin, node);
    set_branch(node, label_node);
    return;
  }
  if (const auto *label_stmt = llvm::dyn_cast<clang::LabelStmt>(stmt)) {
    const std::string label_name =
        label_stmt->getDecl() ? label_stmt->getDecl()->getNameAsString() : "";
    CfgNode *&label_node = labels_[label_name];
    if (!label_node) {
      label_node = graph_->create_node(NodeKind::MarkFlag, label_stmt, label_name + ":");
      attach_metadata(label_node, label_stmt);
    }
    set_branch(begin, label_node);
    visit_statement(label_stmt->getSubStmt(), label_node, end, brk, cont, thr, parent);
    return;
  }
  if (const auto *case_stmt = llvm::dyn_cast<clang::CaseStmt>(stmt)) {
    CfgNode *node = graph_->create_node(NodeKind::Case, case_stmt, stmt_text(case_stmt));
    attach_metadata(node, case_stmt);
    set_branch(begin, node);
    visit_statement(case_stmt->getSubStmt(), node, end, brk, cont, thr, parent);
    return;
  }
  if (const auto *default_stmt = llvm::dyn_cast<clang::DefaultStmt>(stmt)) {
    CfgNode *node = graph_->create_node(NodeKind::Default, default_stmt, "default");
    attach_metadata(node, default_stmt);
    set_branch(begin, node);
    visit_statement(default_stmt->getSubStmt(), node, end, brk, cont, thr, parent);
    return;
  }

  visit_simple(stmt, begin, end, thr, parent);
}

void CfgBuilder::link_and_collect(CfgNode *root, std::vector<CfgNode *> &out) {
  std::unordered_set<CfgNode *> visited;
  std::function<void(CfgNode *)> walk = [&](CfgNode *node) {
    if (!node || visited.count(node)) {
      return;
    }
    visited.insert(node);
    if (node->kind != NodeKind::Forward) {
      out.push_back(node);
    }
    if (!node->multi_targets.empty()) {
      for (CfgNode *target : node->multi_targets) {
        walk(target);
      }
      return;
    }
    CfgNode *true_target = next_concrete(node->true_target);
    CfgNode *false_target = next_concrete(node->false_target);
    node->true_target = true_target;
    node->false_target = false_target;
    walk(true_target);
    walk(false_target);
  };
  walk(root);
}

void CfgBuilder::remove_forwards(std::vector<CfgNode *> &nodes) {
  nodes.erase(std::remove_if(nodes.begin(), nodes.end(),
                             [](CfgNode *node) { return node->kind == NodeKind::Forward; }),
              nodes.end());
}

void CfgBuilder::resolve_forward_locations(std::vector<CfgNode *> &nodes) {
  auto contains_location = [](const llvm::json::Object &outer, const llvm::json::Object &inner) {
    auto outer_offset = outer.getInteger("offset");
    auto outer_end = outer.getInteger("end_offset");
    auto inner_offset = inner.getInteger("offset");
    if (!outer_offset || !inner_offset) {
      return false;
    }
    int64_t outer_len = outer_end ? *outer_end - *outer_offset : 0;
    int64_t inner_len = inner.getInteger("end_offset").value_or(*inner_offset) - *inner_offset;
    return *inner_offset >= *outer_offset && (*inner_offset + inner_len) <= (*outer_offset + outer_len);
  };

  for (CfgNode *node : nodes) {
    if (node->true_target && node->true_target->kind == NodeKind::Forward &&
        !node->true_target->location.empty()) {
      for (CfgNode *candidate : nodes) {
        if (!candidate->location.empty() &&
            contains_location(node->true_target->location, candidate->location)) {
          node->true_target = candidate;
          break;
        }
      }
    }
    if (node->false_target && node->false_target->kind == NodeKind::Forward &&
        !node->false_target->location.empty()) {
      for (CfgNode *candidate : nodes) {
        if (!candidate->location.empty() &&
            contains_location(node->false_target->location, candidate->location)) {
          node->false_target = candidate;
          break;
        }
      }
    }
  }
}

void CfgBuilder::fix_parents(std::vector<CfgNode *> &nodes) {
  for (CfgNode *node : nodes) {
    if (node->parent && node->parent->kind == NodeKind::Forward) {
      node->parent = next_concrete(node->parent);
    }
  }
}

bool CfgBuilder::is_complex_condition(const CfgNode *node) const {
  if (!node || node->kind == NodeKind::ConditionElement || !node->ast) {
    return false;
  }
  const auto *expr = llvm::dyn_cast<clang::Expr>(node->ast);
  expr = normalize_condition(expr);
  const auto *binop = llvm::dyn_cast<clang::BinaryOperator>(expr);
  return binop && (binop->getOpcode() == clang::BO_LAnd || binop->getOpcode() == clang::BO_LOr);
}

void CfgBuilder::split_complex_condition(CfgNode *node, CfgGraph &graph) {
  const auto *expr = llvm::dyn_cast<clang::Expr>(node->ast);
  expr = normalize_condition(expr);
  const auto *binop = llvm::dyn_cast<clang::BinaryOperator>(expr);
  if (!binop) {
    return;
  }

  const clang::Expr *left_expr = binop->getLHS();
  const clang::Expr *right_expr = binop->getRHS();
  CfgNode *parent = node->parent;
  CfgNode *true_target = node->true_target;
  CfgNode *false_target = node->false_target;

  CfgNode *left_node = graph.create_node(NodeKind::ConditionElement, left_expr, stmt_text(left_expr));
  attach_metadata(left_node, left_expr);
  CfgNode *right_node =
      graph.create_node(NodeKind::ConditionElement, right_expr, stmt_text(right_expr));
  attach_metadata(right_node, right_expr);

  if (binop->getOpcode() == clang::BO_LAnd) {
    set_true(left_node, right_node);
    set_false(left_node, false_target);
    set_true(right_node, true_target);
    set_false(right_node, false_target);
    right_node->parent = left_node;
  } else {
    set_true(left_node, true_target);
    set_false(left_node, right_node);
    set_true(right_node, true_target);
    set_false(right_node, false_target);
    right_node->parent = left_node;
  }
  left_node->parent = parent;

  for (CfgNode *candidate : graph.nodes) {
    auto redirect = [&](CfgNode *&edge) {
      if (edge == node) {
        edge = left_node;
      }
    };
    redirect(candidate->true_target);
    redirect(candidate->false_target);
    for (CfgNode *&edge : candidate->multi_targets) {
      redirect(edge);
    }
  }

  graph.nodes.erase(std::remove(graph.nodes.begin(), graph.nodes.end(), node),
                    graph.nodes.end());
  graph.nodes.push_back(left_node);
  graph.nodes.push_back(right_node);
}

void CfgBuilder::split_sub_conditions(CfgGraph &graph) {
  bool changed = true;
  while (changed) {
    changed = false;
    for (CfgNode *node : graph.nodes) {
      if (is_condition_kind(node->kind) && is_complex_condition(node)) {
        split_complex_condition(node, graph);
        changed = true;
        break;
      }
    }
  }
}

llvm::json::Value cfg_to_json(const CfgGraph &graph, clang::ASTContext *ctx,
                              const clang::FunctionDecl *decl, CoverageKind kind) {
  llvm::json::Object root;
  root["cfg_engine"] = "custom";
  root["coverage_kind"] = kind == CoverageKind::MCDC ? "mcdc" : "branch";
  root["function"] = decl->getQualifiedNameAsString();
  if (std::string usr = usr_for_decl(decl); !usr.empty()) {
    root["function_usr"] = usr;
    root["function_stable_id"] = usr;
  }
  root["entry_node_id"] = graph.begin_node ? graph.begin_node->id : -1;
  root["exit_node_id"] = graph.end_node ? graph.end_node->id : -1;

  llvm::json::Array nodes_arr;
  llvm::json::Array edges_arr;
  std::unordered_set<std::string> edge_seen;

  auto add_edge = [&](int from, int to, const char *label) {
    if (from < 0 || to < 0) {
      return;
    }
    std::string key = std::to_string(from) + "->" + std::to_string(to) + ":" + label;
    if (!edge_seen.insert(key).second) {
      return;
    }
    llvm::json::Object edge;
    edge["from"] = from;
    edge["to"] = to;
    edge["kind"] = label;
    edges_arr.push_back(std::move(edge));
  };

  for (const CfgNode *node : graph.nodes) {
    llvm::json::Object obj;
    obj["id"] = node->id;
    obj["kind"] = node_kind_name(node->kind);
    obj["content"] = node->content;
    obj["special"] = node->special;
    obj["normal"] = !node->special;
    if (!node->stable_id.empty()) {
      obj["stable_id"] = node->stable_id;
    }
    if (!node->location.empty()) {
      llvm::json::Object loc = node->location;
      obj["location"] = llvm::json::Value(std::move(loc));
    }
    if (node->true_target) {
      obj["true_target"] = node->true_target->id;
    }
    if (node->false_target) {
      obj["false_target"] = node->false_target->id;
    }
    if (node->parent) {
      obj["parent"] = node->parent->id;
    }
    if (!node->multi_targets.empty()) {
      llvm::json::Array targets;
      for (const CfgNode *target : node->multi_targets) {
        targets.push_back(target->id);
      }
      obj["multi_targets"] = std::move(targets);
    }
    nodes_arr.push_back(std::move(obj));

    if (!node->multi_targets.empty()) {
      for (const CfgNode *target : node->multi_targets) {
        add_edge(node->id, target->id, "case");
      }
      continue;
    }

    if (node->true_target && node->false_target && node->true_target == node->false_target) {
      add_edge(node->id, node->true_target->id, "unconditional");
    } else {
      if (node->true_target) {
        add_edge(node->id, node->true_target->id, "true");
      }
      if (node->false_target) {
        add_edge(node->id, node->false_target->id, "false");
      }
    }
  }

  root["nodes"] = std::move(nodes_arr);
  root["edges"] = std::move(edges_arr);
  (void)ctx;
  return llvm::json::Value(std::move(root));
}

} // namespace parser::custom