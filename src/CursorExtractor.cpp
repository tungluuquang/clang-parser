#include "CursorExtractor.h"

#include "CFGBuilder.h"
#include "SourceUtils.h"
#include "StmtSerializer.h"
#include "TypeAutogen.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/RecordLayout.h"
#include "clang/AST/RecursiveASTVisitor.h"

#include "llvm/Support/raw_ostream.h"

#include <optional>
#include <set>

namespace parser {

class CursorExtractor::ParseVisitor : public clang::RecursiveASTVisitor<ParseVisitor> {
public:
  ParseVisitor(clang::ASTContext *ctx, ParserContext &context, NodeRegistry &registry)
      : ctx_(ctx), context_(context), registry_(registry),
        policy_(clang::PrintingPolicy(ctx->getLangOpts())) {
    policy_.Indentation = 2;
  }

  // Attach `effective_type` (tier 2 — placeholder-resolved, readable form of
  // the declared type) khi nó KHÁC với as-written `type`. Toàn bộ logic
  // resolve nằm ở TypeAutogen.cpp; hàm này chỉ là điểm gắn vào JSON.
  // key = "effective_type" (param/field/var) hoặc "return_effective_type".
  void attach_effective_type(llvm::json::Object &obj, const char *key,
                             clang::QualType type) {
    if (std::string eff = effective_type_str(type, *ctx_, policy_);
        !eff.empty()) {
      obj[key] = std::move(eff);
    }
  }

  // Tier 3: canonical sạch (không prefix `class`/`struct`) cho mọi field
  // *_canonical_type — delegate sang TypeAutogen::canonical_type_str.
  std::string canonical_str(clang::QualType qt) const {
    return canonical_type_str(qt, policy_);
  }

  // `param_role` — phân loại vai trò parameter cho test-data generator, suy ra
  // hoàn toàn từ reference-ness/qualifier mà Clang đã resolve (không cần CFG):
  //   `const T&`  -> input   (callee chỉ đọc)
  //   `T&`        -> in_out  (callee có thể ghi)
  //   `T&&`       -> input   (callee nuốt/move giá trị)
  //   `const T*`  -> input
  //   `T*`        -> out     (out-capable: callee có thể ghi qua con trỏ)
  //   `T` by-value-> input
  void attach_param_role(llvm::json::Object &obj, clang::QualType type) {
    const char *role = "input";
    if (type->isReferenceType()) {
      if (llvm::isa<clang::RValueReferenceType>(type.getTypePtr())) {
        role = "input";
      } else {
        role = type->getPointeeType().isConstQualified() ? "input" : "in_out";
      }
    } else if (type->isPointerType()) {
      role = type->getPointeeType().isConstQualified() ? "input" : "out";
    }
    obj["param_role"] = role;
  }

  // `has_default` + `default_value` cho parameter (ParmVarDecl::getInit() với
  // param chính là biểu thức default arg). Ưu tiên FOLD hằng số qua Clang
  // (Expr::getIntegerConstantExpr — const-eval thuần AST, không cần CFG);
  // fold thất bại (float, string literal, dependent...) thì fallback về text
  // in từ AST bằng printPretty.
  void attach_param_default(llvm::json::Object &obj,
                            const clang::ParmVarDecl *param) {
    if (!param->hasDefaultArg()) {
      return;
    }
    obj["has_default"] = true;
    const clang::Expr *init = param->getInit();
    if (!init) {
      return; // hasDefaultArg nhưng chưa có biểu thức (trường hợp hiếm)
    }
    if (!init->isValueDependent() && !init->isInstantiationDependent()) {
      if (std::optional<llvm::APSInt> val = init->getIntegerConstantExpr(*ctx_)) {
        llvm::SmallString<24> buf;
        val->toString(buf, 10);
        obj["default_value"] = std::string(buf.begin(), buf.end());
        return;
      }
    }
    std::string text;
    llvm::raw_string_ostream os(text);
    init->printPretty(os, nullptr, policy_);
    os.flush();
    while (!text.empty() && (text.back() == '\n' || text.back() == ' ')) {
      text.pop_back();
    }
    obj["default_value"] = std::move(text);
  }

  // `type_constraint` — tên concept của `C auto` (C++20). Đọc từ kiểu
  // as-written vì constraint MẤT khi resolve; đây là gợi ý ràng buộc duy nhất
  // cho generator ở các placeholder chưa deduce.
  void attach_type_constraint(llvm::json::Object &obj, clang::QualType type) {
    if (std::string tc = type_constraint_for(type); !tc.empty()) {
      obj["type_constraint"] = std::move(tc);
    }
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
    emit_instantiated_members(decl);
    emit_instantiated_records(decl);
    return true;
  }

