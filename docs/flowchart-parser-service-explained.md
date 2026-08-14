# Flowchart — Parser Service (thuyết minh)

> Tài liệu thuyết minh cho *flowchart Parser Service* (lõi `clang_parser` dùng **Clang LibTooling**).
> Nguồn code: `src/*.cpp` (C++ `clang_parser`).

---

## 1. Diagram gốc

```mermaid
flowchart TD
    %% Define Nodes
    OtherService(("Other Service"))
    Storage(("Storage"))

    subgraph ParserService ["Parser Service"]
        direction TB
        START(("START"))

        N0["Nhận tên hàm mục tiêu<br/>(-func / target_function)"]
        N1["Tìm các sourcecode<br/>file C/C++ để parse"]
        N2["Gọi đến<br/>Clang LibTooling<br/>parser"]
        N3["Giải lệnh biên dịch<br/>theo từng file qua<br/>compile_commands"]

        D1{"Có tái sử dụng<br/>AST Cache?"}

        N4["Biên dịch source<br/>thành AST với cờ<br/>--emit-ast"]
        N5["Nạp AST"]

        N6["Đi duyệt trên cây AST<br/>duyệt hàm, class, enum,<br/>kiểu dữ liệu đã lộ kiểu<br/>..."]
        N7["Duyệt cây AST để tạo CFG"]
        N8["Thu thập các các include<br/>và macro type"]

        D2{"Hàm này khớp<br/>target_function /<br/>-cfg-all ?"}
        NO_CFG["Bỏ CFG cho hàm này<br/>(vẫn giữ entities)"]

        RESULT[/"Kết quả pha<br/>Phân tích mã nguồn"/]
        END(("End"))
    end

    %% Define Connections
    OtherService -->|"Gửi request (kèm<br/>tên hàm mục tiêu)"| N0
    OtherService -->|Gửi request đến<br/>Parser Service| N1
    Storage -.- N1

    START --> N1
    N0 -.->|"target_function<br/>(chỉ dùng để lọc CFG)"| D2

    N1 -->|Danh sách file<br/>mã nguồn cần parse| N2
    N2 -->|Tiến trình Clang<br/>được khởi động| N3
    N3 -->|Lệnh biên dịch| D1

    D1 -->|Có| N5
    D1 -->|Không| N4

    N4 -->|AST đã tạo| N5
    N4 -->|Tiền xử lý<br/>mã nguồn| N8

    N5 -->|AST theo từng<br/>Translation Unit| N6
    N5 -->|AST theo từng<br/>Translation Unit| D2

    D2 -->|Có| N7
    D2 -->|Không| NO_CFG

    N6 -->|AST dạng JSON<br/>Kiểu dữ liệu theo từng hàm| RESULT
    N7 -->|Control Flow Graph| RESULT
    N8 -->|Include/macro| RESULT
    NO_CFG --> RESULT

    RESULT --> END
```
---

## 2. Bảng thuyết minh chi tiết (Method | Description | Input | Output)

