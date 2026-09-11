#include "TypeAutogen.h"

#include "clang/AST/Decl.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/TemplateBase.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/Support/raw_ostream.h"

#include <climits>
#include <cstdint>
#include <string>

// =============================================================================
// TypeAutogen.cpp — "lớp thuật toán" nằm giữa Clang AST và JSON output của
// parser. Toàn bộ xử lý `auto` / `decltype(expr)` của parser tập trung ở đây.
//
// ── BỐI CẢNH: Clang lưu kiểu trong bộ nhớ như thế nào? ──────────────────────
//
//  * clang::QualType = (con trỏ tới clang::Type) + (các bit qualifier
//    const/volatile/restrict). Ví dụ `const int` là: Type* -> BuiltinType int
//    kèm bit const. Vì vậy qt.getTypePtr() LUÔN trả về kiểu "không qualifier" —
//    đây là lý do phải requal() ở resolve_impl() bên dưới.
//
//  * clang::Type là CÂY NODE. Nhiều node chỉ là "sugar" — vỏ bọc quanh node khác:
//       DecltypeType        -> kiểu của biểu thức viết trong decltype(expr)
//       AutoType            -> kiểu đã deduce của `auto` (kế thừa DeducedType)
//       DeducedTemplateSpecializationType -> `Foo x{...}` (cũng là DeducedType)
//       PointerType / ReferenceType / ParenType / ArrayType -> cấu trúc khai báo
//       ElaboratedType      -> tên có định danh, vd `std::vector<...>`
//       TemplateSpecializationType -> `Foo<A, B>`
//    Node "thật" (không sugar): BuiltinType (int, float...), RecordType
//    (struct/class), EnumType...
//
//  * Mỗi node sugar TỰ BIẾT bóc 1 bước qua desugar() — đây là NGUYÊN LIỆU mà
//    Clang cấp sẵn. Nhưng Clang KHÔNG có API nào làm được việc:
//      "đi hết cây, CHỈ thay node auto/decltype, giữ nguyên mọi typedef khác".
//        - QualType::getDesugaredType(ctx) -> chỉ bóc tầng NGOÀI CÙNG
//          (header ghi rõ: `T*` vẫn in `T*`, không đụng vào trong con trỏ)
//        - QualType::getCanonicalType()    -> bóc HẾT (mất luôn typedef
//          không liên quan: `MyInt` -> `int`)
//    => Khoảng trống ở giữa ấy chính là resolve_impl() (~130 dòng tự viết).
//
// ── Ý NGHĨA 3 TIER trong JSON output ────────────────────────────────────────
//   tier 1  "type" / "return_type"                   : as-written (nguyên văn)
//   tier 2  "effective_type" / "return_effective_type": resolve CHỈ placeholder
//   tier 3  "canonical_type" / "return_canonical_type": Clang bóc toàn bộ sugar
//   Tier 2 chỉ emit khi KHÁC tier 1 (gate contains_placeholder_type để chi phí
//   gần bằng 0 cho kiểu thường).
// =============================================================================