  // Mức 2: for a user class template, emit the members of its (implicitly)
  // instantiated specializations so a fully-substituted method such as
  // `demo::Stack<double>::push(const double&)` is surfaced (instead of only the
  // primary template's `push(const T&)`). Types are read from the specialization
  // so template params are replaced by the concrete args.
  void emit_instantiated_members(clang::ClassTemplateDecl *decl) {
    for (clang::ClassTemplateSpecializationDecl *spec : decl->specializations()) {
      if (!is_user_location(ctx_, spec->getPointOfInstantiation()) &&
          !is_user_location(ctx_, spec->getLocation())) {
        continue;
      }
      const clang::CXXRecordDecl *def = spec->getDefinition();
      if (!def) {
        continue;
      }
      std::string owner = spec->getQualifiedNameAsString();
      llvm::json::Array raw_cls_args =
          template_args_from_array(spec->getTemplateArgs().asArray(), policy_, *ctx_);
      const bool have_cls_args = !raw_cls_args.empty();
      if (have_cls_args) {
        // Append the concrete args so the owner reads `demo::Stack<double>`.
        std::string args_str;
        for (const llvm::json::Value &v : raw_cls_args) {
          if (!args_str.empty()) {
            args_str += ",";
          }
          if (auto s = v.getAsString()) {
            args_str += s->str();
          }
        }
        owner += "<" + args_str + ">";
      }
      llvm::json::Value cls_args_value = llvm::json::Value(std::move(raw_cls_args));
      for (const clang::Decl *member : def->decls()) {
        const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(member);
        if (!method || !method->isThisDeclarationADefinition()) {
          continue;
        }
        llvm::json::Object fo;
        fo["node_id"] = static_cast<int64_t>(registry_.id_for(method));
        attach_decl_usr(fo, method);
        std::string name = owner + "::" + method->getNameAsString();
        fo["name"] = name;
        fo["kind"] = get_function_kind(method);
        fo["instantiated_member"] = true;

        clang::QualType ret = method->getReturnType();
        if (!ret.isNull()) {
          fo["return_type"] = ret.getAsString();
          clang::QualType rcan = ret.getCanonicalType();
          if (!rcan.isNull()) {
            fo["return_canonical_type"] = canonical_str(rcan);
          }
          fo["return_type_kind"] = type_kind_for(ret);
          attach_effective_type(fo, "return_effective_type", ret);
          llvm::json::Array rt = template_args_for(ret, policy_, *ctx_);
          if (!rt.empty()) {
            fo["return_template_args"] = std::move(rt);
          }
        }
        llvm::json::Array params;
        for (unsigned i = 0; i < method->getNumParams(); ++i) {
          const clang::ParmVarDecl *param = method->getParamDecl(i);
          if (!param) {
            continue;
          }
          llvm::json::Object po;
          po["name"] = param->getNameAsString();
          clang::QualType pt = param->getType();
          if (!pt.isNull()) {
            po["type"] = pt.getAsString();
            clang::QualType pcan = pt.getCanonicalType();
            if (!pcan.isNull()) {
              po["canonical_type"] = canonical_str(pcan);
            }
            po["type_kind"] = type_kind_for(pt);
            attach_param_role(po, pt);
            attach_type_constraint(po, pt);
            attach_effective_type(po, "effective_type", pt);
            llvm::json::Array pa = template_args_for(pt, policy_, *ctx_);
            if (!pa.empty()) {
              po["template_args"] = std::move(pa);
            }
          }
          attach_param_default(po, param);
          params.push_back(std::move(po));
        }
        fo["parameters"] = std::move(params);
        if (have_cls_args) {
          fo["class_template_args"] = cls_args_value;
        }
        llvm::json::Array attrs;
        if (method->isStatic()) attrs.push_back("static");
        if (method->isVirtual()) attrs.push_back("virtual");
        if (method->isPureVirtual()) attrs.push_back("pure");
        if (method->isConst()) attrs.push_back("const");
        if (method->getAccess() == clang::AS_public) attrs.push_back("public");
        else if (method->getAccess() == clang::AS_protected) attrs.push_back("protected");
        else if (method->getAccess() == clang::AS_private) attrs.push_back("private");
        if (!attrs.empty()) {
          fo["attributes"] = std::move(attrs);
        }
        fo["location"] = location_to_json(ctx_, method->getBeginLoc(), method->getEndLoc());
        functions_.push_back(std::move(fo));
      }
    }
  }

