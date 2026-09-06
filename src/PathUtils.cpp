#include "PathUtils.h"

#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MD5.h"
#include "llvm/Support/Path.h"
#include "llvm/ADT/SmallString.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <set>
#include <string>

namespace parser {

std::string md5_short_hash(llvm::StringRef input) {
  llvm::MD5 hash;
  hash.update(input);
  llvm::MD5::MD5Result result;
  hash.final(result);
  llvm::SmallString<32> hex;
  llvm::MD5::stringifyResult(result, hex);
  return std::string(hex.str().substr(0, 12));
}

SourceLanguage detect_language(const std::string &path) {
  llvm::StringRef ext = llvm::sys::path::extension(path);
  if (ext.equals_insensitive(".c")) {
    return SourceLanguage::C;
  }
  if (ext.equals_insensitive(".h")) {
    return SourceLanguage::CXXHeader;
  }
  if (ext.equals_insensitive(".cpp") || ext.equals_insensitive(".cc") ||
      ext.equals_insensitive(".cxx") || ext.equals_insensitive(".hpp")) {
    return SourceLanguage::CXX;
  }
  return SourceLanguage::Unknown;
}

static std::string language_mode(SourceLanguage lang) {
  switch (lang) {
  case SourceLanguage::C:
    return "c";
  case SourceLanguage::CXX:
    return "c++";
  case SourceLanguage::CXXHeader:
    return "c++-header";
  default:
    return "c++";
  }
}

std::vector<std::string> language_args(const std::string &path) {
  SourceLanguage lang = detect_language(path);
  if (lang == SourceLanguage::Unknown) {
    return {"-x", "c++"};
  }
  return {"-x", language_mode(lang)};
}

std::vector<std::string> system_include_args() {
  static const std::vector<std::string> cached = [] {
    // Parse `clang++ -E -v -x c++ /dev/null` header-search output into
    // `-isystem <dir>` args, mimicking how the clang++ driver boots the
    // standard library + system headers for LibTooling (which does NOT
    // auto-add them the way a real compile does).
    std::vector<std::string> out;
    std::string command =
        "clang++ -E -v -x c++ /dev/null 2>&1 </dev/null";
    std::array<char, 256> buffer{};
    std::unique_ptr<FILE, decltype(&pclose)> pipe(popen(command.c_str(), "r"),
                                                  pclose);
    if (!pipe) {
      return out;
    }
    std::string line;
    while (fgets(buffer.data(), buffer.size(), pipe.get()) != nullptr) {
      line.assign(buffer.data());
      // Output is a whitespace-prefixed absolute path (e.g. " /usr/include/...").
      std::string trimmed;
      trimmed.reserve(line.size());
      for (char ch : line) {
        if (ch == '\n' || ch == '\r') {
          continue;
        }
        if (trimmed.empty() && (ch == ' ' || ch == '\t')) {
          continue;
        }
        trimmed.push_back(ch);
      }
      if (trimmed.empty() || trimmed[0] != '/') {
        continue;
      }
      out.push_back("-isystem");
      out.push_back(trimmed);
    }
    if (out.empty()) {
      // Safe fallback: import a few standard well-known dirs.
      const char *fallback[] = {
          "/usr/include/c++/13",
          "/usr/include/x86_64-linux-gnu/c++/13",
          "/usr/include/c++/13/backward",
          "/usr/local/include",
          "/usr/include/x86_64-linux-gnu",
          "/usr/include",
      };
      for (const char *d : fallback) {
        if (llvm::sys::fs::is_directory(d)) {
          out.push_back("-isystem");
          out.push_back(d);
        }
      }
    }
    return out;
  }();
  return cached;
}


std::vector<std::string> smart_include_dirs(const std::string &project_dir) {
  std::set<std::string> include_dirs;
  namespace fs = std::filesystem;

  const std::vector<std::string> preferred = {"include", "inc", "src", "public", "headers"};
  for (const auto &name : preferred) {
    fs::path candidate = fs::path(project_dir) / name;
    if (fs::is_directory(candidate)) {
      include_dirs.insert(fs::canonical(candidate).string());
    }
  }

  try {
    for (const auto &entry : fs::recursive_directory_iterator(
             project_dir, fs::directory_options::skip_permission_denied)) {
      if (!entry.is_regular_file()) {
        continue;
      }
      llvm::StringRef ext = llvm::sys::path::extension(entry.path().string());
      if (!ext.equals_insensitive(".h") && !ext.equals_insensitive(".hpp")) {
        continue;
      }
      include_dirs.insert(entry.path().parent_path().string());
      if (include_dirs.size() >= 64) {
        break;
      }
    }
  } catch (const fs::filesystem_error &) {
    include_dirs.insert(project_dir);
  }

  if (include_dirs.empty()) {
    include_dirs.insert(project_dir);
  }

  return {include_dirs.begin(), include_dirs.end()};
}

bool is_compiler_generated_stub(const std::string &path) {
  llvm::StringRef filename = llvm::sys::path::filename(path);
  return filename.contains("CompilerId") || filename.contains("compiler_id");
}

} // namespace parser