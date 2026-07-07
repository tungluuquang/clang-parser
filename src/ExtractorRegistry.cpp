#include "IExtractor.h"

#include "CursorExtractor.h"
#include "DiagExtractor.h"
#include "IncludeExtractor.h"
#include "MacroExtractor.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"

#include <algorithm>

namespace parser {

std::vector<std::string> default_extractor_names() {
  return {"cursor", "includes", "macros", "diags"};
}

std::vector<std::string> parse_extractor_names(const std::string &spec) {
  if (spec.empty()) {
    return default_extractor_names();
  }

  llvm::SmallVector<llvm::StringRef, 4> parts;
  llvm::StringRef(spec).split(parts, ',', -1, false);
  std::vector<std::string> names;
  names.reserve(parts.size());
  for (llvm::StringRef part : parts) {
    std::string trimmed = part.trim().lower();
    if (!trimmed.empty()) {
      names.push_back(trimmed);
    }
  }
  return names.empty() ? default_extractor_names() : names;
}

bool is_extractor_enabled(const ParserContext &context, const std::string &name) {
  const auto &enabled = context.enabled_extractors;
  return std::find(enabled.begin(), enabled.end(), name) != enabled.end();
}

std::vector<std::unique_ptr<IExtractor>>
create_extractors(ParserContext &context, const std::string &filepath) {
  std::vector<std::unique_ptr<IExtractor>> extractors;
  auto add = [&](std::unique_ptr<IExtractor> extractor) {
    if (is_extractor_enabled(context, extractor->name())) {
      extractors.push_back(std::move(extractor));
    }
  };

  add(std::make_unique<CursorExtractor>(context, filepath));
  add(std::make_unique<IncludeExtractor>(filepath));
  add(std::make_unique<MacroExtractor>());
  add(std::make_unique<DiagExtractor>());
  return extractors;
}

} // namespace parser