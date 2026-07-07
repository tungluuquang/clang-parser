# Clang Parser — Entity Identification Guide

**Parser version:** 1.4.0 | **Schema:** 1.0 | **LLVM:** 18

Tài liệu giải thích parser **xác định chính xác** từng node (hàm, class, statement, include, macro, …) và field **`stable_id`** dùng làm primary key khi lưu DB.

**Files kèm theo:**
- [`stable-id-example.json`](stable-id-example.json) — ví dụ JSON thật, gửi cho bạn
- [`entity-examples.json`](entity-examples.json) — output đầy đủ hơn từ parser

---

## 1. Field nào dùng để lưu lâu dài?

| Field | Ổn định? | Dùng khi |
|-------|----------|----------|
| **`stable_id`** | **Có** | **Primary key** — lưu DB, testcase, tra lại sau nhiều lần parse |
| `usr` | Có (symbol only) | Clang USR; với symbol thì `stable_id` = `usr` |
| `name` + `location` | Có (display) | Hiển thị, debug, tìm bằng tên |
| `node_id` | **Không** | Chỉ link graph trong 1 response — **không persist** |

---

## 2. Bảng `stable_id` theo loại node

| Loại node | `stable_id` | Ví dụ |
|-----------|-------------|-------|
| Hàm, class, enum, biến, field, parameter | **Clang USR** (= `usr`) | `c:@F@distance#$@S@Point#S0_#` |
| Statement trong CFG | `kind\|file\|line\|column\|offset` | `DeclStmt\|.../sample.cpp\|34\|5\|527` |
| `#include` | `include\|from\|to\|line` | `include\|.../main.cpp\|vector\|2` |
| Macro define | macro USR hoặc `macro\|name\|file\|line` | `c:macro_sample.cpp@50@macro@GREETING` |
| Macro expand | `macro_expand\|name\|file\|line` | `macro_expand\|MAX\|.../main.cpp\|5` |

---

## 3. Clang USR là gì?

**USR** (Unified Symbol Resolution) = chuỗi ID chuẩn do Clang sinh từ tên + loại + chữ ký symbol.

```cpp
clang::index::generateUSRForDecl(decl, buffer);
```

| Symbol | USR / `stable_id` |
|--------|-------------------|
| `enum Color` | `c:@E@Color` |
| `class Circle` | `c:@S@Circle` |
| `Circle::area()` | `c:@S@Circle@F@area#1` |
| `float distance(Point, Point)` | `c:@F@distance#$@S@Point#S0_#` |
| `Circle::radius_` (field) | `c:@S@Circle@FI@radius_` |

Statement **không có USR** → dùng location key (bảng trên).

---

## 4. Ví dụ JSON thật

### Function (symbol)

```json
{
  "name": "distance",
  "kind": "function",
  "usr": "c:@F@distance#$@S@Point#S0_#",
  "stable_id": "c:@F@distance#$@S@Point#S0_#",
  "node_id": 16,
  "location": { "file": "/path/sample.cpp", "line": 33, "column": 1 },
  "parameters": [
    { "name": "a", "type": "Point", "stable_id": "c:sample.cpp@503@F@distance#...#@a" }
  ],
  "cfg": {
    "function_stable_id": "c:@F@distance#$@S@Point#S0_#",
    "entry_block_id": 2
  }
}
```

→ Lưu DB: dùng **`stable_id`**. Bỏ qua `node_id`.

### Statement (CFG)

```json
{
  "kind": "DeclStmt",
  "stable_id": "DeclStmt|/path/sample.cpp|34|5|527",
  "text": "float dx = a.x - b.x;",
  "location": { "file": "/path/sample.cpp", "line": 34, "column": 5, "offset": 527 }
}
```

### Class + field

```json
{
  "name": "Circle",
  "kind": "CLASS",
  "usr": "c:@S@Circle",
  "stable_id": "c:@S@Circle",
  "fields": [
    { "name": "radius_", "type": "float", "stable_id": "c:@S@Circle@FI@radius_" }
  ]
}
```

### `#include`

```json
{
  "from": "/path/main.cpp",
  "path": "vector",
  "line": 2,
  "kind": "system",
  "stable_id": "include|/path/main.cpp|vector|2"
}
```

### Macro

```json
{
  "name": "GREETING",
  "file": "/path/macro_sample.cpp",
  "line": 2,
  "stable_id": "c:macro_sample.cpp@50@macro@GREETING"
}
```

---

## 5. Xác định "nó là gì" — Clang AST node

Parser không đoán từ text. Sau semantic analysis, classify bằng `isa<>` / `dyn_cast<>` trên AST:

| `kind` trong JSON | Clang AST node |
|-------------------|----------------|
| `function` | `FunctionDecl` (free function) |
| `virtual_method` / `method` | `CXXMethodDecl` |
| `constructor` / `destructor` | `CXXConstructorDecl` / `CXXDestructorDecl` |
| `CLASS` / `STRUCT` / `UNION` | `CXXRecordDecl` |
| `variable` | `VarDecl` (global/static) |
| `field` | `FieldDecl` |
| `enum` / enum value | `EnumDecl` / `EnumConstantDecl` |
| Statement | `Stmt` → `getStmtClassName()` (`IfStmt`, `ReturnStmt`, …) |

**Lọc bắt buộc:** user code (`!isInSystemHeader`) + definition (`isThisDeclarationADefinition`).

---

## 6. Các field phụ (không thay `stable_id`)

| Field | Mục đích |
|-------|----------|
| `name` | Qualified name — `Circle::area`, `distance` |
| `location` | File + line + column — hiển thị, debug |
| `node_id` | Link tạm: function ↔ CFG ↔ call (1 response) |
| `callee_usr` / `callee_node_id` | Call graph trong 1 response |
| `cfg_path` | File CFG trên disk — derive từ `name` |

---

## 7. Bảng tra nhanh

| Cần làm gì | Dùng field |
|------------|------------|
| Lưu DB / testcase | **`stable_id`** |
| Symbol lookup | `stable_id` hoặc `usr` (giống nhau) |
| Hiển thị cho người | `name` + `location` |
| Link graph trong 1 response | `node_id` (tạm) |
| Tìm CFG file | `name` → `cfg_path` |
| Parse lại nhanh | AST cache `*.ast` |

---

## 8. Tóm tắt gửi bạn (1 đoạn)

> Mỗi node có field **`stable_id`** — dùng làm primary key, ổn định giữa các lần parse.
> - **Symbol** (hàm, class, enum, field): `stable_id` = Clang **USR**
> - **Statement**: `stable_id` = `kind|file|line|column|offset`
> - **#include**: `stable_id` = `include|from|to|line`
> - **Macro**: macro USR hoặc `macro|name|file|line`
>
> **`node_id` đổi mỗi lần parse** — chỉ dùng link tạm trong 1 response, không lưu DB.

---

## 9. Chạy lại ví dụ

```bash
docker run --rm clang-parser:builder \
  /src/build/clang_parser \
  -func=distance \
  -cfg-out=/tmp/cfg \
  /src/fixtures/sample/sample.cpp \
  -- -std=c++17 -I/src/fixtures/sample
```

Export file mẫu:

```bash
cp docs/stable-id-example.json ~/Downloads/
```