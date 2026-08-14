#pragma once

// TypeAutogen — Approach B: derive test-generation hints from the real Clang
// type (Type*/ASTContext) instead of guessing from the pretty-printed string.
//
// It classifies a QualType into a coarse `type_kind` and, where a meaningful
// representative value exists, produces an `autogen` suggestion
// {strategy, candidates} that a C/C++ test-data generator can consume directly.

#include "clang/AST/ASTContext.h"
#include "clang/AST/Type.h"
#include "llvm/Support/JSON.h"

#include <string>

namespace parser {

// Coarse classification of a type for test-generation purposes. Reference
// wrappers are unwrapped so the returned kind describes the value type.
// Possible values: "void", "bool", "enum", "integer", "float", "pointer",
// "array", "function", "template", "template_param", "record", "other",
// "unknown".
std::string type_kind_for(clang::QualType qt);

// Build an autogen suggestion {strategy, candidates} from the real type.
// Returns an empty object when no useful representative value can be produced
// (void / opaque "other"), in which case the caller should omit `autogen`.
llvm::json::Object autogen_for_type(clang::QualType qt, clang::ASTContext &ctx);

// Mức 1: extract the template arguments of a TemplateSpecializationType as an
// JSON array of strings (e.g. `Stack<double>&` -> ["double"], `std::map<K,V>`
// -> ["K","V"]). Reference/pointer qualifiers are unwrapped; elaborated sugar
// is peeled. Returns an empty array when the type is not a specialization.
llvm::json::Array template_args_for(clang::QualType qt,
                                    const clang::PrintingPolicy &policy);

// Same as template_args_for but from a raw ArrayRef of TemplateArguments
// (e.g. a ClassTemplateSpecializationDecl's template args), which has no
// TemplateSpecializationType to read from.
llvm::json::Array template_args_from_array(
    llvm::ArrayRef<clang::TemplateArgument> args,
    const clang::PrintingPolicy &policy);

} // namespace parser
