#include "ParserContext.h"

namespace parser {

std::string ParserContext::remap_path(const std::string &path) const {
  if (path_remap.empty()) {
    return path;
  }
  if (path.size() >= path_remap.from_prefix.size() &&
      path.compare(0, path_remap.from_prefix.size(), path_remap.from_prefix) == 0) {
    return path_remap.to_prefix + path.substr(path_remap.from_prefix.size());
  }
  return path;
}

bool ParserContext::should_build_cfg_for(const std::string &qualified_name) const {
  if (!target_function.empty()) {
    return qualified_name == target_function;
  }
  return cfg_all;
}

} // namespace parser