#include "ASTCache.h"

#include "PathUtils.h"

#include "llvm/Support/JSON.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

namespace parser {

std::string cache_filename(llvm::StringRef source_path, llvm::StringRef command_hash) {
  std::string path_hash = md5_short_hash(source_path);
  llvm::StringRef base = llvm::sys::path::filename(source_path);
  llvm::StringRef name = llvm::sys::path::stem(base);
  std::string cmd_hash = command_hash.empty() ? "nocmd" : md5_short_hash(command_hash);
  return (name + "_" + path_hash + "_" + cmd_hash + ".ast").str();
}

std::string command_hash_from_args(const std::vector<std::string> &args) {
  std::string joined;
  for (size_t i = 0; i < args.size(); ++i) {
    if (i > 0) {
      joined.push_back('\0');
    }
    joined += args[i];
  }
  return md5_short_hash(joined);
}

bool get_file_mtime(llvm::StringRef path, int64_t &mtime_out) {
  llvm::sys::fs::file_status status;
  if (llvm::sys::fs::status(path, status)) {
    return false;
  }
  mtime_out = status.getLastModificationTime().time_since_epoch().count();
  return true;
}

std::string meta_path_for(llvm::StringRef ast_path) {
  return (ast_path + ".meta").str();
}

std::string failed_path_for(llvm::StringRef ast_path) {
  return (ast_path + ".failed").str();
}

bool is_cache_valid(llvm::StringRef source_path, llvm::StringRef cache_path,
                    llvm::StringRef command_hash, llvm::StringRef pch_hash,
                    llvm::StringRef parser_version, llvm::StringRef environment_id) {
  llvm::sys::fs::file_status src_status;
  llvm::sys::fs::file_status cache_status;
  if (llvm::sys::fs::status(source_path, src_status)) {
    return false;
  }
  if (llvm::sys::fs::status(cache_path, cache_status)) {
    return false;
  }
  if (cache_status.getLastModificationTime() < src_status.getLastModificationTime()) {
    return false;
  }

  auto meta = read_cache_meta(meta_path_for(cache_path));
  if (!meta) {
    return false;
  }

  int64_t source_mtime = 0;
  if (!get_file_mtime(source_path, source_mtime)) {
    return false;
  }
  if (meta->source_mtime != source_mtime) {
    return false;
  }
  if (meta->command_hash != command_hash.str()) {
    return false;
  }
  if (!pch_hash.empty() && meta->pch_hash != pch_hash.str()) {
    return false;
  }
  if (!parser_version.empty() && !meta->parser_version.empty() &&
      meta->parser_version != parser_version.str()) {
    return false;
  }
  if (!environment_id.empty() && !meta->environment_id.empty() &&
      meta->environment_id != environment_id.str()) {
    return false;
  }
  return true;
}

bool is_failed_cache_valid(llvm::StringRef source_path, llvm::StringRef failed_path,
                           llvm::StringRef command_hash) {
  auto record = read_failed_record(failed_path);
  if (!record) {
    return false;
  }

  int64_t source_mtime = 0;
  if (!get_file_mtime(source_path, source_mtime)) {
    return false;
  }
  if (record->source_mtime != source_mtime) {
    return false;
  }
  return record->command_hash == command_hash.str();
}

std::optional<CacheMeta> read_cache_meta(llvm::StringRef meta_path) {
  auto buffer = llvm::MemoryBuffer::getFile(meta_path);
  if (!buffer) {
    return std::nullopt;
  }

  auto parsed = llvm::json::parse(buffer->get()->getBuffer());
  if (!parsed) {
    return std::nullopt;
  }

  auto *obj = parsed->getAsObject();
  if (!obj) {
    return std::nullopt;
  }

  CacheMeta meta;
  if (auto source = obj->getString("source")) {
    meta.source_path = source->str();
  }
  if (auto mtime = obj->getInteger("source_mtime")) {
    meta.source_mtime = *mtime;
  }
  if (auto hash = obj->getString("command_hash")) {
    meta.command_hash = hash->str();
  }
  if (auto pch = obj->getString("pch_hash")) {
    meta.pch_hash = pch->str();
  }
  if (auto version = obj->getString("parser_version")) {
    meta.parser_version = version->str();
  }
  if (auto env_id = obj->getString("environment_id")) {
    meta.environment_id = env_id->str();
  }
  if (auto etag = obj->getString("s3_etag")) {
    meta.s3_etag = etag->str();
  }
  return meta;
}

bool write_cache_meta(llvm::StringRef meta_path, const CacheMeta &meta) {
  llvm::json::Object obj;
  obj["source"] = meta.source_path;
  obj["source_mtime"] = meta.source_mtime;
  obj["command_hash"] = meta.command_hash;
  if (!meta.pch_hash.empty()) {
    obj["pch_hash"] = meta.pch_hash;
  }
  if (!meta.parser_version.empty()) {
    obj["parser_version"] = meta.parser_version;
  }
  if (!meta.environment_id.empty()) {
    obj["environment_id"] = meta.environment_id;
  }
  if (!meta.s3_etag.empty()) {
    obj["s3_etag"] = meta.s3_etag;
  }

  std::error_code ec;
  llvm::raw_fd_ostream out(meta_path, ec, llvm::sys::fs::OF_Text);
  if (ec) {
    return false;
  }
  out << llvm::formatv("{0:2}", llvm::json::Value(std::move(obj))) << "\n";
  return true;
}

bool write_failed_record(llvm::StringRef failed_path, const FailedCacheRecord &record) {
  llvm::json::Object obj;
  obj["source"] = record.source_path;
  obj["command_hash"] = record.command_hash;
  obj["stderr"] = record.stderr_output;
  obj["exit_code"] = record.exit_code;
  obj["source_mtime"] = record.source_mtime;

  std::error_code ec;
  llvm::raw_fd_ostream out(failed_path, ec, llvm::sys::fs::OF_Text);
  if (ec) {
    return false;
  }
  out << llvm::formatv("{0:2}", llvm::json::Value(std::move(obj))) << "\n";
  return true;
}

std::optional<FailedCacheRecord> read_failed_record(llvm::StringRef failed_path) {
  auto buffer = llvm::MemoryBuffer::getFile(failed_path);
  if (!buffer) {
    return std::nullopt;
  }

  auto parsed = llvm::json::parse(buffer->get()->getBuffer());
  if (!parsed) {
    return std::nullopt;
  }

  auto *obj = parsed->getAsObject();
  if (!obj) {
    return std::nullopt;
  }

  FailedCacheRecord record;
  if (auto source = obj->getString("source")) {
    record.source_path = source->str();
  }
  if (auto hash = obj->getString("command_hash")) {
    record.command_hash = hash->str();
  }
  if (auto stderr_out = obj->getString("stderr")) {
    record.stderr_output = stderr_out->str();
  }
  if (auto exit_code = obj->getInteger("exit_code")) {
    record.exit_code = static_cast<int>(*exit_code);
  }
  if (auto mtime = obj->getInteger("source_mtime")) {
    record.source_mtime = *mtime;
  }
  return record;
}

} // namespace parser