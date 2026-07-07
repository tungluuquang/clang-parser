#include "NodeRegistry.h"

namespace parser {

uint64_t NodeRegistry::id_for(const clang::Decl *decl) {
  if (!decl) {
    return 0;
  }
  auto it = decl_ids_.find(decl);
  if (it != decl_ids_.end()) {
    return it->second;
  }
  uint64_t id = ++counter_;
  decl_ids_[decl] = id;
  return id;
}

uint64_t NodeRegistry::id_for(const clang::Stmt *stmt) {
  if (!stmt) {
    return 0;
  }
  auto it = stmt_ids_.find(stmt);
  if (it != stmt_ids_.end()) {
    return it->second;
  }
  uint64_t id = ++counter_;
  stmt_ids_[stmt] = id;
  return id;
}

} // namespace parser