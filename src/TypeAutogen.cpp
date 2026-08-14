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

std::string type_kind_for(clang::QualType qt) {
  if (qt.isNull()) {
    return "unknown";
  }
  // Treat a reference by its value type.
  if (qt->isReferenceType()) {
    return type_kind_for(qt->getPointeeType());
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
                                           const clang::PrintingPolicy &policy) {
  llvm::json::Array out;
  for (const clang::TemplateArgument &ta : args) {
    switch (ta.getKind()) {
    case clang::TemplateArgument::Type: {
      clang::QualType at = ta.getAsType();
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
                                    const clang::PrintingPolicy &policy) {
  llvm::json::Array out;
  if (qt.isNull()) {
    return out;
  }
  // Peel reference / pointer wrappers.
  if (qt->isReferenceType() || qt->isPointerType()) {
    return template_args_for(qt->getPointeeType(), policy);
  }
  const clang::Type *t = qt.getTypePtr();
  if (!t) {
    return out;
  }
  if (const auto *et = llvm::dyn_cast<clang::ElaboratedType>(t)) {
    return template_args_for(et->getNamedType(), policy);
  }
  const auto *tst = llvm::dyn_cast<clang::TemplateSpecializationType>(t);
  if (!tst) {
    return out;
  }
  return template_args_from_array(tst->template_arguments(), policy);
}

} // namespace parser
