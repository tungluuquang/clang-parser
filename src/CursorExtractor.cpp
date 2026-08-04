#include "CursorExtractor.h"

#include "CFGBuilder.h"
#include "SourceUtils.h"
#include "StmtSerializer.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/RecursiveASTVisitor.h"

#include "llvm/Support/raw_ostream.h"

#include <set>

namespace parser {

class CursorExtractor::ParseVisitor : public clang::RecursiveASTVisitor<ParseVisitor> {
public:
  ParseVisitor(clang::ASTContext *ctx, ParserContext &context, NodeRegistry &registry)
      : ctx_(ctx), context_(context), registry_(registry),
        policy_(clang::PrintingPolicy(ctx->getLangOpts())) {
    policy_.Indentation = 2;
  }

  bool VisitNamespaceDecl(clang::NamespaceDecl *decl) {
    if (!decl->isOriginalNamespace() || !is_user_location(ctx_, decl->getLocation())) {
      return true;
    }
    std::string name = decl->getQualifiedNameAsString();
    if (should_skip_decl(name, context_.include_anonymous)) {
      return true;
    }

    llvm::json::Object obj;
    obj["node_id"] = static_cast<int64_t>(registry_.id_for(decl));
    attach_decl_usr(obj, decl);
    obj["name"] = name;
    obj["kind"] = "namespace";
    obj["location"] = location_to_json(ctx_, decl->getBeginLoc(), decl->getEndLoc());
    namespaces_.push_back(std::move(obj));
    return true;
  }

  bool VisitTypedefNameDecl(clang::TypedefNameDecl *decl) {
    if (!is_user_location(ctx_, decl->getLocation())) {
      return true;
    }
    std::string name = decl->getQualifiedNameAsString();
    if (should_skip_decl(name, context_.include_anonymous)) {
      return true;
    }

    llvm::json::Object obj;
    obj["node_id"] = static_cast<int64_t>(registry_.id_for(decl));
    attach_decl_usr(obj, decl);
    obj["name"] = name;
    obj["kind"] = llvm::isa<clang::TypeAliasDecl>(decl) ? "type_alias" : "typedef";
    clang::QualType underlying = decl->getUnderlyingType();
    if (!underlying.isNull()) {
      obj["underlying_type"] = underlying.getAsString();
      clang::QualType canonical = underlying.getCanonicalType();
      if (!canonical.isNull()) {
        obj["underlying_canonical_type"] = canonical.getAsString();
      }
    }
    obj["location"] = location_to_json(ctx_, decl->getBeginLoc(), decl->getEndLoc());
    typedefs_.push_back(std::move(obj));
    return true;
  }

  bool VisitFunctionTemplateDecl(clang::FunctionTemplateDecl *decl) {
    if (!is_user_location(ctx_, decl->getLocation())) {
      return true;
    }
    llvm::json::Object obj;
    obj["node_id"] = static_cast<int64_t>(registry_.id_for(decl));
    attach_decl_usr(obj, decl);
    obj["name"] = decl->getQualifiedNameAsString();
    obj["kind"] = "function_template";
    obj["location"] = location_to_json(ctx_, decl->getBeginLoc(), decl->getEndLoc());
    if (clang::FunctionDecl *fn = decl->getTemplatedDecl()) {
      obj["has_definition"] = fn->isThisDeclarationADefinition();
    }
    templates_.push_back(std::move(obj));
    return true;
  }

  bool VisitClassTemplateDecl(clang::ClassTemplateDecl *decl) {
    if (!is_user_location(ctx_, decl->getLocation())) {
      return true;
    }
    llvm::json::Object obj;
    obj["node_id"] = static_cast<int64_t>(registry_.id_for(decl));
    attach_decl_usr(obj, decl);
    obj["name"] = decl->getQualifiedNameAsString();
    obj["kind"] = "class_template";
    obj["location"] = location_to_json(ctx_, decl->getBeginLoc(), decl->getEndLoc());
    templates_.push_back(std::move(obj));
    return true;
  }