  void emit_instantiated_records(clang::ClassTemplateDecl *decl) {
    for (clang::ClassTemplateSpecializationDecl *spec : decl->specializations()) {
      const clang::CXXRecordDecl *def = spec->getDefinition();
      if (!def) continue;
      if (!is_user_location(ctx_, spec->getPointOfInstantiation()) &&
          !is_user_location(ctx_, spec->getLocation())) continue;
      emit_spec_fields(spec, def);
      // Nested class definitions inside a completed specialization (e.g.
      // Stack<int>::Node<int>) expose SUBSTITUTED field types. They surface as
      // plain CXXRecordDecl members of the outer spec definition.
      std::string outer = spec->getQualifiedNameAsString();
      llvm::json::Array oargs =
          template_args_from_array(spec->getTemplateArgs().asArray(), policy_, *ctx_);
      if (!oargs.empty()) {
        std::string as;
        for (const llvm::json::Value &v : oargs) {
          if (!as.empty()) as += ",";
          if (auto sv = v.getAsString()) as += sv->str();
        }
        outer += "<" + as + ">";
      }
      for (const clang::Decl *member : def->decls()) {
        const auto *nested = llvm::dyn_cast_or_null<clang::CXXRecordDecl>(member);
        if (!nested || !nested->isThisDeclarationADefinition()) continue;
        if (nested == spec) continue;
        emit_nested_record(outer, nested);
      }
    }
  }

  void emit_nested_record(const std::string &owner,
                          const clang::CXXRecordDecl *nested) {
    std::string nown = nested->getQualifiedNameAsString();
    if (nown.empty() || nown == owner) return;
    llvm::json::Object rec;
    rec["node_id"] = static_cast<int64_t>(registry_.id_for(nested));
    attach_decl_usr(rec, nested);
    rec["name"] = nown;
    rec["kind"] = nested->isStruct() ? "STRUCT" : nested->isUnion() ? "UNION" : "CLASS";
    rec["is_template"] = true;
    rec["instantiated_record"] = true;
    rec["location"] = location_to_json(ctx_, nested->getBeginLoc(), nested->getEndLoc());
    llvm::json::Array fields;
    for (const clang::FieldDecl *f : nested->fields()) {
      if (!f) continue;
      llvm::json::Object fo;
      fo["node_id"] = static_cast<int64_t>(registry_.id_for(f));
      attach_decl_usr(fo, f);
      fo["name"] = f->getNameAsString();
      clang::QualType ft = f->getType();
      if (!ft.isNull()) {
        fo["type"] = ft.getAsString();
        clang::QualType fcan = ft.getCanonicalType();
        if (!fcan.isNull()) fo["canonical_type"] = canonical_str(fcan);
        attach_effective_type(fo, "effective_type", ft);
        llvm::json::Array fta = template_args_for(ft, policy_, *ctx_);
        if (!fta.empty()) fo["template_args"] = std::move(fta);
      }
      if (nested->isCompleteDefinition() && !nested->isDependentType()) {
        fo["offset_bits"] = static_cast<int64_t>(
            ctx_->getASTRecordLayout(nested).getFieldOffset(f->getFieldIndex()));
      }
      if (f->getAccess() == clang::AS_public) fo["access"] = "public";
      else if (f->getAccess() == clang::AS_protected) fo["access"] = "protected";
      else if (f->getAccess() == clang::AS_private) fo["access"] = "private";
      fields.push_back(std::move(fo));
    }
    rec["fields"] = std::move(fields);
    records_.push_back(std::move(rec));
  }