namespace parser {

// Helper: lấy con trỏ Type thuần từ QualType (đã tách qualifier); trả nullptr
// nếu qt null. Đệ quy nội bộ của ta làm việc trên con trỏ này.
static const clang::Type *unqual(const clang::QualType &qt) {
  return qt.getTypePtrOrNull();
}

// ---------------------------------------------------------------------------
// Placeholder (`auto` / `decltype(expr)` / deduced template specialization)
// resolution. The `type`/`return_type` JSON fields deliberately keep the
// as-written spelling; these helpers produce the readable *resolved* form.
// ---------------------------------------------------------------------------

// -----------------------------------------------------------------------------
// Gate rẻ: "trong cây kiểu này CÓ node auto/decltype (đã deduce) nào không?"
//
// Tại sao cần: bước resolve tốn kém (phải rebuild node qua ASTContext). 99%
// kiểu trong code thực KHÔNG có placeholder, nên caller nào sắp gọi hàm đắt
// đều hỏi hàm này TRƯỚC; false là dừng ngay, chi phí chỉ vài lần dyn_cast.
//
// Kỹ thuật Clang:
//   * llvm::isa<T>(t)      — "t có PHẢI node T không?" (bool).
//   * llvm::dyn_cast<T>(t) — down-cast có kiểm tra, trả nullptr nếu sai loại.
//     Cả hai dựa trên "classof" mà mỗi node Clang tự khai báo (RTTI-lite).
//   * Đệ quy đi QUA node wrapper — vì placeholder có thể nằm SÂU:
//     `decltype(0)*`, `const decltype(f())&`, `std::vector<decltype(0)>`.
// -----------------------------------------------------------------------------
bool contains_placeholder_type(clang::QualType qt) {
  if (qt.isNull()) {
    return false;
  }
  // getTypePtr() = Type* đã tách qualifier (qualifier nằm trên QualType).
  const clang::Type *t = qt.getTypePtr();
  if (!t) {
    return false;
  }
  // decltype(expr) LUÔN là placeholder cần resolve (node DecltypeType luôn
  // mang theo kiểu đã resolve bên trong — xem resolve_impl).
  if (llvm::isa<clang::DecltypeType>(t)) {
    return true;
  }
  // AutoType / DeducedTemplateSpecializationType kế thừa DeducedType — cast
  // một lần bắt được cả hai. Chỉ tính là placeholder khi ĐÃ deduce: auto chưa
  // deduce (parameter của lambda generic, body template...) không có kiểu nào
  // để "resolve sang", coi như không có placeholder.
  if (const auto *dt = llvm::dyn_cast<clang::DeducedType>(t)) {
    return !dt->getDeducedType().isNull();
  }
  // Từ đây xuống là các node wrapper THUẦN (không phải placeholder) — đệ quy
  // vào "component" duy nhất của chúng:
  if (const auto *ptr = llvm::dyn_cast<clang::PointerType>(t)) {
    return contains_placeholder_type(ptr->getPointeeType()); // `T*`  -> T
  }
  if (const auto *ref = llvm::dyn_cast<clang::ReferenceType>(t)) {
    return contains_placeholder_type(ref->getPointeeType()); // `T&`/`T&&` -> T
  }
  if (const auto *paren = llvm::dyn_cast<clang::ParenType>(t)) {
    return contains_placeholder_type(paren->getInnerType()); // `(T)` -> T
  }
  if (const auto *elab = llvm::dyn_cast<clang::ElaboratedType>(t)) {
    // `std::vector<int>`, `struct Foo` — kiểu thật nằm ở getNamedType().
    return contains_placeholder_type(elab->getNamedType());
  }
  if (const auto *arr = llvm::dyn_cast<clang::ArrayType>(t)) {
    // Bắt được cả 4 loại: ConstantArray / IncompleteArray /
    // DependentSizedArray / VariableArray (classof của base class).
    return contains_placeholder_type(arr->getElementType());
  }
  if (const auto *tst = llvm::dyn_cast<clang::TemplateSpecializationType>(t)) {
    // `Foo<A, B>` — placeholder có thể nằm trong ARGUMENT (`Wrap<decltype(0)>`).
    // Chỉ argument loại Type (mang QualType) mới cần duyệt; argument số
    // (Integral) hay tên template khác (Template) không chứa QualType.
    for (const clang::TemplateArgument &arg : tst->template_arguments()) {
      if (arg.getKind() == clang::TemplateArgument::Type &&
          contains_placeholder_type(arg.getAsType())) {
        return true;
      }
    }
    return false;
  }
  // Node cụ thể (BuiltinType, RecordType, EnumType, FunctionType...) — không
  // thể chứa placeholder bên trong, dừng.
  return false;
}

// =============================================================================
// resolve_impl — THUẬT TOÁN CHÍNH: structural rewrite của cây kiểu.
//
// Input : QualType bất kỳ (placeholder có thể ở bất cứ tầng nào của cây).
// Output: QualType mới trong đó MỌI node DecltypeType / DeducedType-đã-deduce
//         được thay bằng kiểu đã resolve; MỌI sugar khác GIỮ NGUYÊN.
//
// 4 nguyên tắc thiết kế:
//   1. Dispatch theo loại node. DecltypeType và AutoType KHÔNG chung interface
//      (DecltypeType kế thừa Type trực tiếp, KHÔNG phải DeducedType) nên phải
//      2 nhánh với 2 getter khác nhau — bẫy kinh điển là gọi getUnderlyingExpr()
//      (trả về *biểu thức* trong decltype, không phải kiểu!).
//   2. Short-circuit: node con không đổi -> trả nguyên node cha. Tránh rebuild
//      thừa và giữ đúng identity của kiểu đã được ASTContext "unique" hoá
//      (cùng nội dung = cùng con trỏ trong bộ nhớ của Clang).
//   3. Mỗi lần rebuild qua factory của ASTContext phải RE-APPLY qualifier,
//      vì qualifier nằm trên QualType chứ không nằm trong Type*.
//   4. Auto chưa deduce -> giữ nguyên, TUYỆT ĐỐI không đệ quy tiếp: desugar()
//      của nó trả chính nó => loop vô hạn nếu không guard.
// =============================================================================
static clang::QualType resolve_impl(clang::QualType qt, clang::ASTContext &ctx) {
  if (qt.isNull()) {
    return qt;
  }
  // getTypePtr() cho Type* thuần (đã tách qualifier) — mọi dyn_cast dưới đây
  // phân loại NODE, không phân loại qualifier.
  const clang::Type *t = qt.getTypePtr();
  if (!t) {
    return qt;
  }
  // Lưu qualifier của NODE HIỆN TẠI. Chúng thuộc về node này (vd `const
  // decltype(f())` — const bám trên node DecltypeType), nên mọi kết quả rebuild
  // đều phải "mặc lại" qua requal() ở mỗi return.
  clang::Qualifiers quals = qt.getQualifiers();
  auto requal = [&](clang::QualType base) -> clang::QualType {
    // getQualifiedType là factory chuẩn của Clang để gắn qualifier lên kiểu
    // (idempotent: gắn bit đã có là no-op).
    return quals.empty() ? base : ctx.getQualifiedType(base, quals);
  };

  // ── NHÁNH 1: decltype(expr) ────────────────────────────────────────────────
  // CẮT LỘI: getUnderlyingExpr() trả về *biểu thức* gốc viết trong decltype
  // (cái `0` trong `decltype(0)`) — KHÔNG phải kiểu. Kiểu đã resolve chỉ nằm ở
  // getUnderlyingType() (đúng như desugar() làm). Sau khi bóc, kiểu bên
  // dưới CÓ THỂ vẫn là sugar khác (typedef, elaborated...) nên phải đệ quy tiếp.
  if (const auto *dt = llvm::dyn_cast<clang::DecltypeType>(t)) {
    clang::QualType underlying = dt->getUnderlyingType();
    if (underlying.isNull()) {
      return qt; // phòng hờ: decltype lỗi/dependent không có kiểu bên dưới
    }
    return requal(resolve_impl(underlying, ctx));
  }
  // ── NHÁNH 2: auto / CTAD (DeducedTemplateSpecializationType) ──────────────
  // Hai node này MỚI là DeducedType — API đúng là getDeducedType().
  // Guard quan trọng: getDeducedType() null nghĩa là auto CHƯA deduce (lambda
  // generic, template chưa instantiate). Khi đó DeducedType::desugar() trả về
  // CHÍNH NÓ — nếu không guard mà gọi desugar() thì đệ quy vô hạn!
  if (const auto *dt = llvm::dyn_cast<clang::DeducedType>(t)) {
    clang::QualType deduced = dt->getDeducedType();
    if (deduced.isNull()) {
      return qt; // undeduced → giữ nguyên (kết quả: effective_type không emit)
    }
    return requal(resolve_impl(deduced, ctx));
  }

  // ── CÁC NODE WRAPPER THUẦN ────────────────────────────────────────────────
  // Pattern chung cho tất cả: (1) resolve node con trước, (2) nếu node con
  // KHÔNG đổi (r == inner) -> trả nguyên node cha (short-circuit, giữ identity),
  // (3) có đổi -> dựng lại node cha qua factory của ASTContext, truyền nguyên
  // các thuộc tính phụ (size, modifier, qualifier...) rồi requal().

  // `T*` — PointerType là node cụ thể nên getDesugaredType() của Clang KHÔNG
  // bao giờ đụng vào trong nó; ta chủ động đi vào pointee.
  if (const auto *ptr = llvm::dyn_cast<clang::PointerType>(t)) {
    clang::QualType inner = ptr->getPointeeType();
    clang::QualType r = resolve_impl(inner, ctx);
    return r == inner ? qt : requal(ctx.getPointerType(r));
  }
  // `T&` / `T&&` — phải phân biệt LValue/RValue để giữ ĐÚNG cách viết trong
  // source. Cạm bẫy: ReferenceType::isSpelledAsLValue() là cờ riêng khỏi loại
  // node (chỉ có ý nghĩa với `&`), ví dụ `int (&)[N]` là LValue nhưng spelled
  // khác — factory getLValueReferenceType nhận cờ này để tái tạo trung thực.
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
  // `(T)` — hiếm gặp (declarator phức tạp), nhưng xử lý cho đủ.
  if (const auto *paren = llvm::dyn_cast<clang::ParenType>(t)) {
    clang::QualType inner = paren->getInnerType();
    clang::QualType r = resolve_impl(inner, ctx);
    return r == inner ? qt : requal(ctx.getParenType(r));
  }
  // `std::vector<...>`, `struct Foo`, `N::Bar` — giữ nguyên keyword + NNS
  // (NestedNameSpecifier = đoạn `std::`) để tên in ra vẫn đầy đủ, không mất
  // prefix namespace như khi dùng canonical.
  if (const auto *elab = llvm::dyn_cast<clang::ElaboratedType>(t)) {
    clang::QualType named = elab->getNamedType();
    clang::QualType r = resolve_impl(named, ctx);
    if (r == named) {
      return qt;
    }
    return requal(ctx.getElaboratedType(elab->getKeyword(), elab->getQualifier(), r));
  }
  // ── 4 LOẠI MẢNG ── cùng một pattern: resolve element type, rồi dựng lại
  // mảng với nguyên size / size-modifier / index-qualifier cũ. Tách 4 nhánh vì
  // factory của mỗi loại nhận tham số khác nhau.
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
  // `Foo<A, B>` — THAY ĐỔI TRONG ARGUMENT là case khó nhất mà
  // getDesugaredType() của Clang bỏ lỡ: TST là node "cụ thể" với Clang, nên nó
  // không bao giờ đi vào trong `<...>`. Ta phải:
  //   (1) copy từng argument — chỉ argument loại Type (mang QualType) mới
  //       được resolve; argument số (`Array<int, 4>` → Integral) hay tên
  //       template (`Outer<std::vector>` → Template) giữ nguyên;
  //   (2) chỉ rebuild khi CÓ ít nhất một argument đổi (cờ `changed`);
  //   (3) giữ nguyên getTemplateName() — TemplateName đã mang sẵn qualifier
  //       (`std::`), nên tên in ra vẫn là `std::vector<int>` chứ không mất prefix.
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

// Wrapper public cho resolve_impl. (resolve_impl giữ static; hàm này là cửa
// vào chính thức cho các serializer ở StmtSerializer / CursorExtractor.)
clang::QualType resolve_placeholders(clang::QualType qt, clang::ASTContext &ctx) {
  return resolve_impl(qt, ctx);
}

// -----------------------------------------------------------------------------
// Sinh tier-2 ("effective_type") cho JSON. Quy tắc:
//   * không có placeholder          -> ""  (caller KHÔNG ghi field)
//   * resolve xong trùng spelling   -> ""  (vd auto chưa deduce — giữ nguyên)
//   * còn lại                       -> chuỗi kiểu hiệu lực, vd:
//        `decltype(0)*`        -> "int *"
//        `std::vector<decltype(0)>` -> "std::vector<int>"
//        `decltype(MyInt())`   -> "MyInt"   (typedef được GIỮ — khác canonical!)
// So sánh bằng CHUỖI (không phải QualType) vì mục tiêu là độ đọc: hai node khác
// nhau nhưng in ra giống nhau thì với consumer không có gì mới để hiển thị.
// -----------------------------------------------------------------------------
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

// -----------------------------------------------------------------------------
// Tier 3: canonical type với policy sạch — xem comment ở TypeAutogen.h.
// Copy policy riêng: chỉ áp cho tier-3 canonical, KHÔNG đụng policy dùng cho
// tier-1 (as-written) để giữ nguyên văn source.
// -----------------------------------------------------------------------------
std::string canonical_type_str(clang::QualType qt,
                               const clang::PrintingPolicy &policy) {
  if (qt.isNull()) {
    return "";
  }
  clang::PrintingPolicy p = policy;
  p.SuppressTagKeyword = true;
  return qt.getCanonicalType().getAsString(p);
}

// -----------------------------------------------------------------------------
// Tên concept ràng buộc của `C auto` (C++20). Đi qua các wrapper
// (paren/ref/ptr/elaborated) tới node AutoType — constraint gắn trên CHÍNH
// node đó qua getTypeConstraintConcept(). dyn_cast<AutoType> chứ không phải
// DeducedType: auto thường không có constraint, DeducedTemplateSpecialization
// cũng vậy. Trả "" khi không có ràng buộc. Đây là dữ liệu DUY NHẤT cho
// generator khi auto chưa deduce (trường hợp không có effective_type).
// -----------------------------------------------------------------------------
std::string type_constraint_for(clang::QualType qt) {
  const clang::Type *t = qt.getTypePtrOrNull();
  while (t) {
    if (const auto *paren = llvm::dyn_cast<clang::ParenType>(t)) {
      t = paren->getInnerType().getTypePtrOrNull();
      continue;
    }
    if (const auto *ref = llvm::dyn_cast<clang::ReferenceType>(t)) {
      t = ref->getPointeeType().getTypePtrOrNull();
      continue;
    }
    if (const auto *ptr = llvm::dyn_cast<clang::PointerType>(t)) {
      t = ptr->getPointeeType().getTypePtrOrNull();
      continue;
    }
    if (const auto *elab = llvm::dyn_cast<clang::ElaboratedType>(t)) {
      t = elab->getNamedType().getTypePtrOrNull();
      continue;
    }
    if (const auto *at = llvm::dyn_cast<clang::AutoType>(t)) {
      if (const clang::ConceptDecl *concept = at->getTypeConstraintConcept()) {
        return concept->getQualifiedNameAsString();
      }
      return "";
    }
    if (const auto *ttp = llvm::dyn_cast<clang::TemplateTypeParmType>(t)) {
      // Abbreviated function template (`void f(MyIntegral auto v)`) — Clang
      // phát minh ra TemplateTypeParmDecl ẩn và constraint nằm trên decl đó
      // (in ra "MyIntegral auto" nhưng node KHÔNG phải AutoType — bẫy thực tế).
      const clang::TemplateTypeParmDecl *pd = ttp->getDecl();
      if (pd && pd->hasTypeConstraint() &&
          pd->getTypeConstraint()->getNamedConcept()) {
        return pd->getTypeConstraint()->getNamedConcept()->getQualifiedNameAsString();
      }
      return "";
    }
    break;
  }
  return "";
}

// -----------------------------------------------------------------------------
// Phân loại thô kiểu thành 1 chuỗi kind cho consumer (test-data generator).
//
// Điểm tinh tế: các predicate của Clang (isIntegerType, isRecordType...) đều
// chạy trên CanonicalType bên trong — tức CHÚNG TỰ "nhìn xuyên" sugar. Vì vậy
// `decltype(0)` (canonical = int) thực ra đã trả "integer" đúng NGAY CẢ khi
// không bóc. Hai nhánh placeholder ở dưới chủ yếu để (a) code tự giải thích rõ,
// (b) xử lý đúng auto CHƯA deduce — trả "other" thay vì rơi xuống đáy ladder.
// -----------------------------------------------------------------------------
std::string type_kind_for(clang::QualType qt) {
  if (qt.isNull()) {
    return "unknown";
  }
  // `const T&` / `T&&` — phân loại theo KIỂU GIÁ TRỊ (bóc lớp reference).
  if (qt->isReferenceType()) {
    return type_kind_for(qt->getPointeeType());
  }
  // Bóc placeholder TẦNG NGOÀI cùng trước khi phân loại (đệ quy xử lý nốt các
  // tầng sâu hơn). Nếu bên dưới vẫn là sugar khác thì predicate ladder cũng
  // tự xuyên được nhờ canonical.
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
  // Resolve placeholder TRƯỚC để `decltype(0)` / `decltype(cond)` được sinh
  // giá trị test y như int / bool thật. resolve là no-op cho kiểu thường.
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
    // getTypeSize = số BIT thật của kiểu (int=32, long long=64...); tính trên
    // kiểu đã resolve nên decltype sang int vẫn ra đúng 32.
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

// -----------------------------------------------------------------------------
// Bóc template args thành JSON array string, ví dụ:
//   `Stack<double>&`        -> ["double"]
//   `Wrap<decltype(0)>`     -> ["int"]        ← placeholder được resolve TRƯỚC
//   `Array<int, 4>`         -> ["int", "4"]   ← arg số in qua APSInt
//
// TemplateArgument là union có "kind":
//   Type      — mang QualType  -> resolve + getAsString
//   Integral  — mang APSInt (số nguyên không dấu lớn tùy ý) -> toString(base 10)
//   Template/TemplateExpansion — tên template lồng nhau -> ta.print()
//   các kind khác (Expression, Pack, Null...) — rơi vào default, in liền.
// -----------------------------------------------------------------------------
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

// Entry point cho field "template_args" trong JSON: đi từ QualType của
// param/return/field tới danh sách argument. Thứ tự bóc vỏ:
//   reference/pointer -> ElaboratedType -> resolve placeholder -> TST.
// Resolve TRƯỚC khi dyn_cast TST là điểm mấu chốt: `Wrap<decltype(0)>` sau
// resolve trở thành TST-over-int, nên args in ra là ["int"] chứ không phải
// ["decltype(0)"] như hành vi cũ (bug đã fix).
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
