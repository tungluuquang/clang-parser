#pragma once

#include "ParserContext.h"

#include "llvm/Support/JSON.h"

#include <filesystem>

namespace parser {

/// Write separated output artifact files into output_dir:
///   metadata.json    - parse run metadata (timing, version, config)
///   index.json       - lightweight symbol index (file -> function names/ids)
///   symbols.json     - AST entities (functions[no cfg], classes, enums, typedefs, etc.)
///   cfg.json         - CFG graphs keyed by stable_id
///   diagnostics.json - compiler diagnostics
///   includes.json    - include graph (#include deps)
///   macros.json      - macro definitions
///
/// Returns true if all files were written successfully.
bool write_separated_outputs(const ParserContext &context,
                             const llvm::json::Object &metadata,
                             const std::filesystem::path &output_dir);

} // namespace parser
