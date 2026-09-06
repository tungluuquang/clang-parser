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

/**
 * Detect system include dirs (libstdc++ + clang builtin + system headers)
 * by running `clang++ -E -v -x c++ /dev/null` and parsing the output.
 * Returns them as `-isystem <dir>` arguments suitable for prepending to
 * the compile command.
 *
 * The result is cached after the first call.
 */
std::vector<std::string> system_include_args();

} // namespace parser