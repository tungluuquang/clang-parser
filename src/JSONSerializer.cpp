#include "JSONSerializer.h"

#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/raw_ostream.h"

namespace parser {

std::string serialize_pretty(const llvm::json::Value &value) {
  std::string json;
  llvm::raw_string_ostream os(json);
  os << llvm::formatv("{0:2}", value);
  os.flush();
  return json;
}

} // namespace parser