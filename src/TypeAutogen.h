#pragma once

// TypeAutogen — Approach B: derive test-generation hints from the real Clang
// type (Type*/ASTContext) instead of guessing from the pretty-printed string.
//
// It classifies a QualType into a coarse `type_kind` and, where a meaningful
// representative value exists, produces an `autogen` suggestion
// {strategy, candidates} that a C/C++ test-data generator can consume directly.
//
// Placeholder handling: a declared type can be written as `auto` / `decltype(expr)`
// (or a deduced template specialization). For consumers we expose:
//   - contains_placeholder_type()  — cheap structural scan (gate)
//   - resolve_placeholders()       — structural rewrite that replaces every
//     DecltypeType / deduced AutoType / DeducedTemplateSpecializationType node
//     with its resolved type while preserving unrelated sugar (typedefs,
//     pointer/reference/array structure, qualifiers, as-written qualifier names).
//   - effective_type_str()         — resolve_placeholders + getAsString; empty
//     when there is nothing to resolve.
// The `type`/`return_type` JSON fields keep the as-written spelling so the
// source text stays visible; the resolved form goes into `effective_type` /
// `return_effective_type` (emitted only when it differs from the spelling).

#include "clang/AST/ASTContext.h"
#include "clang/AST/Type.h"
#include "llvm/Support/JSON.h"

#include <string>

namespace parser {

// True when the type tree contains a DecltypeType or a deduced
// AutoType / DeducedTemplateSpecializationType anywhere (pointer/ref/array
// wrappers and template arguments included). Undeduced placeholders (e.g. a
// generic-lambda `auto` parameter) are not resolvable and are ignored.
bool contains_placeholder_type(clang::QualType qt);

// Structurally rewrite qt, replacing every placeholder node with its resolved
// form. Pointer/reference (with `&` vs `&&` spelling), paren, array,
// elaborated (qualified-name) and template-specialization wrappers are rebuilt
// via ASTContext; unrelated typedef names are preserved. Returns qt unchanged
// when there is nothing to resolve.
clang::QualType resolve_placeholders(clang::QualType qt, clang::ASTContext &ctx);

// Pretty-printed resolved type; returns "" when the type has no placeholder
// nodes or resolves to the same spelling.
std::string effective_type_str(clang::QualType qt, clang::ASTContext &ctx,
                               const clang::PrintingPolicy &policy);

// Tier 3 helper: in canonical type với policy "sạch" (SuppressTagKeyword=true)
// — `class std::basic_string<char>` -> `std::basic_string<char>`,
// `const struct Box &` -> `const Box &`. Dùng cho mọi field *_canonical_type.
std::string canonical_type_str(clang::QualType qt,
                               const clang::PrintingPolicy &policy);

// Tên concept ràng buộc trên placeholder `C auto` (C++20), vd trả "MyInt" cho
// `void f(MyInt auto v)`. Trả "" nếu không có. LƯU Ý: constraint nằm TRÊN node
// AutoType và MẤT sau khi resolve, nên hàm này đọc từ kiểu as-written — đây là
// dữ liệu duy nhất cho generator khi auto chưa deduce (không có effective_type).
std::string type_constraint_for(clang::QualType qt);

// Coarse classification of a type for test-generation purposes. Reference
// wrappers are unwrapped so the returned kind describes the value type.
// Possible values: "void", "bool", "enum", "integer", "float", "pointer",
// "array", "function", "template", "template_param", "record", "other",
// "unknown".
std::string type_kind_for(clang::QualType qt);

// Build an autogen suggestion {strategy, candidates} from the real type.
// Placeholder nodes are resolved first, so `decltype(0)` yields an
// integer_boundary set just like a plain `int`. Returns an empty object when
// no useful representative value can be produced (void / opaque "other"), in
// which case the caller should omit `autogen`.
llvm::json::Object autogen_for_type(clang::QualType qt, clang::ASTContext &ctx);

// Mức 1: extract the template arguments of a TemplateSpecializationType as an
// JSON array of strings (e.g. `Stack<double>&` -> ["double"], `std::map<K,V>`
// -> ["K","V"]). Placeholder arguments are resolved first
// (`Wrap<decltype(0)>` -> ["int"]). Reference/pointer qualifiers are unwrapped;
// elaborated sugar is peeled. Returns an empty array when the type is not a
// specialization.
llvm::json::Array template_args_for(clang::QualType qt,
                                    const clang::PrintingPolicy &policy,
                                    clang::ASTContext &ctx);

// Same as template_args_for but from a raw ArrayRef of TemplateArguments
// (e.g. a ClassTemplateSpecializationDecl's template args), which has no
// TemplateSpecializationType to read from.
llvm::json::Array template_args_from_array(
    llvm::ArrayRef<clang::TemplateArgument> args,
    const clang::PrintingPolicy &policy, clang::ASTContext &ctx);

} // namespace parser
