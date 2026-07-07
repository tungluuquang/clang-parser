#include "OutputIndex.h"

#include "JSONSerializer.h"
#include "SourceUtils.h"

#include <filesystem>
#include <fstream>

namespace parser {

llvm::json::Object build_output_index(const ParserContext &context,
                                      const llvm::json::Object &metadata) {
  llvm::json::Object index;
  index["metadata"] = llvm::json::Object(metadata);
  llvm::json::Array files_arr;

  for (size_t i = 0; i < context.results.size(); ++i) {
    const auto *file_obj = context.results[i].getAsObject();
    if (!file_obj) {
      continue;
    }

    llvm::json::Object file_entry;
    if (auto source = file_obj->getString("file")) {
      file_entry["source"] = *source;
    }
    file_entry["result_index"] = static_cast<int64_t>(i);

    llvm::json::Array function_index;
    if (const auto *functions = file_obj->getArray("functions")) {
      for (const auto &func_val : *functions) {
        const auto *func = func_val.getAsObject();
        if (!func) {
          continue;
        }
        llvm::json::Object fn_entry;
        if (auto name = func->getString("name")) {
          fn_entry["name"] = *name;
        }
        if (auto node_id = func->getInteger("node_id")) {
          fn_entry["node_id"] = *node_id;
        }
        if (auto usr = func->getString("usr")) {
          fn_entry["usr"] = *usr;
        }
        if (auto stable_id = func->getString("stable_id")) {
          fn_entry["stable_id"] = *stable_id;
        } else if (auto usr = func->getString("usr")) {
          fn_entry["stable_id"] = *usr;
        }
        bool has_cfg = func->getObject("cfg") != nullptr;
        fn_entry["has_cfg"] = has_cfg;
        if (has_cfg && !context.cfg_output_dir.empty()) {
          if (auto name = func->getString("name")) {
            fn_entry["cfg_path"] =
                (std::filesystem::path(context.cfg_output_dir) /
                 (sanitize_filename(*name) + ".json"))
                    .string();
          }
        }
        function_index.push_back(std::move(fn_entry));
      }
    }
    file_entry["functions"] = std::move(function_index);
    files_arr.push_back(std::move(file_entry));
  }

  index["files"] = std::move(files_arr);
  return index;
}

bool write_output_index(const ParserContext &context, llvm::json::Object metadata) {
  if (context.index_output_dir.empty()) {
    return false;
  }

  std::error_code ec;
  std::filesystem::create_directories(context.index_output_dir, ec);
  if (ec) {
    return false;
  }

  llvm::json::Object index = build_output_index(context, metadata);
  std::filesystem::path index_path =
      std::filesystem::path(context.index_output_dir) / "index.json";

  std::ofstream out(index_path);
  if (!out.is_open()) {
    return false;
  }
  out << serialize_pretty(llvm::json::Value(std::move(index))) << "\n";
  return true;
}

} // namespace parser