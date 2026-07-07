#include "ASTCache.h"
#include "PathUtils.h"

#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

static std::string make_temp_dir() {
  llvm::SmallString<128> path;
  llvm::sys::path::system_temp_directory(true, path);
  llvm::sys::fs::createUniqueDirectory("parser-cache-test", path);
  return std::string(path.str());
}

static bool write_text_file(const std::string &path, const std::string &content) {
  std::ofstream out(path);
  if (!out.is_open()) {
    return false;
  }
  out << content;
  return true;
}

static void test_cache_filename_changes_with_command_hash() {
  std::string a = parser::cache_filename("/tmp/foo.cpp", "hash-a");
  std::string b = parser::cache_filename("/tmp/foo.cpp", "hash-b");
  assert(a != b);
  assert(a.find("foo_") != std::string::npos);
  assert(a.size() >= 4 && a.compare(a.size() - 4, 4, ".ast") == 0);
}

static void test_command_hash_stable() {
  std::vector<std::string> args = {"clang++", "-std=c++17", "-c", "main.cpp"};
  std::string h1 = parser::command_hash_from_args(args);
  std::string h2 = parser::command_hash_from_args(args);
  assert(h1 == h2);
  assert(h1.size() == 12);
}

static void test_cache_valid_requires_meta_and_hash() {
  std::string dir = make_temp_dir();
  std::string source = dir + "/source.cpp";
  std::string ast = dir + "/source_abcd1234_abcd5678abcd.ast";
  std::string meta = parser::meta_path_for(ast);

  assert(write_text_file(source, "int main() { return 0; }\n"));
  assert(write_text_file(ast, "AST"));
  assert(!parser::is_cache_valid(source, ast, "expected-hash"));

  int64_t mtime = 0;
  assert(parser::get_file_mtime(source, mtime));

  parser::CacheMeta cache_meta;
  cache_meta.source_path = source;
  cache_meta.source_mtime = mtime;
  cache_meta.command_hash = "expected-hash";
  assert(parser::write_cache_meta(meta, cache_meta));
  assert(parser::is_cache_valid(source, ast, "expected-hash"));
  assert(!parser::is_cache_valid(source, ast, "other-hash"));
}

static void test_failed_record_roundtrip() {
  std::string dir = make_temp_dir();
  std::string failed = dir + "/broken.ast.failed";

  parser::FailedCacheRecord record;
  record.source_path = dir + "/broken.cpp";
  record.command_hash = "cmd-hash";
  record.stderr_output = "error: expected ';' after expression";
  record.exit_code = 1;
  record.source_mtime = 42;

  assert(parser::write_failed_record(failed, record));
  auto loaded = parser::read_failed_record(failed);
  assert(loaded.has_value());
  assert(loaded->stderr_output == record.stderr_output);
  assert(loaded->command_hash == record.command_hash);
}

static void test_language_detection() {
  assert(parser::detect_language("main.c") == parser::SourceLanguage::C);
  assert(parser::detect_language("main.cpp") == parser::SourceLanguage::CXX);
  assert(parser::detect_language("header.h") == parser::SourceLanguage::CXXHeader);

  auto c_args = parser::language_args("file.c");
  assert(c_args.size() == 2);
  assert(c_args[0] == "-x");
  assert(c_args[1] == "c");
}

static void test_compiler_stub_detection() {
  assert(parser::is_compiler_generated_stub("/tmp/CMakeCXXCompilerId.cpp"));
  assert(!parser::is_compiler_generated_stub("/tmp/main.cpp"));
}

static void test_cache_invalidates_on_pch_hash_change() {
  std::string dir = make_temp_dir();
  std::string source = dir + "/source.cpp";
  std::string ast = dir + "/source_abcd1234_abcd5678abcd.ast";
  std::string meta = parser::meta_path_for(ast);

  assert(write_text_file(source, "int main() { return 0; }\n"));
  assert(write_text_file(ast, "AST"));

  int64_t mtime = 0;
  assert(parser::get_file_mtime(source, mtime));

  parser::CacheMeta cache_meta;
  cache_meta.source_path = source;
  cache_meta.source_mtime = mtime;
  cache_meta.command_hash = "expected-hash";
  cache_meta.pch_hash = "pch-v1";
  cache_meta.parser_version = "1.3.0";
  assert(parser::write_cache_meta(meta, cache_meta));
  assert(parser::is_cache_valid(source, ast, "expected-hash", "pch-v1", "1.3.0"));
  assert(!parser::is_cache_valid(source, ast, "expected-hash", "pch-v2", "1.3.0"));
}

int main() {
  test_cache_filename_changes_with_command_hash();
  test_command_hash_stable();
  test_cache_valid_requires_meta_and_hash();
  test_failed_record_roundtrip();
  test_language_detection();
  test_compiler_stub_detection();
  test_cache_invalidates_on_pch_hash_change();
  std::cout << "ast_cache_test: all passed\n";
  return 0;
}