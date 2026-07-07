#pragma once

#include "NodeRegistry.h"
#include "ParserContext.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"

#include "llvm/Support/JSON.h"

#include <optional>

namespace parser {

std::optional<llvm::json::Value> build_cfg_json(clang::ASTContext *ctx,
                                                const clang::FunctionDecl *decl,
                                                ParserContext &context,
                                                NodeRegistry &registry);

bool write_cfg_file(const llvm::json::Value &cfg, const std::string &function_name,
                    const std::string &output_dir);

} // namespace parser