  bool VisitVarDecl(clang::VarDecl *decl) {
    if ((!decl->isFileVarDecl() && !decl->isStaticDataMember()) ||
        !decl->isThisDeclarationADefinition() ||
        !is_user_location(ctx_, decl->getLocation())) {
      return true;
    }
    std::string name = decl->getQualifiedNameAsString();
    if (should_skip_decl(name, context_.include_anonymous)) {
      return true;
    }

    llvm::json::Object obj;
    obj["node_id"] = static_cast<int64_t>(registry_.id_for(decl));
    attach_decl_usr(obj, decl);
    obj["name"] = name;
    clang::QualType type = decl->getType();
    if (!type.isNull()) {
      obj["type"] = type.getAsString();
      clang::QualType canonical = type.getCanonicalType();
      if (!canonical.isNull()) {
        obj["canonical_type"] = canonical.getAsString();
      }
    }
    obj["storage"] = decl->isStaticLocal() ? "static_local"
                       : decl->isStaticDataMember() ? "static_member"
                                                    : "global";
    obj["location"] = location_to_json(ctx_, decl->getBeginLoc(), decl->getEndLoc());
    variables_.push_back(std::move(obj));
    return true;
  }

  bool VisitFunctionDecl(clang::FunctionDecl *decl) {
    if (!decl->isThisDeclarationADefinition() ||
        !is_user_location(ctx_, decl->getLocation())) {
      return true;
    }
    std::string name = decl->getQualifiedNameAsString();
    if (should_skip_decl(name, context_.include_anonymous)) {
      return true;
    }

    llvm::json::Object func_obj;
    func_obj["node_id"] = static_cast<int64_t>(registry_.id_for(decl));
    attach_decl_usr(func_obj, decl);
    func_obj["name"] = name;
    func_obj["kind"] = get_function_kind(decl);
    clang::QualType ret_type = decl->getReturnType();
    if (!ret_type.isNull()) {
      func_obj["return_type"] = ret_type.getAsString();
      clang::QualType canonical = ret_type.getCanonicalType();
      if (!canonical.isNull()) {
        func_obj["return_canonical_type"] = canonical.getAsString();
      }
    }
    func_obj["location"] = location_to_json(ctx_, decl->getBeginLoc(), decl->getEndLoc());

    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(decl)) {
      llvm::json::Array attrs;
      if (method->isStatic()) attrs.push_back("static");
      if (method->isVirtual()) attrs.push_back("virtual");
      if (method->isPureVirtual()) attrs.push_back("pure");
      if (method->isConst()) attrs.push_back("const");
      if (method->size_overridden_methods() > 0) attrs.push_back("override");
      if (method->getExceptionSpecType() == clang::EST_BasicNoexcept ||
          method->getExceptionSpecType() == clang::EST_NoexceptTrue) {
        attrs.push_back("noexcept");
      }
      if (method->getAccess() == clang::AS_public) attrs.push_back("public");
      else if (method->getAccess() == clang::AS_protected) attrs.push_back("protected");
      else if (method->getAccess() == clang::AS_private) attrs.push_back("private");
      if (!attrs.empty()) {
        func_obj["attributes"] = std::move(attrs);
      }
    }

    if (decl->getTemplatedKind() != clang::FunctionDecl::TK_NonTemplate) {
      func_obj["is_template"] = true;
    }

    llvm::json::Array params_arr;
    for (unsigned i = 0; i < decl->getNumParams(); ++i) {
      clang::ParmVarDecl *param = decl->getParamDecl(i);
      if (!param) {
        continue;
      }
      llvm::json::Object param_obj;
      param_obj["node_id"] = static_cast<int64_t>(registry_.id_for(param));
      attach_decl_usr(param_obj, param);
      param_obj["name"] = param->getNameAsString();
      clang::QualType type = param->getType();
      if (!type.isNull()) {
        param_obj["type"] = type.getAsString();
        clang::QualType canonical = type.getCanonicalType();
        if (!canonical.isNull()) {
          param_obj["canonical_type"] = canonical.getAsString();
        }
      }
      param_obj["location"] = location_to_json(ctx_, param->getBeginLoc(), param->getEndLoc());
      if (param->hasDefaultArg()) {
        std::string default_text;
        llvm::raw_string_ostream os(default_text);
        param->getDefaultArg()->printPretty(os, nullptr, policy_);
        os.flush();
        param_obj["default_value"] = default_text;
      }
      params_arr.push_back(std::move(param_obj));
    }
    func_obj["parameters"] = std::move(params_arr);

