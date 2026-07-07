#pragma once

#include "ParserContext.h"

#include "clang/Frontend/FrontendAction.h"

namespace parser {

std::unique_ptr<clang::FrontendAction> create_parse_action(ParserContext &context);

} // namespace parser