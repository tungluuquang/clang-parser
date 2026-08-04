# Script thuyết trình — Parser Layer

Tài liệu gộp **2 script** theo 2 mức chi tiết:

| Script | Sơ đồ dùng kèm | Thời lượng gợi ý | Khi nào dùng |
|--------|----------------|------------------|--------------|
| **[A] Tổng quan 7 bước** | Flow high-level (VOL → Gateway → Runtime → AST → cache → ART → output) | ~5–7 phút | Mở đầu, slide chính |
| **[B] Chi tiết ①–⑰** | Flow numbered L0–L4 (Gateway → Runtime → Clang → delivery) | ~8–12 phút | Hỏi sâu / phần kỹ thuật |

**Cách trình bày đề xuất:** chạy **Script A** trước; khi thầy hỏi cold/warm, Clang, output chuẩn → chuyển **Script B**.

**Repo:** `clang-setup` · Parser `1.4.0` · LLVM/Clang 18 · LibTooling

---

## Mục lục

1. [Script A — Tổng quan 7 bước](#script-a--tổng-quan-7-bước)
2. [Script B — Chi tiết ①–⑰ + gọi Clang + output chuẩn](#script-b--chi-tiết--gọi-clang--output-chuẩn)
3. [Bảng thuật ngữ (dùng chung)](#bảng-thuật-ngữ-dùng-chung)
4. [Q&A dự phòng](#qa-dự-phòng)
5. [Phụ lục — sơ đồ Mermaid](#phụ-lục--sơ-đồ-mermaid)

---

# Script A — Tổng quan 7 bước

**Slide chính:** flowchart ①→⑦ (bản lược, không tên hàm Clang)  
**Giọng:** rõ, chậm ở cold/warm; không sa API trừ khi bị hỏi

---

## A0. Mở đầu (~30s)

> “Phần em trình bày là **luồng hoạt động của Parser Layer** — module nhận mã nguồn C/C++ của project và trả về **kết quả phân tích dạng JSON** để hệ thống phía sau sử dụng.
>
> Kiến trúc chia **7 bước** trên slide: từ **input project** → **Gateway** → **Runtime** → **phân tích AST** → **cache** → **lưu trữ S3** → **trả kết quả**.
> Em sẽ đi lần lượt theo số trên sơ đồ.”

---

## A1. Input — Project Storage VOL (~40s)

*Chỉ vào box ①*

> “Đầu vào không chỉ là file `.cpp`, mà là **cả project** trong vùng lưu trữ VOL — có thể là NFS/EFS.
> Quan trọng nhất là hai thứ:
> **một**, source code;
> **hai**, `compile_commands.json` — file mô tả **mỗi file được biên dịch với cờ nào**: include path, macro define, chuẩn C++…
>
> Nhờ vậy parser phân tích **đúng ngữ cảnh build**, không parse ‘mù’ thiếu header.”

**Nếu thầy hỏi VOL:**

> “VOL là volume project — nơi mount source read-only vào container parser.”

---

## A2. Gateway — nhận & định tuyến (~45s)

*Chỉ ②: POST /parse → chọn Runtime*

> “Request từ client hoặc core system vào **Parser Gateway** qua API **POST /parse**.
> Gateway **không** phân tích C++. Nhiệm vụ là **cổng vào** và **định tuyến**:
> dựa trên **project_id**, chọn **Runtime** phụ trách project đó — qua cấu hình cố định hoặc consistent hashing.
>
> Mục tiêu: nhiều project / nhiều runtime, request luôn về đúng worker có cache của project đó.”

**Câu chốt:**

> “Gateway = lễ tân + chỉ đường; không phải máy phân tích.”

---

## A3. Runtime — điều phối parse (~50s)

*Chỉ ③: Warm/Cold → PCH → clang_parser*

> “Tới **Runtime** — process/daemon trong container, gắn với project.
>
> **Thứ nhất**, **Warm/Cold Manager** hỏi: project này **đã có cache AST chưa**?
> - Chưa, hoặc bị ép cold → đi **cold path**.
> - Đã có → **warm path**, tái sử dụng.
>
> **Thứ hai**, lớp **PCH** tùy chọn: precompile một phần header hay dùng, **giảm thời gian cold** khi include nhiều.
>
> **Thứ ba**, Runtime **gọi binary `clang_parser`** — tool C++ thật sự dùng Clang để phân tích. Runtime chủ yếu **điều phối**, spawn process, quản lý cache, không tự ‘hiểu’ C++.”

---

## A4. Phân tích AST — trái tim luồng (~90s) ⭐

*Chỉ ④: Cold / Warm → Nạp AST → Trích xuất*

> “Đây là phần cốt lõi.
>
> **Cold path:** lần đầu hoặc cache hết hạn — parser **biên dịch source theo đúng flags**, sinh ra file **`.ast` binary** — bản đóng băng AST của translation unit. Chi phí cao vì phải đi qua frontend compiler.
>
> **Warm path:** đã có `.ast` hợp lệ — **không biên dịch lại source**, chỉ **dùng lại file cache**. Tiết kiệm phần tốn thời gian nhất: preprocess, parse, semantic trên source.
>
> Dù cold hay warm, bước tiếp theo giống nhau:
> **Nạp AST vào bộ nhớ** — có cây cú pháp/semantic trong RAM — rồi **trích xuất**:
> entities như hàm, class; quan hệ include; macro; diagnostic; và CFG nếu cần.
>
> Kết quả trích xuất gom thành **JSON**, không dump nguyên cây AST ra text.”

**Câu chốt cold/warm:**

> “Cold = **tạo** cache AST từ source. Warm = **tái sử dụng** cache. Cả hai đều **đọc AST và trích JSON**.”

---

## A5. Cache local (~30s)

*Chỉ ⑤*

> “Trên Runtime có **cache local** tốc độ cao:
> - **`.ast`** — cache phân tích, phục vụ warm;
> - **Parse result JSON** — buffer kết quả job vừa chạy.
>
> Cache gắn theo project, nên request sau của cùng project nhanh hơn nhờ warm.”

---

## A6. ART — lưu trữ bền (~35s)

*Chỉ ⑥*

> “Ngoài disk local, hệ thống có lớp **ART** trên MinIO/S3:
> - **Backup `.ast`** bất đồng bộ — container rebuild vẫn kéo lại cache;
> - **JSON lớn** — vượt ngưỡng khoảng **5MB** thì đẩy S3, tránh nhồi body HTTP.
>
> Local tối ưu tốc độ; ART tối ưu **bền và tải mạng**.”

---

## A7. Trả kết quả (~40s)

*Chỉ ⑦*

> “Trả về client qua Gateway:
> - JSON **nhỏ** → **inline** trong HTTP response;
> - JSON **lớn** → upload S3, response chỉ mang **link/URI**.
>
> Phía **Java Consumer** — phase sau, planned — nhận envelope đó, deserialize thành **cây semantic INode** trong core.
> Parser layer kết thúc khi đã giao **JSON chuẩn** (hoặc URI trỏ tới JSON).”

---

## A8. Kết & tóm tắt (~30s)

> “Tóm lại một vòng request:
> **Input project** → **Gateway định tuyến** → **Runtime cold/warm** → **tạo hoặc reuse AST** → **trích xuất JSON** → **cache + S3 nếu cần** → **trả client**.
>
> Điểm thiết kế: **tách cổng HTTP khỏi engine phân tích**, và **tối ưu bằng cache AST** để không cold-compile mỗi lần.”

---

## A9. Script siêu ngắn (~90s) — nếu bị cắt giờ

> “Parser nhận source + compile_commands trên VOL. Gateway chỉ route theo project_id. Runtime quyết cold hay warm, có thể dùng PCH, rồi gọi clang_parser. Cold tạo file .ast từ source; warm dùng lại .ast. Nạp AST, trích nodes, deps, macros, diags, CFG ra JSON. Cache local; backup S3; JSON lớn trả link, nhỏ trả thẳng. Java consumer planned nhận JSON dựng cây semantic.”

---

## A10. Bảng 7 bước (nhìn slide)

| # | Bước | Việc |
|---|------|------|
| ① | Input | Lấy source + cấu hình compile của project |
| ② | Gateway | Nhận request, chọn đúng Runtime theo project |
| ③ | Runtime | Quyết cold/warm, chuẩn bị PCH, gọi parser |
| ④ | Phân tích | Cold tạo `.ast` / Warm reuse → nạp AST → trích thông tin |
| ⑤ | Cache local | Giữ `.ast` + JSON trên máy Runtime |
| ⑥ | ART | Backup `.ast`; JSON quá lớn đẩy S3 |
| ⑦ | Output | Trả JSON hoặc link S3; Java (sau này) dựng cây semantic |

---

# Script B — Chi tiết ①–⑰ + gọi Clang + output chuẩn

**Slide:** flowchart L0→L4 (17 bước)  
**Khi dùng:** sau Script A, hoặc khi hỏi “Clang gọi ở đâu / output chuẩn là gì”

---

## B0. Mở đầu (~40s)

> “Ngoài sơ đồ tổng quan 7 bước, em trình bày **luồng chi tiết end-to-end**: từ request HTTP đến **ParseResponse chuẩn**, và **chỗ nào thực sự gọi Clang**.
>
> Nhìn slide:
> - **L0** input project
> - **L1** Gateway — **không** gọi Clang
> - **L2** Runtime: Python điều phối + **`clang_parser` C++**
> - **Local cache** và **L3 ART**
> - **L4** delivery + consumer planned
>
> Em đi theo số **① → ⑰**.”

**Câu định hướng:**

> “Chỉ vùng **⑧–⑪** mới ‘chạm’ Clang LibTooling. Các bước còn lại là HTTP, state, I/O, delivery.”

---

## B1. L0 Input (~30s)

*Chỉ SRC + compile_commands*

> “**L0 — VOL:** source `.cpp/.h` và **`compile_commands.json`**.
> File compile commands cho biết **flags biên dịch từng file**.
> Nét đứt **mount read** vào Runtime/`clang_parser` — Gateway **không** đọc để parse.”

---

## B2. L1 Gateway ①–④ (+ health) (~1 phút)

| Bước | Nói gì |
|------|--------|
| **①** | “Client **POST /parse** với JSON: `project_id`, `project_path`, tùy chọn `func`, `force_cold`…” |
| **②** | “**Sandbox:** path project phải nằm trong **VOL_ROOT** — tránh đọc lung tung ngoài volume.” |
| **③** | “**Route theo `project_id`:** registry + consistent hash (hoặc map cố định) → **URL Runtime**.” |
| **④** | “**Proxy HTTP:** forward nguyên body sang Runtime `:8000`.” |
| **HC** | “Health **live/ready** theo dõi runtime; unhealthy thì không route vào.” |

**Chốt L1:**

> “Gateway = nhận → kiểm path → chọn worker → forward. **Không** spawn Clang, **không** tạo `.ast`.”

---

## B3. L2 Runtime ⑤–⑦ (Python, chưa LibTooling) (~1 phút)

| Bước | Nói gì |
|------|--------|
| **⑤** | “**Warm/Cold Manager** cập nhật state: `COLD_BOOTING`, `WARM_READY`, `STALE`, `FAILED`. Có **`force_cold`** thì ép đi cold.” |
| **⑥** | “**PCH optional:** nếu bật, gọi **`clang++`** build hoặc reuse **`vendor.pch`** — precompile header, **giảm cost cold**. Đây là **CLI compiler**, khác pha LibTooling extract.” |
| **⑦** | “**Spawn `clang_parser`:** Python `subprocess` với argv: `-cache-dir`, `-pch-file` nếu có, list source, và compile DB / flags. **Từ đây** process C++ mới chạy pipeline AST.” |

**Chốt ⑤–⑦:**

> “Runtime **điều phối + gọi binary**. Việc ‘hiểu C++’ nằm trong **`clang_parser`**.”

---

## B4. ⑧–⑪ Gọi Clang (trọng tâm) (~2–2.5 phút) ⭐

*Chỉ subgraph “clang_parser C++ LibTooling”*

### Mở vùng này

> “Đây là **nơi dùng Clang**. Công nghệ: **LibTooling** — nhúng frontend compiler vào tool, không phải user tự gọi API từ Python.”

### ⑧ COLD — tạo `.ast`

> “**Cold — bước ⑧:** khi chưa có cache AST hợp lệ (hoặc force cold).
>
> `clang_parser` chạy **ensure_ast_cache**:
> - Lấy flags từ **compile_commands** (và PCH nếu có),
> - Dùng **ClangTool** biên dịch source theo kiểu đặc biệt: **inject `-emit-ast -o file.ast`**, kèm **`-include-pch`** nếu có `vendor.pch`,
> - Frontend action emit → **ghi binary `.ast` (+ `.meta`)** xuống **local cache**.
>
> Ý nghĩa: **materialize AST ra disk** — lần sau không cần compile lại source.
> Đây là bước **nặng nhất** (preprocess + parse + sema + ghi file).”

### ⑨ WARM — reuse `.ast`

> “**Warm — bước ⑨:** đã có `*.ast` trên local cache.
> **Không** chạy `-emit-ast`, **không** biên dịch lại source.
> Chỉ **giữ path** file `.ast` để sang bước load.
> Tiết kiệm đúng phần cold vừa nói.”

### ⑩ LOAD — AST in-memory

> “**Load — bước ⑩:** dù cold vừa tạo hay warm reuse, pipeline đều **nạp `*.ast` vào RAM**.
> ClangTool load file AST → **ASTFrontendAction** → có **`ASTContext` + Translation Unit** — **AST in-memory**, cây đã resolve.
>
> Phân biệt:
> - **`.ast` trên disk** = cache bền,
> - **AST in-memory** = object để **walk ngay trong process**.”

### ⑪ EXTRACT — ra field JSON

> “**Extract — bước ⑪:** các visitor/plugin đi trên AST in-memory:
> - **Cursor** → hàm, class, typedef…
> - **Include** → phụ thuộc header
> - **Macro** → định nghĩa / chỗ expand
> - **Diag** → cảnh báo/lỗi
> - **CFG** (nếu request) → luồng điều khiển hàm
>
> Output bước này là **các field JSON**, chưa phải file giao client — merge thành envelope.”

### Tóm tắt “gọi Clang” (nói 1 hơi)

```text
⑥  clang++          → vendor.pch          (optional, CLI)
⑧  LibTooling cold  → -emit-ast → *.ast   (materialize)
⑨  (không Clang compile source)
⑩  LibTooling load  → ASTContext in RAM
⑪  Walk AST APIs    → JSON fields
```

> “**Hai nhịp Clang chính:** (1) **emit `.ast`** khi cold, (2) **load + walk AST** mỗi lần parse. PCH là nhịp phụ bằng `clang++`.”

---

## B5. ⑫ Cache local + ⑬⑭ ART (~45s)

| Bước | Nói gì |
|------|--------|
| **⑫** | “Ghi **`parse_result_{job}.json`** local, kèm metadata (version, project_id, warm_cold_state…) và thông tin **delivery**.” |
| **⑬** | “**Async backup `*.ast`** lên bucket **ast-snapshots** — durable; rebuild container có thể **restore**.” |
| **⑭** | “Nếu JSON **> ~5MB** → upload bucket **parse-results**, không nhồi full body HTTP.” |

> “Cache local = nóng, nhanh. ART = bền / tối ưu payload lớn.”

---

## B6. ⑮–⑰ Flow ra **output chuẩn** (~1.5 phút) ⭐

### ⑮ Delivery

> “**Delivery** chọn cách giao payload:
> - **≤ 5MB** → `delivery.mode = **inline**` — JSON nằm trong HTTP body,
> - **> 5MB** → upload S3 → `delivery.mode = **s3_uri**` — body mang URI, client/core tải sau.
>
> Không dùng webhook S3; **mọi thứ trả qua HTTP response** của parse.”

### ⑯ Gateway trả Client — ParseResponse envelope

> “Runtime trả về Gateway; Gateway trả **Client** gói **ParseResponse** chuẩn (schema cố định).
> Đó là **output chuẩn** của Parser Layer.”

**Cấu trúc envelope:**

```text
ParseResponse (output chuẩn)
├── metadata     — parser_version, schema_version, project_id,
│                  timestamp, duration_ms, warm_cold_state, …
├── delivery     — mode: inline | s3_uri
│                  size_bytes, uri (nếu s3), …
├── index        — tóm tắt files / functions (điều hướng nhanh)
└── results[]    — theo từng file:
                   functions, classes, includes, macros,
                   diagnostics, cfg… (tùy extractors)
```

> “**Chuẩn** = **hợp đồng JSON** (`schemas/parse_response.json`): ai consume cũng biết đọc `metadata` + `delivery` + `index` + `results`.
> Gateway có thể thêm `runtime_url`, `routed_by` — vẫn bọc quanh envelope đó.”

### ⑰ Java Consumer (Planned)

> “**Bước ⑰ planned:** Java core **deserialize** envelope (hoặc tải theo `s3_uri`) → dựng **cây semantic INode**.
> Parser **không** làm INode; parser **chốt** ở JSON/URI chuẩn.”

### Sơ đồ 1 dòng “ra output chuẩn”

```text
⑪ fields trên AST
  → ⑫ results JSON local
  → ⑮ chọn inline | s3_uri
  → ⑯ HTTP ParseResponse envelope  ← OUTPUT CHUẨN
  → ⑰ (sau) Java INode
```

---

## B7. Đi lại full flow 1 lần (~40s)

> “**Một request đầy đủ:**
> ①–④ vào Gateway, route đúng Runtime.
> ⑤–⑦ warm/cold, PCH, spawn `clang_parser`.
> ⑧ cold ghi `.ast` **hoặc** ⑨ warm reuse.
> ⑩ nạp AST, ⑪ extract, ⑫ ghi JSON.
> ⑬ backup `.ast`, ⑭ S3 nếu JSON lớn.
> ⑮–⑯ **ParseResponse chuẩn** về client; ⑰ Java sau này.
>
> Clang chỉ tập trung **⑧ emit, ⑩ load, ⑪ walk** — cộng ⑥ nếu có PCH.”

---

## B8. Bảng tra cứu nhanh

### Đâu gọi Clang?

| Bước | Cơ chế | Việc |
|------|--------|------|
| ⑥ | `clang++` subprocess | Build/reuse `vendor.pch` |
| ⑧ | LibTooling + `-emit-ast` | Source → `*.ast` |
| ⑨ | — | Không compile source |
| ⑩ | LibTooling load `.ast` | AST in-memory |
| ⑪ | Visitor / PP / Diag trên AST | Field JSON |
| Còn lại | HTTP / Python / S3 | Không LibTooling |

### Output chuẩn là gì?

| Không phải output chuẩn | Là output chuẩn |
|-------------------------|-----------------|
| File `.ast` thô (cache nội bộ) | **ParseResponse JSON** (envelope) |
| Log stderr | `metadata` + `delivery` + `index` + `results` |
| INode Java (planned) | `delivery.mode` = `inline` \| `s3_uri` |

### Cold vs Warm trong số bước

```text
Cold:  ⑤→⑥→⑦→⑧→⑩→⑪→⑫→…→⑯
Warm:  ⑤→⑥?→⑦→⑨→⑩→⑪→⑫→…→⑯
              (skip ⑧)
```

Cả hai đều qua **⑩⑪⑫** rồi delivery.

---

## B9. Script siêu ngắn vùng Clang + output (~1 phút)

> “Gateway ①–④ không đụng Clang. Runtime ⑤–⑦ điều phối và spawn `clang_parser`.
> **Cold ⑧** Clang emit file `.ast`; **warm ⑨** dùng lại `.ast`.
> **⑩** load AST vào RAM; **⑪** walk lấy nodes, deps, macros, diags, CFG.
> **⑫** ghi JSON; **⑮** inline hoặc s3_uri; **⑯** trả **ParseResponse** — đó là **output chuẩn**. Java ⑰ planned.”

---

## B10. Thuật ngữ trên diagram chi tiết

| Thuật ngữ trên diagram | Nói miệng |
|------------------------|-----------|
| **ensure_ast_cache** | Hàm đảm bảo có file `.ast` (tạo nếu thiếu). |
| **`-emit-ast -o`** | Bảo Clang **xuất AST ra file** thay vì ra `.o`. |
| **`-include-pch`** | Compile kèm PCH header đã prebuild. |
| **parse_ast_files** | Load list `.ast` rồi chạy extract. |
| **ASTFrontendAction** | Chế độ frontend “có AST, giao cho consumer”. |
| **ASTContext** | Object AST in-memory để walk. |
| **LibTooling** | Framework viết tool trên Clang. |
| **subprocess + argv** | Runtime **chạy binary** với tham số dòng lệnh. |
| **ParseResponse envelope** | Gói JSON chuẩn 4 khối: metadata, delivery, index, results. |
| **inline / s3_uri** | Hai mode **giao** kết quả theo kích thước. |

---

## B11. Gợi ý nhịp trình bày Script B

1. **30s** overview L0–L4  
2. **1p** Gateway ①–④  
3. **1p** Runtime ⑤–⑦  
4. **2p** Clang ⑧–⑪ (chậm — điểm nhấn)  
5. **1p** cache + ART ⑫–⑭  
6. **1.5p** output chuẩn ⑮–⑯ (+ ⑰ planned)  
7. **30s** tóm full path  

**Slide phụ nên có:** 1 JSON envelope rút gọn (`metadata` + `delivery` + 1 function trong `results`).

---

## B12. Câu kết Script B

> “Flow chi tiết cho thấy **tách lớp rõ**: Gateway route, Runtime điều phối, **`clang_parser` emit/load/walk AST**, rồi **đóng gói ParseResponse chuẩn** để core/Java tiêu thụ — cache `.ast` và S3 chỉ là tối ưu tốc độ và payload, không thay hợp đồng JSON.”

---

# Bảng thuật ngữ (dùng chung)

| Thuật ngữ | Giải thích ngắn (nói miệng) |
|-----------|-----------------------------|
| **VOL** | Vùng chứa **source project** (NFS/EFS), mount vào parser để đọc. |
| **compile_commands.json** | “Bản đồ biên dịch”: file nào compile với **flags** nào. Parser cần để **hiểu code như lúc build**. |
| **Gateway** | Cổng HTTP: nhận request, **chọn Runtime**, không parse C++. |
| **project_id** | ID project; dùng **định tuyến** và **chia cache**. |
| **Runtime** | Worker/daemon theo project: warm/cold, cache, gọi `clang_parser`. |
| **clang_parser** | Binary C++ **phân tích** code bằng Clang; ra AST cache + JSON. |
| **Warm / Cold** | **Cold** = tạo `.ast` từ source (chậm). **Warm** = dùng lại `.ast` (nhanh hơn). |
| **PCH** | Precompiled header — prebuild header hay dùng → **cold nhẹ hơn**. |
| **AST** | Abstract Syntax Tree — cây cấu trúc sau khi compiler “hiểu” code. |
| **`.ast` (file)** | File **binary** lưu AST đã phân tích; cache warm. |
| **AST in-memory** | AST **trong RAM** lúc trích xuất (khác file trên disk). |
| **Translation Unit (TU)** | Đơn vị dịch ≈ một file nguồn + header include. |
| **Trích xuất / Extract** | Duyệt AST lấy thông tin cần → JSON; không dump cả cây. |
| **nodes** | Thực thể: function, class, biến… |
| **deps / includes** | Quan hệ **include / phụ thuộc** header. |
| **macros** | Thông tin `#define` / chỗ expand. |
| **diags** | Warning/error compiler khi parse. |
| **CFG** | Control Flow Graph — đồ thị luồng điều khiển trong hàm. |
| **Cache local** | Thư mục Runtime giữ `.ast` + JSON job. |
| **ART** | Artifact storage — MinIO/S3 (hoặc local). |
| **inline** | JSON nhỏ **trong** HTTP response. |
| **s3_uri** | JSON lớn trên S3; response gửi **đường dẫn**. |
| **Parse result / envelope** | Gói JSON: metadata + index + results + delivery. |
| **Java Consumer** | Module Java (planned) nhận JSON → **cây INode**. |
| **INode** | Mô hình cây entity phía core. |
| **LibTooling** | Thư viện Clang để **viết tool** dựa trên compiler. |
| **Frontend (Clang)** | Phần compiler **hiểu C/C++ và dựng AST**. |
| **`-emit-ast`** | Flag Clang xuất AST ra file (tool **tự inject** khi cold). |

---

# Q&A dự phòng

| Câu hỏi | Trả lời gọn |
|---------|-------------|
| Gateway có dùng Clang không? | **Không** — chỉ nhận request và route. |
| Warm có bỏ hẳn phân tích không? | **Không** — bỏ **biên dịch lại source**; vẫn nạp `.ast` và trích JSON. |
| `.ast` khác JSON thế nào? | `.ast` = cache **cây phân tích**; JSON = **kết quả đã trích** cho hệ thống. |
| PCH bắt buộc không? | **Không** — tùy chọn, chủ yếu **tăng tốc cold**. |
| Vì sao cần compile_commands? | Để parse **đúng flags** như build; thiếu thì include/macro dễ sai. |
| Java nằm đâu trên flow? | **Cuối pipeline**, planned; parser giao JSON/URI. |
| Dùng Clang thế nào? | LibTooling trong `clang_parser`: cold emit `.ast`, load AST, walk ra JSON. Python không gọi Clang API. |
| Output chuẩn là gì? | **ParseResponse**: `metadata` + `delivery` + `index` + `results`. |
| `-emit-ast` có trên CLI không? | **Không** — inject bên trong cold path (`ensure_ast_cache`). |
| Macro/typedef resolve được không? | Clang Sema resolve khi dựng AST (cần flags đúng); extractor export subset ra JSON. |

---

# Phụ lục — sơ đồ Mermaid

## A. Tổng quan 7 bước

```mermaid
flowchart TD
    classDef external fill:#ECEFF1,stroke:#607D8B,stroke-width:2px
    classDef gateway fill:#E8EAF6,stroke:#3949AB,stroke-width:2px
    classDef runtime fill:#E3F2FD,stroke:#1E88E5,stroke-width:2px
    classDef cache fill:#FFF8E1,stroke:#FFB300,stroke-width:2px
    classDef s3 fill:#FFE0B2,stroke:#F57C00,stroke-width:2px
    classDef clang fill:#FFF3E0,stroke:#EF6C00,stroke-width:2px
    classDef planned fill:#FCE4EC,stroke:#E53935,stroke-width:2px,stroke-dasharray: 5 5

    subgraph VOL["① Input — Project Storage VOL"]
        SRC["Source code + compile_commands"]
    end
    class VOL external

    subgraph GW["② Gateway — nhận & định tuyến"]
        API["Nhận POST /parse"]
        ROUTE["Chọn Runtime theo project_id"]
    end
    class GW gateway

    subgraph RT["③ Runtime — điều phối parse"]
        WC["Warm / Cold\nđã có cache AST?"]
        PCH["PCH headers\n(tùy chọn, tăng tốc cold)"]
        PARSE["clang_parser\nphân tích C/C++"]
    end
    class RT runtime

    subgraph CORE["④ Phân tích AST"]
        COLD["Cold: biên dịch source\n→ tạo file .ast"]
        WARM["Warm: dùng lại .ast\nkhông biên dịch lại"]
        LOAD["Nạp AST vào bộ nhớ"]
        EXT["Trích xuất\nnodes · deps · macros · diags · CFG"]
    end
    class CORE clang

    subgraph CACHE["⑤ Cache local"]
        AST[".ast binary"]
        JSON["Parse result JSON"]
    end
    class CACHE cache

    subgraph ART["⑥ Lưu trữ bền ART S3"]
        S3A["Backup .ast"]
        S3J["JSON lớn (>5MB)"]
    end
    class ART external
    class S3A,S3J s3

    subgraph OUT["⑦ Trả kết quả"]
        DEL["JSON nhỏ: trả thẳng\nJSON lớn: trả link S3"]
        JAVA["Java Consumer\n→ cây semantic\n(Planned)"]
    end
    class JAVA planned

    SRC -.->|"mount đọc"| PARSE
    API --> ROUTE --> WC
    WC --> PCH --> PARSE
    PARSE --> COLD & WARM
    COLD --> AST
    WARM --> AST
    AST --> LOAD --> EXT --> JSON
    AST -.->|"async"| S3A
    JSON --> DEL
    JSON -->|"file lớn"| S3J --> DEL
    DEL --> API
    API --> JAVA
```

## B. Chi tiết ①–⑰

```mermaid
flowchart TD
    classDef external fill:#ECEFF1,stroke:#607D8B,stroke-width:2px
    classDef gateway fill:#E8EAF6,stroke:#3949AB,stroke-width:2px
    classDef runtime fill:#E3F2FD,stroke:#1E88E5,stroke-width:2px
    classDef clang fill:#FFF3E0,stroke:#EF6C00,stroke-width:2px
    classDef cache fill:#FFF8E1,stroke:#FFB300,stroke-width:2px
    classDef s3 fill:#FFE0B2,stroke:#F57C00,stroke-width:2px
    classDef planned fill:#FCE4EC,stroke:#E53935,stroke-width:2px,stroke-dasharray: 5 5

    subgraph L0["L0 — VOL Storage NFS/EFS"]
        SRC["Source .cpp/.h"]
        COMPDB["compile_commands.json"]
    end
    class L0 external

    subgraph L1["L1 — Parser Gateway :8080  |  không gọi Clang"]
        S1["① Nhận request POST /parse"]
        S2["② Sandbox path ∈ VOL_ROOT"]
        S3["③ Route project_id → Runtime URL"]
        S4["④ Proxy HTTP forward Runtime"]
        HC["Health check live/ready"]
    end
    class L1 gateway

    subgraph L2["L2 — Runtime :8000"]
        S5["⑤ Warm/Cold Manager"]
        S6["⑥ PCH optional clang++"]
        S7["⑦ Spawn clang_parser"]
        subgraph S8["⑧–⑪ clang_parser"]
            S8A["⑧ COLD: -emit-ast → *.ast"]:::clang
            S8B["⑨ WARM: reuse *.ast"]:::clang
            S9["⑩ LOAD: AST in-memory"]:::clang
            S10["⑪ EXTRACT → JSON fields"]:::clang
        end
        class S8 clang
        S11["⑫ Ghi parse_result JSON"]
    end
    class L2 runtime

    subgraph LC["Local /cache/{project_id}/"]
        AST["ast/*.ast"]
        PCHD["pch/vendor.pch"]
        PR["results/*.json"]
    end
    class LC cache

    subgraph L3["L3 — ART S3"]
        S12["⑬ Backup *.ast"]
        S13["⑭ JSON lớn >5MB"]
    end
    class L3 external
    class S12,S13 s3

    subgraph L4["L4 — Trả kết quả"]
        S14["⑮ Delivery inline | s3_uri"]
        S15["⑯ ParseResponse envelope"]
        S16["⑰ Java Consumer Planned"]
    end
    class S16 planned

    SRC & COMPDB -.-> S7
    SRC & COMPDB --> S8A
    S1 --> S2 --> S3 --> S4 --> S5
    HC -.-> S3
    S5 --> S6 --> S7
    S6 --> PCHD
    S7 --> S8A
    S7 -->|"warm"| AST
    S8A --> AST
    S8B --> AST
    AST --> S9 --> S10 --> S11 --> PR
    AST -.-> S12
    PR --> S14
    PR -->|"large"| S13 --> S14
    S14 --> S15 --> S16
```

---

## Checklist trước khi lên

- [ ] Thuộc **Script A** (7 bước + câu chốt cold/warm)
- [ ] Thuộc vùng **⑧–⑪** và **⑮–⑯** (Script B)
- [ ] Phân biệt **Gateway ≠ Clang**, **`.ast` ≠ JSON envelope**
- [ ] Nói được **output chuẩn** = ParseResponse 4 khối
- [ ] Slide phụ: JSON mẫu rút gọn (nếu demo)

---

*File hỗ trợ báo cáo Parser · sinh từ codebase `clang-setup`.*