| Method | Description | Input | Output |
|---|---|---|---|
| **START** | Khởi đầu pipeline — nhận yêu cầu phân tích và bắt đầu xử lý mã nguồn. | Yêu cầu parse từ **Other Service** (project/file cần parse). | Kích hoạt bước nhận target function (**N0**) và tìm file (**N1**). |
| **N0 / `Nhận target function`** | Tiếp nhận **tên hàm mục tiêu** (`-func`) từ yêu cầu parse; dùng làm bộ lọc CFG. **Không** ảnh hưởng đến việc tìm file (N1). | Yêu cầu parse (kèm `func` - tùy chọn). | `target_function` trong context → dùng ở **D2**. |
| **N1 / `Tìm file source`** | Quét và chọn ra danh sách **file C/C++** cần phân tích (truy vấn nguồn từ **Storage**/volume). | Danh sách project/file mục tiêu; cây thư mục mã nguồn (từ **Storage**). | **Danh sách đường dẫn file C/C++** cần parse. |
| **N2 / `Gọi Clang parser`** | Khởi động tiến trình **Clang LibTooling parser** để phân tích các file đã chọn. | Danh sách file mã nguồn đã lọc (từ **N1**). | Tiến trình Clang được khởi động, sẵn sàng xử lý từng file. |
| **N3 / `Giải lệnh biên dịch`** | Giải ra **lệnh biên dịch thật** cho từng file từ `compile_commands` (đúng ngữ cảnh build). | Tiến trình Clang + file source. | **Lệnh biên dịch** (flags, include paths) tương ứng từng file. |
| **D1 / `AST Cache?`** | Quyết định **nhánh rẽ**: tái sử dụng **AST cache** hay phải biên dịch lại từ đầu (cơ chế **warm/cold**). | Lệnh biên dịch của file. | → **Có** → **N5** (nạp AST cache); **Không** → **N4** (biên dịch). |
| **N4 / `Biên dịch → AST`** | **Biên dịch** source thành AST bằng cờ `--emit-ast` khi cache miss (cold build). | Source + lệnh biên dịch (từ **D1** = Không). | **File AST** đã serialize; đồng thời sinh dữ liệu **tiền xử lý** (cho **N8**). |
| **N5 / `Nạp AST`** | **Nạp AST** vào bộ nhớ — lấy từ cache (warm) hoặc từ kết quả biên dịch cold. | File AST (từ **N4** hoặc từ cache qua **D1**). | **AST theo từng Translation Unit** sẵn sàng duyệt. |
| **N6 / `Duyệt cây AST (entities)`** | **Đi duyệt trên cây AST** để trích xuất **hàm, class, enum, kiểu dữ liệu đã lộ kiểu** (các thực thể + type). | AST của từng Translation Unit (từ **N5**). | **AST dạng JSON**: danh sách kiểu dữ liệu theo từng hàm. |
| **N7 / `Duyệt cây AST (CFG)`** | **Duyệt cây AST để dựng Control Flow Graph** — đổ về biểu diễn luồng điều khiển của hàm (chỉ chạy khi **D2** khớp). | AST của từng Translation Unit (từ **N5**) + động ý từ **D2**. | **Control Flow Graph (CFG)** của hàm được phân tích. |
| **D2 / `Khớp target_function?`** | Quyết định **nhánh rẽ** cho từng hàm: có khớp tên hàm mục tiêu (`-func`) hay đang bật `-cfg-all`? | Tên hàm (qualified name) + `target_function`/`cfg_all` trong context. | → **Có** → **N7** (dựng CFG); **Không** → **NO_CFG** (bỏ CFG cho hàm này). |
| **NO_CFG / `Bỏ CFG`** | Hàm không khớp mục tiêu thì **không dựng CFG** — nhưng **entities (N6) vẫn giữ nguyên**. | Kết quả **Không** từ **D2**. | Chỉ thiếu trường `cfg` cho hàm đó; vẫn gộp vào RESULT. |
| **N8 / `Thu include & macro`** | **Thu thập các include** và **macro type** trong giai đoạn tiền xử lý mã nguồn. | Dữ liệu tiền xử lý (từ **N4**). | Danh sách **include/macro** (cùng các type liên quan). |
| **RESULT / `Kết quả phân tích`** | Hợp nhất kết quả từ ba nhánh (entities, CFG, include/macro) thành **kết quả pha phân tích mã nguồn**. | JSON entities (**N6**), CFG (**N7**), include/macro (**N8**). | **Kết quả phân tích tổng hợp** (per-file result). |
| **END** | Kết thúc quá trình phân tích mã nguồn. | Kết quả phân tích hoàn chỉnh. | Sẵn sàng trả kết quả / đóng gói cho tầng trên (Runtime/Gateway). |
---

