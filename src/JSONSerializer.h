#pragma once

#include "llvm/Support/JSON.h"

#include <string>

namespace parser {

std::string serialize_pretty(const llvm::json::Value &value);

} // namespace parser