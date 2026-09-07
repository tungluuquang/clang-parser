#include "TypeAutogen.h"

#include "clang/AST/Decl.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/TemplateBase.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/Support/raw_ostream.h"

#include <climits>
#include <cstdint>
#include <string>

namespace parser {

static const clang::Type *unqual(const clang::QualType &qt) {
  return qt.getTypePtrOrNull();
}

// ---------------------------------------------------------------------------
// Placeholder (`auto` / `decltype(expr)` / deduced template specialization)
// resolution. The `type`/`return_type` JSON fields deliberately keep the
// as-written spelling; these helpers produce the readable *resolved* form.
// ---------------------------------------------------------------------------

bool contains_placeholder_type(clang::QualType qt) {
  if (qt.isNull()) {
    return false;
  }
  const clang::Type *t = qt.getTypePtr();
  if (!t) {
    return false;
  }
  if (llvm::isa<clang::DecltypeType>(t)) {
    return true;
  }
  if (const auto *dt = llvm::dyn_cast<clang::DeducedType>(t)) {
    // Only a *deduced* placeholder can be resolved away; an undeduced one
    // (e.g. a generic-lambda `auto` parameter) has no concrete type yet.
    return !dt->getDeducedType().isNull();
  }
  if (const auto *ptr = llvm::dyn_cast<clang::PointerType>(t)) {
    return contains_placeholder_type(ptr->getPointeeType());
  }
  if (const auto *ref = llvm::dyn_cast<clang::ReferenceType>(t)) {
    return contains_placeholder_type(ref->getPointeeType());
  }
  if (const auto *paren = llvm::dyn_cast<clang::ParenType>(t)) {
    return contains_placeholder_type(paren->getInnerType());
  }
  if (const auto *elab = llvm::dyn_cast<clang::ElaboratedType>(t)) {
    return contains_placeholder_type(elab->getNamedType());
  }
  if (const auto *arr = llvm::dyn_cast<clang::ArrayType>(t)) {
    return contains_placeholder_type(arr->getElementType());
  }
  if (const auto *tst = llvm::dyn_cast<clang::TemplateSpecializationType>(t)) {
    for (const clang::TemplateArgument &arg : tst->template_arguments()) {
      if (arg.getKind() == clang::TemplateArgument::Type &&
          contains_placeholder_type(arg.getAsType())) {
        return true;
      }
    }
    return false;
  }
  return false;
}

// Structural rewrite: placeholder nodes are replaced by their resolved type,
// every other sugar node keeps its exact identity unless one of its components
// changed. This is intentionally NOT getCanonicalType(): unrelated typedefs
// (e.g. `typedef int MyInt;` inside a decltype) survive, while `decltype(0)*`
// → `int*`, `std::vector<decltype(0)>` → `std::vector<int>`.
static clang::QualType resolve_impl(clang::QualType qt, clang::ASTContext &ctx) {
  if (qt.isNull()) {
    return qt;
  }
  const clang::Type *t = qt.getTypePtr();
  if (!t) {
    return qt;
  }
  // Qualifiers (const/volatile/...) live on the node itself, not on the Type
  // pointer, so any rebuild drops them unless we re-apply them to the result.
  clang::Qualifiers quals = qt.getQualifiers();
  auto requal = [&](clang::QualType base) -> clang::QualType {
    return quals.empty() ? base : ctx.getQualifiedType(base, quals);
  };

  // DecltypeType → resolved underlying type. (getUnderlyingExpr() returns the
  // *expression* written inside decltype(...); the resolved type is only
  // reachable via getUnderlyingType()/desugar().)
  if (const auto *dt = llvm::dyn_cast<clang::DecltypeType>(t)) {
    clang::QualType underlying = dt->getUnderlyingType();
    if (underlying.isNull()) {
      return qt;
    }
    return requal(resolve_impl(underlying, ctx));
  }
  // AutoType / DeducedTemplateSpecializationType → deduced type. AutoType and
  // DecltypeType do NOT share a common getter (DecltypeType does not subclass
  // DeducedType), so the two are dispatched separately.
  if (const auto *dt = llvm::dyn_cast<clang::DeducedType>(t)) {
    clang::QualType deduced = dt->getDeducedType();
    if (deduced.isNull()) {
      return qt; // undeduced → leave as-is
    }
    return requal(resolve_impl(deduced, ctx));
  }

  if (const auto *ptr = llvm::dyn_cast<clang::PointerType>(t)) {
    clang::QualType inner = ptr->getPointeeType();
    clang::QualType r = resolve_impl(inner, ctx);
    return r == inner ? qt : requal(ctx.getPointerType(r));
  }
  if (const auto *ref = llvm::dyn_cast<clang::ReferenceType>(t)) {
    clang::QualType inner = ref->getPointeeType();
    clang::QualType r = resolve_impl(inner, ctx);
    if (r == inner) {
      return qt;
    }
    if (llvm::isa<clang::LValueReferenceType>(ref)) {
      // Preserve the `&` vs `&&` spelling.
      return requal(ctx.getLValueReferenceType(r, ref->isSpelledAsLValue()));
    }
    return requal(ctx.getRValueReferenceType(r));
  }
  if (const auto *paren = llvm::dyn_cast<clang::ParenType>(t)) {
    clang::QualType inner = paren->getInnerType();
    clang::QualType r = resolve_impl(inner, ctx);
    return r == inner ? qt : requal(ctx.getParenType(r));
  }
  if (const auto *elab = llvm::dyn_cast<clang::ElaboratedType>(t)) {
    clang::QualType named = elab->getNamedType();
    clang::QualType r = resolve_impl(named, ctx);
    if (r == named) {
      return qt;
    }
    return requal(ctx.getElaboratedType(elab->getKeyword(), elab->getQualifier(), r));
  }
  if (const auto *cat = llvm::dyn_cast<clang::ConstantArrayType>(t)) {
    clang::QualType elt = cat->getElementType();
    clang::QualType r = resolve_impl(elt, ctx);
    if (r == elt) {
      return qt;
    }
    return requal(ctx.getConstantArrayType(r, cat->getSize(), cat->getSizeExpr(),
                                    cat->getSizeModifier(),
                                    cat->getIndexTypeCVRQualifiers()));
  }
  if (const auto *iat = llvm::dyn_cast<clang::IncompleteArrayType>(t)) {
    clang::QualType elt = iat->getElementType();
    clang::QualType r = resolve_impl(elt, ctx);
    if (r == elt) {
      return qt;
    }
    return requal(ctx.getIncompleteArrayType(r, iat->getSizeModifier(),
                                      iat->getIndexTypeCVRQualifiers()));
  }
  if (const auto *dat = llvm::dyn_cast<clang::DependentSizedArrayType>(t)) {
    clang::QualType elt = dat->getElementType();
    clang::QualType r = resolve_impl(elt, ctx);
    if (r == elt) {
      return qt;
    }
    return requal(ctx.getDependentSizedArrayType(r, dat->getSizeExpr(),
                                          dat->getSizeModifier(),
                                          dat->getIndexTypeCVRQualifiers(),
                                          dat->getBracketsRange()));
  }
  if (const auto *vat = llvm::dyn_cast<clang::VariableArrayType>(t)) {
    clang::QualType elt = vat->getElementType();
    clang::QualType r = resolve_impl(elt, ctx);
    if (r == elt) {
      return qt;
    }
    return requal(ctx.getVariableArrayType(r, vat->getSizeExpr(), vat->getSizeModifier(),
                                    vat->getIndexTypeCVRQualifiers(),
                                    vat->getBracketsRange()));
  }
  if (const auto *tst = llvm::dyn_cast<clang::TemplateSpecializationType>(t)) {
    llvm::SmallVector<clang::TemplateArgument, 4> new_args;
    bool changed = false;
    for (const clang::TemplateArgument &arg : tst->template_arguments()) {
      if (arg.getKind() == clang::TemplateArgument::Type) {
        clang::QualType at = arg.getAsType();
        clang::QualType r = resolve_impl(at, ctx);
        new_args.push_back(clang::TemplateArgument(r));
        if (!r.isNull() && r != at) {
          changed = true;
        }
      } else {
        new_args.push_back(arg);
      }
    }
    if (!changed) {
      return qt;
    }
    return requal(ctx.getTemplateSpecializationType(tst->getTemplateName(),
                                             llvm::ArrayRef(new_args)));
  }
  return qt;
}

clang::QualType resolve_placeholders(clang::QualType qt, clang::ASTContext &ctx) {
  return resolve_impl(qt, ctx);
}

std::string effective_type_str(clang::QualType qt, clang::ASTContext &ctx,
                               const clang::PrintingPolicy &policy) {
  if (qt.isNull() || !contains_placeholder_type(qt)) {
    return "";
  }
  std::string original = qt.getAsString(policy);
  std::string resolved = resolve_placeholders(qt, ctx).getAsString(policy);
  if (resolved == original) {
    return "";
  }
  return resolved;
}

std::string type_kind_for(clang::QualType qt) {
  if (qt.isNull()) {
    return "unknown";
  }
  // Treat a reference by its value type.
  if (qt->isReferenceType()) {
    return type_kind_for(qt->getPointeeType());
  }
  // Resolve top-level placeholder sugar before classifying.
  if (const auto *dt = llvm::dyn_cast<clang::DecltypeType>(qt.getTypePtr())) {
    clang::QualType underlying = dt->getUnderlyingType();
    return underlying.isNull() ? "unknown" : type_kind_for(underlying);
  }
  if (const auto *dt = llvm::dyn_cast<clang::DeducedType>(qt.getTypePtr())) {
    clang::QualType deduced = dt->getDeducedType();
    // Undeduced (generic-lambda `auto`) has no concrete kind yet.
    return deduced.isNull() ? "other" : type_kind_for(deduced);
  }
  const clang::Type *t = unqual(qt);
  if (!t) {
    return "unknown";
  }
  if (t->isVoidType()) {
    return "void";
  }
  if (t->isBooleanType()) {
    return "bool";
  }
  if (t->isEnumeralType()) {
    return "enum";
  }
  if (t->isIntegerType()) {
    return "integer";
  }
  if (t->isFloatingType()) {
    return "float";
  }
  if (t->isPointerType()) {
    return "pointer";
  }
  if (t->isArrayType()) {
    return "array";
  }
  if (t->isFunctionType()) {
    return "function";
  }
  if (llvm::isa<clang::TemplateSpecializationType>(t)) {
    return "template";
  }
  if (llvm::isa<clang::TemplateTypeParmType>(t)) {
    return "template_param";
  }
  if (t->isRecordType()) {
    return "record";
  }
  return "other";
}

llvm::json::Object autogen_for_type(clang::QualType qt, clang::ASTContext &ctx) {
  // Classify over the resolved form so `decltype(0)` / `auto` behave like
  // their concrete types.
  qt = resolve_placeholders(qt, ctx);
  llvm::json::Object out;
  if (qt.isNull()) {
    return out;
  }
  if (qt->isReferenceType()) {
    return autogen_for_type(qt->getPointeeType(), ctx);
  }
  const clang::Type *t = unqual(qt);
  if (!t) {
    return out;
  }

  // bool → {true, false}
  if (t->isBooleanType()) {
    out["strategy"] = "bool_pair";
    llvm::json::Array a;
    a.push_back(true);
    a.push_back(false);
    out["candidates"] = std::move(a);
    return out;
  }

  // enum → { enumerator names }
  if (t->isEnumeralType()) {
    llvm::json::Array a;
    if (const clang::EnumType *et = t->getAs<clang::EnumType>()) {
      if (const clang::EnumDecl *ed = et->getDecl()) {
        for (const clang::EnumConstantDecl *ec : ed->enumerators()) {
          if (!ec) {
            continue;
          }
          a.push_back(ec->getNameAsString());
        }
      }
    }
    out["strategy"] = "enum_values";
    out["candidates"] = std::move(a);
    return out;
  }

  // integer → boundary values honouring signedness + width
  if (t->isIntegerType()) {
    const uint64_t width = ctx.getTypeSize(qt);
    const bool is_signed = t->isSignedIntegerType();
    llvm::json::Array a;
    a.push_back(int64_t(0));
    a.push_back(int64_t(1));
    int64_t max_value = 0;
    if (is_signed) {
      if (width >= 64) {
        max_value = INT64_MAX;
      } else {
        max_value = (int64_t(1) << (int(width) - 1)) - 1;
      }
      a.push_back(int64_t(-1));
    } else {
      // Clamp unsigned max to int64 so llvm::json can serialise it.
      max_value = (width >= 63) ? INT64_MAX : ((int64_t(1) << int(width)) - 1);
    }
    a.push_back(max_value);
    out["strategy"] = "integer_boundary";
    out["candidates"] = std::move(a);
    return out;
  }

  // float/double → a few representative samples
  if (t->isFloatingType()) {
    llvm::json::Array a;
    a.push_back(double(0.0));
    a.push_back(double(-1.0));
    a.push_back(double(1.0));
    out["strategy"] = "float_samples";
    out["candidates"] = std::move(a);
    return out;
  }

  // pointer → null (or a valid addressable object, chosen by the generator)
  if (t->isPointerType()) {
    llvm::json::Array a;
    a.push_back(llvm::json::Value(nullptr));
    out["strategy"] = "null_or_valid";
    out["candidates"] = std::move(a);
    return out;
  }

  // Composite / opaque kinds: carry a strategy with no literal candidates.
  const char *strategy = nullptr;
  if (t->isArrayType()) {
    strategy = "array_stub";
  } else if (t->isFunctionType()) {
    strategy = "named_mock";
  } else if (llvm::isa<clang::TemplateSpecializationType>(t)) {
    strategy = "opaque_mock";
  } else if (llvm::isa<clang::TemplateTypeParmType>(t)) {
    strategy = "type_param";
  } else if (t->isRecordType()) {
    strategy = "record_stub";
  }
  if (strategy) {
    out["strategy"] = strategy;
    llvm::json::Array a;
    out["candidates"] = std::move(a);
    return out;
  }

  // void / unknown "other" → nothing to auto-generate; omit.
  return out;
}

llvm::json::Array template_args_from_array(llvm::ArrayRef<clang::TemplateArgument> args,
                                           const clang::PrintingPolicy &policy,
                                           clang::ASTContext &ctx) {
  llvm::json::Array out;
  for (const clang::TemplateArgument &ta : args) {
    switch (ta.getKind()) {
    case clang::TemplateArgument::Type: {
      clang::QualType at = resolve_placeholders(ta.getAsType(), ctx);
      out.push_back(at.isNull() ? llvm::json::Value("<null>")
                                : llvm::json::Value(at.getAsString(policy)));
      break;
    }
    case clang::TemplateArgument::Integral: {
      const llvm::APSInt &iv = ta.getAsIntegral();
      llvm::SmallString<24> buf;
      iv.toString(buf, 10);
      out.push_back(llvm::json::Value(std::string(buf.c_str(), buf.size())));
      break;
    }
    case clang::TemplateArgument::Template:
    case clang::TemplateArgument::TemplateExpansion:
    default: {
      std::string s;
      llvm::raw_string_ostream os(s);
      ta.print(policy, os, /*IncludeType=*/false);
      os.flush();
      out.push_back(llvm::json::Value(s));
      break;
    }
    }
  }
  return out;
}

llvm::json::Array template_args_for(clang::QualType qt,
                                    const clang::PrintingPolicy &policy,
                                    clang::ASTContext &ctx) {
  llvm::json::Array out;
  if (qt.isNull()) {
    return out;
  }
  // Peel reference / pointer wrappers.
  if (qt->isReferenceType() || qt->isPointerType()) {
    return template_args_for(qt->getPointeeType(), policy, ctx);
  }
  const clang::Type *t = qt.getTypePtr();
  if (!t) {
    return out;
  }
  if (const auto *et = llvm::dyn_cast<clang::ElaboratedType>(t)) {
    return template_args_for(et->getNamedType(), policy, ctx);
  }
  // Resolve placeholders first so `Wrap<decltype(0)>` yields ["int"].
  qt = resolve_placeholders(qt, ctx);
  const clang::Type *rt = qt.getTypePtr();
  const auto *tst = llvm::dyn_cast<clang::TemplateSpecializationType>(rt);
  if (!tst) {
    return out;
  }
  return template_args_from_array(tst->template_arguments(), policy, ctx);
}

} // namespace parser