## 3. ⚠️ Khoảng trống trong sơ đồ: input "tên hàm mục tiêu" (`-func`)

Sơ đồ phiên bản **gốc** chưa thể hiện việc truyền tên hàm mục tiêu vào service — mục này ghi nhận khoảng trống đó và cách **đã bổ sung** (N0, D2, NO_CFG) như trong diagram ở mục 1. Trong code thật, tính năng này có, nhưng với một **sắc thái quan trọng**:

### 3.1. `-func` KHÔNG lọc việc parse hàm — nó chỉ lọc **CFG** (và full-AST)

- **`-func=<tên hàm>`** được nạp từ CLI vào `context.target_function`
  (`src/CLI.cpp`, được in trong metadata tại `src/main.cpp`).
- **`should_build_cfg_for(name)`** (`src/ParserContext.cpp`):
  > Nếu có `-func` → chỉ build CFG khi `qualified_name == target_function`.
  > Nếu không có `-func` → build CFG cho **tất cả** hàm (`cfg_all` mặc định `true`).

- **`build_cfg_json()`** (`src/CFGBuilder.cpp`) — ngay đầu hàm kiểm tra
  `should_build_cfg_for(...)`; **không khớp thì không dựng CFG** cho hàm đó.
- **`CursorExtractor`** (ứng với **N6**) — vẫn **trích xuất mọi hàm** (entities) bất kể có `-func` hay không. `-func` chỉ còn ảnh hưởng đến chế độ `-full-ast` (serialize body sâu).

### 3.2. Cách đã sửa trong diagram (mục 1)

Bổ sung input **tên hàm mục tiêu** và đặt **quyết định lọc** ngay trước bước CFG:

- Thêm node **N0** — nhận `-func`/`target_function` từ yêu cầu parse.
- Thêm decision **D2** — với mỗi hàm, kiểm tra khớp `target_function` hoặc `-cfg-all`:
  - **Có** → đi tới **N7** (dựng CFG).
  - **Không** → đi tới **NO_CFG** (bỏ CFG cho hàm này, vẫn giữ entities).

> ⚠️ **Lưu ý logic quan trọng:** `target_function` **KHÔNG** điều khiển việc tìm file source (N1).
> Trong code, `_collect_source_files()` (`parser_runtime/parser_runner.py`) quét toàn bộ C/C++
> (`.cpp/.cc/.c/.h/...`) theo project — không dùng `func`. Tên hàm chỉ được dùng ở giai đoạn
> **lọc CFG** (D2/N7). Vì vậy trong diagram, `N0` nối thẳng đến **D2** (nét đứt), không nối đến N1.

### 3.3. Thuyết minh cho `-func`

Các node `N0`, `D2`, `NO_CFG` đã được ghi trong **bảng thuyết minh chính (mục 2)**:
- **N0 / `Nhận target function`** — nhận tên hàm mục tiêu vào context.
- **D2 / `Khớp target_function?`** — lọc CFG theo `target_function`/`cfg_all`.
- **NO_CFG / `Bỏ CFG`** — hàm không khớp thì thiếu trường `cfg`, nhưng entities vẫn giữ.

---

## 4. Ghi chú thuyết trình

- **Other Service** chỉ *gửi request* và (qua **Storage**) cung cấp mã nguồn — không trực tiếp đụng vào Clang.
- **Storage** tham gia ở đầu pipeline: cung cấp **file mã nguồn** (cho **N1**) — trong thực tế cũng là nơi lưu **AST cache**.
- Điểm mấu chốt: **vòng lặp cache (D1–N4–N5)** — nếu có AST cache thì **khỏi biên dịch lại** (warm), chỉ biên dịch khi miss (cold).
- **N6** và **N7** cùng dùng AST nhưng khác mục đích: N6 trích **thực thể/kiểu dữ liệu**, N7 dựng **CFG** — tận dụng chung một AST đã nạp.
