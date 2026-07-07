#include "ClangResource.h"

#include "llvm/Support/FileSystem.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Program.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

namespace parser {

static bool is_valid_resource_dir(const std::string &path) {
  if (path.empty()) {
    return false;
  }
  llvm::SmallString<256> include_path(path);
  llvm::sys::path::append(include_path, "include");
  return llvm::sys::fs::is_directory(include_path);
}

static std::string run_clang_print_resource_dir() {
  auto clang_path = llvm::sys::findProgramByName("clang");
  if (!clang_path) {
    clang_path = llvm::sys::findProgramByName("clang-18");
  }
  if (!clang_path) {
    return "";
  }

  std::string command = *clang_path + " -print-resource-dir 2>/dev/null";
  std::array<char, 256> buffer{};
  std::string output;
  std::unique_ptr<FILE, decltype(&pclose)> pipe(popen(command.c_str(), "r"), pclose);
  if (!pipe) {
    return "";
  }
  while (fgets(buffer.data(), buffer.size(), pipe.get()) != nullptr) {
    output += buffer.data();
  }
  while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) {
    output.pop_back();
  }
  return output;
}

std::string detect_clang_resource_dir() {
  if (const char *env = std::getenv("CLANG_RESOURCE_DIR")) {
    if (is_valid_resource_dir(env)) {
      return env;
    }
  }

  const std::vector<std::string> docker_candidates = {
      "/app/clang-resource/18",
      "/app/clang-resource",
  };
  for (const auto &candidate : docker_candidates) {
    if (is_valid_resource_dir(candidate)) {
      return candidate;
    }
  }

  std::string from_clang = run_clang_print_resource_dir();
  if (is_valid_resource_dir(from_clang)) {
    return from_clang;
  }

  return "";
}

} // namespace parser