    if (decl->hasBody()) {
      func_obj["calls"] = collect_calls(decl->getBody());
    }

    if (auto cfg = build_cfg_json(ctx_, decl, context_, registry_)) {
      if (!context_.cfg_output_dir.empty()) {
        write_cfg_file(*cfg, decl->getQualifiedNameAsString(), context_.cfg_output_dir);
      }
      func_obj["cfg"] = std::move(*cfg);
    }

    if (context_.full_ast && decl->hasBody() &&
        context_.should_build_cfg_for(name)) {
      // Full-AST mode: serialize the complete body subtree (unbounded depth).
      constexpr int kFullAstDepth = 512;
      func_obj["body"] =
          serialize_stmt(ctx_, decl->getBody(), registry_, policy_, 0, kFullAstDepth);
    }

    functions_.push_back(std::move(func_obj));
    return true;
  }

  bool VisitCXXRecordDecl(clang::CXXRecordDecl *decl) {
    if (!decl->isThisDeclarationADefinition() ||
        !is_user_location(ctx_, decl->getLocation())) {
      return true;
    }
    std::string name = decl->getQualifiedNameAsString();
    if (should_skip_decl(name, context_.include_anonymous)) {
      return true;
    }

    llvm::json::Object record_obj;
    record_obj["node_id"] = static_cast<int64_t>(registry_.id_for(decl));
    attach_decl_usr(record_obj, decl);
    record_obj["name"] = name;
    record_obj["kind"] = decl->isStruct()   ? "STRUCT"
                         : decl->isUnion() ? "UNION"
                                           : "CLASS";
    record_obj["location"] = location_to_json(ctx_, decl->getBeginLoc(), decl->getEndLoc());
    if (decl->isLambda()) {
      record_obj["is_lambda"] = true;
    }
    if (decl->getDescribedClassTemplate()) {
      record_obj["is_template"] = true;
    }

    llvm::json::Array fields_arr;
    for (clang::FieldDecl *field : decl->fields()) {
      if (!field) {
        continue;
      }
      llvm::json::Object field_obj;
      field_obj["node_id"] = static_cast<int64_t>(registry_.id_for(field));
      attach_decl_usr(field_obj, field);
      field_obj["name"] = field->getNameAsString();
      clang::QualType type = field->getType();
      if (!type.isNull()) {
        field_obj["type"] = type.getAsString();
        clang::QualType canonical = type.getCanonicalType();
        if (!canonical.isNull()) {
          field_obj["canonical_type"] = canonical.getAsString();
        }
      }
      field_obj["location"] = location_to_json(ctx_, field->getBeginLoc(), field->getEndLoc());
      fields_arr.push_back(std::move(field_obj));
    }
    record_obj["fields"] = std::move(fields_arr);
    records_.push_back(std::move(record_obj));
    return true;
  }

  bool VisitEnumDecl(clang::EnumDecl *decl) {
    if (!decl->isThisDeclarationADefinition() ||
        !is_user_location(ctx_, decl->getLocation())) {
      return true;
    }
    std::string name = decl->getQualifiedNameAsString();
    if (should_skip_decl(name, context_.include_anonymous)) {
      return true;
    }

    llvm::json::Object enum_obj;
    enum_obj["node_id"] = static_cast<int64_t>(registry_.id_for(decl));
    attach_decl_usr(enum_obj, decl);
    enum_obj["name"] = name;
    enum_obj["location"] = location_to_json(ctx_, decl->getBeginLoc(), decl->getEndLoc());

    llvm::json::Array values_arr;
    for (clang::EnumConstantDecl *ec : decl->enumerators()) {
      if (!ec) {
        continue;
      }
      llvm::json::Object ec_obj;
      ec_obj["node_id"] = static_cast<int64_t>(registry_.id_for(ec));
      attach_decl_usr(ec_obj, ec);
      ec_obj["name"] = ec->getNameAsString();
      ec_obj["value"] = static_cast<int64_t>(ec->getInitVal().getExtValue());
      ec_obj["location"] = location_to_json(ctx_, ec->getBeginLoc(), ec->getEndLoc());
      values_arr.push_back(std::move(ec_obj));
    }
    enum_obj["values"] = std::move(values_arr);
    enums_.push_back(std::move(enum_obj));
    return true;
  }

