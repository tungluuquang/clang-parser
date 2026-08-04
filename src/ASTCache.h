#pragma once

#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace parser {

struct CacheMeta {
  std::string source_path;
  int64_t source_mtime = 0;
  std::string command_hash;
  std::string pch_hash;
  std::string parser_version;
  std::string s3_etag;
  std::string environment_id;
};

struct FailedCacheRecord {
  std::string source_path;
  std::string command_hash;
  std::string stderr_output;
  int exit_code = 1;
  int64_t source_mtime = 0;
};

std::string cache_filename(llvm::StringRef source_path, llvm::StringRef command_hash);
std::string command_hash_from_args(const std::vector<std::string> &args);

bool get_file_mtime(llvm::StringRef path, int64_t &mtime_out);
bool is_cache_valid(llvm::StringRef source_path, llvm::StringRef cache_path,
                    llvm::StringRef command_hash,
                    llvm::StringRef pch_hash = {},
                    llvm::StringRef parser_version = {},
                    llvm::StringRef environment_id = {});
bool is_failed_cache_valid(llvm::StringRef source_path, llvm::StringRef failed_path,
                           llvm::StringRef command_hash);

std::optional<CacheMeta> read_cache_meta(llvm::StringRef meta_path);
bool write_cache_meta(llvm::StringRef meta_path, const CacheMeta &meta);
bool write_failed_record(llvm::StringRef failed_path, const FailedCacheRecord &record);
std::optional<FailedCacheRecord> read_failed_record(llvm::StringRef failed_path);

std::string meta_path_for(llvm::StringRef ast_path);
std::string failed_path_for(llvm::StringRef ast_path);

} // namespace parser