#pragma once

#include "ParserContext.h"

#include "llvm/Support/CommandLine.h"

namespace parser {

extern llvm::cl::OptionCategory ToolCategory;
extern llvm::cl::opt<std::string> TargetFunction;
extern llvm::cl::opt<std::string> OutputDir;
extern llvm::cl::opt<std::string> CfgOutputDir;
extern llvm::cl::opt<std::string> IndexOutputDir;
extern llvm::cl::opt<std::string> CacheOutputDir;
extern llvm::cl::opt<std::string> PathRemapOption;
extern llvm::cl::opt<bool> CfgAll;
extern llvm::cl::opt<std::string> CfgEngine;
extern llvm::cl::opt<std::string> CfgCoverage;
extern llvm::cl::opt<bool> IncludeAnonymous;
extern llvm::cl::opt<bool> FullAst;
extern llvm::cl::opt<std::string> ProjectId;
extern llvm::cl::opt<std::string> PchFile;
extern llvm::cl::opt<std::string> EnvironmentId;
extern llvm::cl::opt<std::string> ExtractorsOption;

void populate_context(ParserContext &context);

} // namespace parser