  llvm::json::Array take_functions() { return std::move(functions_); }
  llvm::json::Array take_records() { return std::move(records_); }
  llvm::json::Array take_enums() { return std::move(enums_); }
  llvm::json::Array take_namespaces() { return std::move(namespaces_); }
  llvm::json::Array take_typedefs() { return std::move(typedefs_); }
  llvm::json::Array take_templates() { return std::move(templates_); }
  llvm::json::Array take_variables() { return std::move(variables_); }

private:
  llvm::json::Array collect_calls(const clang::Stmt *body) {
    llvm::json::Array calls;
    if (!body) {
      return calls;
    }

    std::set<std::string> seen;

    class CallCollector : public clang::RecursiveASTVisitor<CallCollector> {
    public:
      CallCollector(clang::ASTContext *ctx, NodeRegistry &registry, llvm::json::Array &out,
                    std::set<std::string> &seen)
          : ctx_(ctx), registry_(registry), out_(out), seen_(seen),
            policy_(ctx->getLangOpts()) {}

      bool VisitCallExpr(clang::CallExpr *call) {
        llvm::json::Object call_obj;
        call_obj["node_id"] = static_cast<int64_t>(registry_.id_for(call));
        call_obj["location"] = location_to_json(ctx_, call->getBeginLoc(), call->getEndLoc());
        if (std::string stable_id = stable_id_for_stmt(ctx_, call); !stable_id.empty()) {
          call_obj["stable_id"] = std::move(stable_id);
        }

        std::string callee_name;
        if (const clang::Decl *callee_decl = call->getCalleeDecl()) {
          if (const auto *named = llvm::dyn_cast<clang::NamedDecl>(callee_decl)) {
            callee_name = named->getQualifiedNameAsString();
            call_obj["callee"] = callee_name;
          }
          call_obj["callee_node_id"] = static_cast<int64_t>(registry_.id_for(callee_decl));
          if (std::string callee_usr = usr_for_decl(callee_decl); !callee_usr.empty()) {
            call_obj["callee_usr"] = std::move(callee_usr);
          }
        } else if (const clang::Expr *callee = call->getCallee()) {
          std::string text;
          llvm::raw_string_ostream os(text);
          callee->printPretty(os, nullptr, policy_);
          os.flush();
          call_obj["callee_expr"] = text;
        }

        if (!callee_name.empty() && !seen_.insert(callee_name).second) {
          return true;
        }
        out_.push_back(std::move(call_obj));
        return true;
      }

    private:
      clang::ASTContext *ctx_;
      NodeRegistry &registry_;
      llvm::json::Array &out_;
      std::set<std::string> &seen_;
      clang::PrintingPolicy policy_;
    };

    CallCollector collector(ctx_, registry_, calls, seen);
    collector.TraverseStmt(const_cast<clang::Stmt *>(body));
    return calls;
  }

  clang::ASTContext *ctx_;
  ParserContext &context_;
  NodeRegistry &registry_;
  clang::PrintingPolicy policy_;
  llvm::json::Array functions_;
  llvm::json::Array records_;
  llvm::json::Array enums_;
  llvm::json::Array namespaces_;
  llvm::json::Array typedefs_;
  llvm::json::Array templates_;
  llvm::json::Array variables_;
};

CursorExtractor::CursorExtractor(ParserContext &context, std::string filepath)
    : context_(context), filepath_(std::move(filepath)) {}

CursorExtractor::~CursorExtractor() = default;

void CursorExtractor::on_translation_unit(clang::ASTContext &ctx) {
  visitor_ = std::make_unique<ParseVisitor>(&ctx, context_, registry_);
  visitor_->TraverseDecl(ctx.getTranslationUnitDecl());
}

void CursorExtractor::merge_into(llvm::json::Object &file_result) {
  if (!visitor_) {
    return;
  }
  file_result["functions"] = visitor_->take_functions();
  file_result["classes"] = visitor_->take_records();
  file_result["enums"] = visitor_->take_enums();
  file_result["namespaces"] = visitor_->take_namespaces();
  file_result["typedefs"] = visitor_->take_typedefs();
  file_result["templates"] = visitor_->take_templates();
  file_result["variables"] = visitor_->take_variables();
}

} // namespace parser