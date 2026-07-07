#pragma once

#include "llvm/ADT/StringRef.h"

#include <string>
#include <vector>

namespace parser {

std::string md5_short_hash(llvm::StringRef input);

enum class SourceLanguage { C, CXX, CXXHeader, Unknown };

SourceLanguage detect_language(const std::string &path);
std::vector<std::string> language_args(const std::string &path);
std::vector<std::string> smart_include_dirs(const std::string &project_dir);
bool is_compiler_generated_stub(const std::string &path);

} // namespace parser