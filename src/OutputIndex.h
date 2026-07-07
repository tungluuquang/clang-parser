#pragma once

#include "ParserContext.h"

namespace parser {

bool write_output_index(const ParserContext &context, llvm::json::Object metadata);

llvm::json::Object build_output_index(const ParserContext &context,
                                      const llvm::json::Object &metadata);

} // namespace parser