#pragma once

#include "clang/AST/Decl.h"
#include "clang/AST/Stmt.h"

#include <cstdint>
#include <unordered_map>

namespace parser {

class NodeRegistry {
public:
  uint64_t id_for(const clang::Decl *decl);
  uint64_t id_for(const clang::Stmt *stmt);
  uint64_t next_id() { return ++counter_; }

private:
  uint64_t counter_ = 0;
  std::unordered_map<const clang::Decl *, uint64_t> decl_ids_;
  std::unordered_map<const clang::Stmt *, uint64_t> stmt_ids_;
};

} // namespace parser