#include "Errors.h"

namespace parser {

bool ErrorCollector::has_compile_errors() const {
  for (const auto &error : errors_) {
    if (error.kind == ErrorKind::CompileError) {
      return true;
    }
  }
  return false;
}

} // namespace parser