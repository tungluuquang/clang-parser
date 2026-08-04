#include "CFGBuilder.h"

#include "CustomCfg.h"
#include "JSONSerializer.h"
#include "SourceUtils.h"
#include "StmtSerializer.h"

#include "clang/Analysis/CFG.h"

#include <filesystem>
#include <fstream>

namespace parser {

namespace {

custom::CoverageKind parse_custom_coverage_kind(const std::string &value) {
  if (value == "mcdc") {
    return custom::CoverageKind::MCDC;
  }
  return custom::CoverageKind::Branch;
}

std::optional<llvm::json::Value> build_clang_cfg_json(clang::ASTContext *ctx,
                                                        const clang::FunctionDecl *decl,
                                                        NodeRegistry &registry) {
  clang::CFG::BuildOptions options;
  std::unique_ptr<clang::CFG> cfg =
      clang::CFG::buildCFG(decl, decl->getBody(), ctx, options);
  if (!cfg) {
    return std::nullopt;
  }

  clang::PrintingPolicy policy(ctx->getLangOpts());
  policy.Indentation = 2;

  llvm::json::Object cfg_obj;
  cfg_obj["function"] = decl->getQualifiedNameAsString();
  cfg_obj["function_node_id"] = static_cast<int64_t>(registry.id_for(decl));
  if (std::string function_usr = usr_for_decl(decl); !function_usr.empty()) {
    cfg_obj["function_usr"] = function_usr;
    cfg_obj["function_stable_id"] = function_usr;
  }
  cfg_obj["entry_block_id"] = static_cast<int>(cfg->getEntry().getBlockID());
  cfg_obj["exit_block_id"] = static_cast<int>(cfg->getExit().getBlockID());

  llvm::json::Array blocks_arr;
  for (clang::CFG::const_iterator it = cfg->begin(), end = cfg->end(); it != end; ++it) {
    const clang::CFGBlock *block = *it;
    if (!block) {
      continue;
    }

    llvm::json::Object block_obj;
    block_obj["id"] = static_cast<int>(block->getBlockID());

    llvm::json::Array preds_arr;
    for (clang::CFGBlock::const_pred_iterator pi = block->pred_begin(),
                                              pe = block->pred_end();
         pi != pe; ++pi) {
      if (const clang::CFGBlock *pred = *pi) {
        preds_arr.push_back(static_cast<int>(pred->getBlockID()));
      }
    }
    block_obj["predecessors"] = std::move(preds_arr);

    llvm::json::Array succs_arr;
    for (clang::CFGBlock::const_succ_iterator si = block->succ_begin(),
                                              se = block->succ_end();
         si != se; ++si) {
      if (const clang::CFGBlock *succ = *si) {
        succs_arr.push_back(static_cast<int>(succ->getBlockID()));
      }
    }
    block_obj["successors"] = std::move(succs_arr);

    llvm::json::Array stmts_arr;
    for (clang::CFGBlock::const_iterator ei = block->begin(), ee = block->end(); ei != ee;
         ++ei) {
      clang::CFGElement elem = *ei;
      if (std::optional<clang::CFGStmt> cfg_stmt = elem.getAs<clang::CFGStmt>()) {
        const clang::Stmt *stmt = cfg_stmt->getStmt();
        if (stmt) {
          stmts_arr.push_back(serialize_stmt(ctx, stmt, registry, policy));
        }
      }
    }
    block_obj["statements"] = std::move(stmts_arr);

    if (const clang::Stmt *term = block->getTerminatorStmt()) {
      block_obj["terminator"] = serialize_stmt(ctx, term, registry, policy);
    } else {
      block_obj["terminator"] = nullptr;
    }

    blocks_arr.push_back(std::move(block_obj));
  }

  cfg_obj["blocks"] = std::move(blocks_arr);
  cfg_obj["cfg_engine"] = "clang";
  return llvm::json::Value(std::move(cfg_obj));
}

} // namespace

std::optional<llvm::json::Value> build_cfg_json(clang::ASTContext *ctx,
                                                const clang::FunctionDecl *decl,
                                                ParserContext &context,
                                                NodeRegistry &registry) {
  if (!decl->hasBody()) {
    return std::nullopt;
  }
  if (!context.should_build_cfg_for(decl->getQualifiedNameAsString())) {
    return std::nullopt;
  }

  if (context.cfg_engine == "custom") {
    custom::CfgBuilder builder(ctx, decl);
    std::unique_ptr<custom::CfgGraph> graph =
        builder.build(parse_custom_coverage_kind(context.cfg_coverage));
    if (!graph) {
      return std::nullopt;
    }
    return custom::cfg_to_json(*graph, ctx, decl, parse_custom_coverage_kind(context.cfg_coverage));
  }

  return build_clang_cfg_json(ctx, decl, registry);
}

bool write_cfg_file(const llvm::json::Value &cfg, const std::string &function_name,
                    const std::string &output_dir) {
  if (output_dir.empty()) {
    return false;
  }

  std::error_code ec;
  std::filesystem::create_directories(output_dir, ec);
  if (ec) {
    return false;
  }

  std::filesystem::path file_path =
      std::filesystem::path(output_dir) / (sanitize_filename(function_name) + ".json");
  std::ofstream out_file(file_path);
  if (!out_file.is_open()) {
    return false;
  }
  out_file << serialize_pretty(cfg) << "\n";
  return true;
}

} // namespace parser