# Activity Diagram — Lõi Functional của Parser Layer

Bản **tập trung vào luồng chức năng** (parsing thật sự), bỏ các bước vận hành/hạ tầng
(PCH, state warm/cold, giới hạn tài nguyên, backup S3, delivery inline/S3).
Nguồn code: `parser_runtime/parser_runner.py` + `src/` (C++ `clang_parser`).

```mermaid
flowchart TB
    classDef runtime fill:#E3F2FD,stroke:#1E88E5,color:#0D47A1
    classDef clang  fill:#FFF3E0,stroke:#EF6C00,stroke-width:2px,color:#E65100
    classDef cache  fill:#FFF8E1,stroke:#FFB300,color:#8D6E00
    classDef out    fill:#E8F5E9,stroke:#43A047,color:#1B5E20

    START(("Client sends parse request")):::runtime
    DONE(("Client receives parse result")):::runtime

    subgraph R["Runtime — điều phối"]
        direction TB
        FILES["Chọn danh sách file C/C++ nguồn"]:::runtime
        CALL["Gọi clang_parser"]:::runtime
    end

    subgraph C["clang_parser — phân tích (functional)"]
        direction TB
        RESOLVE["Giải lệnh biên dịch thật\n(compile_commands / cờ CLI)"]:::clang
        CACHE{"Có cache AST tái dùng ?"}:::cache
        COLD["Biên dịch source → AST (cold)"]:::clang
        LOAD["Nạp AST / dựng AST context"]:::clang
        ASTOK["AST + thông tin preprocess sẵn sàng"]:::clang
        WALK["Cursor: đi cây AST (RecursiveASTVisitor)\nhàm/class/enum/typedef/biến\n+ canonical_type / type_kind / autogen"]:::clang
        PP["Include & Macro: móc preprocessor\n(PPCallbacks)"]:::clang
        DIAG["Diag: thu compiler diagnostics"]:::clang
        CFGP["CFG: dựng bằng clang::CFG"]:::clang
        ACC["Gom vào file_result (JSON)"]:::clang
        RESULT["Xuất kết quả JSON"]:::out
    end

    START -- "yêu cầu parse" --> FILES
    FILES -- "danh sách file nguồn" --> CALL
    CALL -- "khởi động tiến trình con" --> RESOLVE
    RESOLVE -- "lệnh biên dịch" --> CACHE
    CACHE -- "chưa có: biên dịch" --> COLD
    CACHE -- "có: dùng lại" --> LOAD
    COLD -- "AST đã tạo" --> LOAD
    LOAD -- "AST + thông tin preprocess đã sẵn" --> ASTOK
    COLD -- "thu lúc preprocess (PPCallbacks)" --> PP
    COLD -- "thu lúc compile (diagnostics)" --> DIAG
    ASTOK -- "đi cây" --> WALK
    ASTOK -- "tính toán" --> CFGP
    WALK -- "entities & types" --> ACC
    PP -- "includes, macros" --> ACC
    DIAG -- "diagnostics" --> ACC
    CFGP -- "cfg" --> ACC
    ACC -- "file_result JSON (1 file)" --> RESULT
    RESULT -- "JSON trả về" --> DONE
```
