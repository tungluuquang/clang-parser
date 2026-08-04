#include "OutputWriter.h"

#include "JSONSerializer.h"
#include "OutputIndex.h"
#include "SourceUtils.h"

#include "llvm/Support/JSON.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace parser {

namespace {

bool write_json_file(const std::filesystem::path &path,
                     const llvm::json::Value &value) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec) {
    return false;
  }
  std::ofstream out(path);
  if (!out.is_open()) {
    return false;
  }
  out << serialize_pretty(value) << "\n";
  return true;
}

} // namespace

bool write_separated_outputs(const ParserContext &context,
                             const llvm::json::Object &metadata,
                             const std::filesystem::path &output_dir) {
  bool ok = true;

  // ── metadata.json ────────────────────────────────────────────────────────
  ok &= write_json_file(output_dir / "metadata.json",
                        llvm::json::Value(llvm::json::Object(metadata)));

  // ── index.json ───────────────────────────────────────────────────────────
  llvm::json::Object index = build_output_index(context, metadata);
  ok &= write_json_file(output_dir / "index.json",
                        llvm::json::Value(std::move(index)));

  // Per-file iteration: split results[] into domain-specific arrays.
  // Each entry in context.results is a per-file JSON object produced by
  // ASTExtractor, containing keys: file, functions, classes, enums,
  // typedefs, namespaces, variables, templates, includes, deps,
  // diagnostics, macros.
  //
  // Output structure (arrays across all files, tagged with "file"):
  //   symbols.json      ← functions (cfg stripped), classes, enums, …
  //   cfg.json          ← keyed by stable_id: { stable_id → cfg_object }
  //   diagnostics.json  ← per-file diagnostic arrays
  //   includes.json     ← per-file include + dep arrays
  //   macros.json       ← per-file macro arrays

  llvm::json::Array symbols_files;  // [{file, functions, classes, enums, …}]
  llvm::json::Object cfg_map;       // { stable_id → cfg_object }
  llvm::json::Array diag_files;     // [{file, diagnostics}]
  llvm::json::Array include_files;  // [{file, includes, deps}]
  llvm::json::Array macro_files;    // [{file, macros}]

  static const llvm::StringLiteral kSymbolKeys[] = {
      "functions", "classes", "enums", "typedefs",
      "namespaces", "templates", "variables"};

  for (const auto &file_val : context.results) {
    const auto *file_obj = file_val.getAsObject();
    if (!file_obj) {
      continue;
    }

    auto file_name = file_obj->getString("file").value_or("");

    // ── symbols + cfg extraction ──────────────────────────────────────────
    {
      llvm::json::Object sym_entry;
      sym_entry["file"] = file_name;

      // Copy every symbol key, but for "functions" strip out embedded "cfg"
      // and collect it separately into cfg_map keyed by stable_id.
      for (const auto &key : kSymbolKeys) {
        const auto *arr = file_obj->getArray(key);
        if (!arr) {
          continue;
        }

        if (key == "functions") {
          llvm::json::Array funcs_stripped;
          for (const auto &fn_val : *arr) {
            const auto *fn = fn_val.getAsObject();
            if (!fn) {
              continue;
            }

            // Extract cfg from function before copying
            const auto *cfg_obj = fn->getObject("cfg");
            if (cfg_obj) {
              // Determine key: prefer stable_id, fall back to usr, then name
              std::string cfg_key;
              if (auto sid = fn->getString("stable_id")) {
                cfg_key = sid->str();
              } else if (auto usr = fn->getString("usr")) {
                cfg_key = usr->str();
              } else if (auto nm = fn->getString("name")) {
                cfg_key = nm->str();
              }
              if (!cfg_key.empty()) {
                cfg_map[cfg_key] = llvm::json::Object(*cfg_obj);
              }
            }

            // Copy function object without the "cfg" key
            llvm::json::Object fn_copy;
            for (const auto &kv : *fn) {
              if (kv.first != "cfg") {
                fn_copy[kv.first] = kv.second;
              }
            }
            funcs_stripped.push_back(std::move(fn_copy));
          }
          sym_entry["functions"] = std::move(funcs_stripped);
        } else {
          sym_entry[key] = llvm::json::Array(*arr);
        }
      }
      symbols_files.push_back(std::move(sym_entry));
    }

    // ── diagnostics ──────────────────────────────────────────────────────
    if (const auto *diags = file_obj->getArray("diagnostics")) {
      llvm::json::Object d;
      d["file"] = file_name;
      d["diagnostics"] = llvm::json::Array(*diags);
      diag_files.push_back(std::move(d));
    }

    // ── includes ─────────────────────────────────────────────────────────
    if (file_obj->getArray("includes") || file_obj->getArray("deps")) {
      llvm::json::Object inc;
      inc["file"] = file_name;
      if (const auto *arr = file_obj->getArray("includes")) {
        inc["includes"] = llvm::json::Array(*arr);
      }
      if (const auto *arr = file_obj->getArray("deps")) {
        inc["deps"] = llvm::json::Array(*arr);
      }
      include_files.push_back(std::move(inc));
    }

    // ── macros ───────────────────────────────────────────────────────────
    if (const auto *macros = file_obj->getArray("macros")) {
      llvm::json::Object m;
      m["file"] = file_name;
      m["macros"] = llvm::json::Array(*macros);
      macro_files.push_back(std::move(m));
    }
  }

  ok &= write_json_file(output_dir / "symbols.json",
                        llvm::json::Value(std::move(symbols_files)));
  ok &= write_json_file(output_dir / "cfg.json",
                        llvm::json::Value(std::move(cfg_map)));
  ok &= write_json_file(output_dir / "diagnostics.json",
                        llvm::json::Value(std::move(diag_files)));
  ok &= write_json_file(output_dir / "includes.json",
                        llvm::json::Value(std::move(include_files)));
  ok &= write_json_file(output_dir / "macros.json",
                        llvm::json::Value(std::move(macro_files)));

  return ok;
}

} // namespace parser