  void emit_spec_fields(const clang::ClassTemplateSpecializationDecl *spec,
                        const clang::CXXRecordDecl *def) {
    std::string owner = spec->getQualifiedNameAsString();
    llvm::json::Array raw_args =
        template_args_from_array(spec->getTemplateArgs().asArray(), policy_, *ctx_);
    if (!raw_args.empty()) {
      std::string args_str;
      for (const llvm::json::Value &v : raw_args) {
        if (!args_str.empty()) args_str += ",";
        if (auto sv = v.getAsString()) args_str += sv->str();
      }
      owner += "<" + args_str + ">";
    }
    llvm::json::Object rec;
    rec["node_id"] = static_cast<int64_t>(registry_.id_for(spec));
    attach_decl_usr(rec, spec);
    rec["name"] = owner;
    rec["kind"] = spec->isStruct() ? "STRUCT" : spec->isUnion() ? "UNION" : "CLASS";
    rec["is_template"] = true;
    rec["instantiated_record"] = true;
    rec["location"] = location_to_json(ctx_, spec->getBeginLoc(), spec->getEndLoc());
    llvm::json::Array fields;
    for (const clang::FieldDecl *f : def->fields()) {
      if (!f) continue;
      llvm::json::Object fo;
      fo["node_id"] = static_cast<int64_t>(registry_.id_for(f));
      attach_decl_usr(fo, f);
      fo["name"] = f->getNameAsString();
      clang::QualType ft = f->getType();
      if (!ft.isNull()) {
        fo["type"] = ft.getAsString();
        clang::QualType fcan = ft.getCanonicalType();
        if (!fcan.isNull()) fo["canonical_type"] = canonical_str(fcan);
        attach_effective_type(fo, "effective_type", ft);
        llvm::json::Array fta = template_args_for(ft, policy_, *ctx_);
        if (!fta.empty()) fo["template_args"] = std::move(fta);
      }
      if (def->isCompleteDefinition() && !def->isDependentType()) {
        fo["offset_bits"] = static_cast<int64_t>(
            ctx_->getASTRecordLayout(def).getFieldOffset(f->getFieldIndex()));
      }
      if (f->getAccess() == clang::AS_public) fo["access"] = "public";
      else if (f->getAccess() == clang::AS_protected) fo["access"] = "protected";
      else if (f->getAccess() == clang::AS_private) fo["access"] = "private";
      fields.push_back(std::move(fo));
    }
    rec["fields"] = std::move(fields);
    records_.push_back(std::move(rec));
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
        obj["canonical_type"] = canonical_str(canonical);
      }
      attach_effective_type(obj, "effective_type", type);
      attach_type_constraint(obj, type);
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
        func_obj["return_canonical_type"] = canonical_str(canonical);
      }
      func_obj["return_type_kind"] = type_kind_for(ret_type);
      attach_effective_type(func_obj, "return_effective_type", ret_type);
      attach_type_constraint(func_obj, ret_type);
      llvm::json::Array rtargs = template_args_for(ret_type, policy_, *ctx_);
      if (!rtargs.empty()) {
        func_obj["return_template_args"] = std::move(rtargs);
      }
      llvm::json::Object return_autogen = autogen_for_type(ret_type, *ctx_);
      if (!return_autogen.empty()) {
        func_obj["return_autogen"] = std::move(return_autogen);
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
          param_obj["canonical_type"] = canonical_str(canonical);
        }
        param_obj["type_kind"] = type_kind_for(type);
        attach_param_role(param_obj, type);
        attach_type_constraint(param_obj, type);
        attach_effective_type(param_obj, "effective_type", type);
        llvm::json::Array param_targs = template_args_for(type, policy_, *ctx_);
        if (!param_targs.empty()) {
          param_obj["template_args"] = std::move(param_targs);
        }
        llvm::json::Object param_autogen = autogen_for_type(type, *ctx_);
        if (!param_autogen.empty()) {
          param_obj["autogen"] = std::move(param_autogen);
        }
      }
      param_obj["location"] = location_to_json(ctx_, param->getBeginLoc(), param->getEndLoc());
      attach_param_default(param_obj, param);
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
    // Layout ABI tổng thể (ASTRecordLayout — thuần AST, không cần CFG): kích
    // thước/alignment bằng byte, phục vụ sinh struct stub/fuzz.
    // GUARD: record dependent (template chưa instantiate) KHÔNG có layout —
    // gọi getASTRecordLayout lên nó là crash. Chỉ tính layout cho record cụ thể.
    if (decl->isCompleteDefinition() && !decl->isDependentType()) {
      const clang::ASTRecordLayout &layout = ctx_->getASTRecordLayout(decl);
      record_obj["size_bytes"] = static_cast<int64_t>(layout.getSize().getQuantity());
      record_obj["align_bytes"] = static_cast<int64_t>(layout.getAlignment().getQuantity());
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
          field_obj["canonical_type"] = canonical_str(canonical);
        }
        attach_effective_type(field_obj, "effective_type", type);
        llvm::json::Array field_targs = template_args_for(type, policy_, *ctx_);
        if (!field_targs.empty()) {
          field_obj["template_args"] = std::move(field_targs);
        }
      }
      if (field->getAccess() == clang::AS_public) {
        field_obj["access"] = "public";
      } else if (field->getAccess() == clang::AS_protected) {
        field_obj["access"] = "protected";
      } else if (field->getAccess() == clang::AS_private) {
        field_obj["access"] = "private";
      }
      // Offset bit-exact của field trong record (đơn vị BIT theo API Clang).
      // Bỏ qua record dependent (template) — không có layout.
      if (!decl->isDependentType()) {
        field_obj["offset_bits"] = static_cast<int64_t>(
            ctx_->getASTRecordLayout(decl).getFieldOffset(field->getFieldIndex()));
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