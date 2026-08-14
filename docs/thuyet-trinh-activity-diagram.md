# Kịch bản thuyết trình — Activity Diagram toàn bộ Parser Layer

**Tài liệu đi kèm:** `docs/activity-diagram-parser-layer.md`
**Đối tượng nghe:** người xem có thể chưa biết chi tiết code (giảng viên, đồng nghiệp ngoài team)
**Thời lượng gợi ý:** 6–8 phút (bản rút gọn 3 phút ở cuối)

---

## Mở đầu (30 giây)

> "Em xin trình bày **luồng hoạt động của toàn bộ Parser Layer** — từ lúc người dùng gửi một yêu cầu phân tích mã C/C++, cho đến khi nhận lại kết quả JSON.
> Toàn bộ hệ thống gồm **3 tầng** được tô 3 màu: màu **xanh dương nhạt** là *Parser Gateway*, màu **xanh nước biển** là *Parser Runtime*, và màu **cam** là phần lõi `clang_parser` viết bằng C++. Điểm mấu chốt để nhớ: **chỉ có phần màu cam là 'chạm' vào Clang** — còn lại chỉ là điều phối."

---

## Phần 1 — Gateway: cửa ngõ tiếp nhận yêu cầu (1 phút)

> "Chúng ta bắt đầu ở **đỉnh sơ đồ**.
> **Khách hàng gửi yêu cầu phân tích** — cho biết parse file nào, parse hàm nào, và muốn chạy đồng bộ hay bất đồng bộ.
> Yêu cầu đi qua **xác thực và giới hạn tần suất**, sau đó được **kiểm tra & chuẩn bị**: xác nhận project hợp lệ, tìm đường dẫn thật trên volume, kiểm tra danh sách file.
> Tiếp theo Gateway **định tuyến** yêu cầu đến đúng Runtime — dựa trên ánh xạ tường minh hoặc hàm băm theo `project_id`.
>
> Đến đây có một **rẽ nhánh quan trọng: đồng bộ hay bất đồng bộ?**
> - Nếu **bất đồng bộ**, Gateway nhận việc vào hàng đợi và trả về `202 Accepted` ngay — người dùng có thể bỏ đi, kết quả xử lý sau.
> - Nếu **đồng bộ**, Gateway **chuyển tiếp** yêu cầu xuống Runtime. Nếu Runtime không với tới được, Gateway đánh dấu nó 'không khỏe' và trả `503`; còn nếu ổn, nó chờ kết quả rồi trả về phía khách hàng."

---

## Phần 2 — Runtime: điều phối và đóng gói (2 phút)

> "Xuống lớp **Runtime** — đây là 'quản lý phân xưởng': chuẩn bị, gọi lõi parser, và đóng gói kết quả.
>
> Trước tiên Runtime **quét tìm các file C/C++** cần parse. Sau đó nó **đưa pipeline vào trạng thái 'đang parse'** — đây là nền tảng của cơ chế *warm/cold* mà em nhắc lúc nãy.
> Kế đến là câu hỏi: **có dùng precompiled header (PCH) không?** Nếu có, Runtime dựng sẵn một header biên dịch trước để tăng tốc; nếu không thì bỏ qua.
> Rồi Runtime **soạn lệnh chạy** cho `clang_parser`: chỉ rõ thư mục cache, thư mục xuất CFG/output, và nạp file `compile_commands`.
>
> Lệnh được **thực thi** trong một tiến trình con với giới hạn CPU/bộ nhớ và thời gian chờ — để một file lỗi không thể làm treo cả service.
>
> Sau khi lõi chạy xong, Runtime hỏi: **parse có thành công không?**
> - **Không** → ghi nhận lỗi và trả về kết quả kèm thông tin lỗi.
> - **Có** → Runtime **gom các kết quả** (symbols, CFG, diagnostics, includes, macros) lại thành một *JSON envelope* thống nhất.
>
> Giờ là quyết định **lưu trữ**: kết quả có to quá không?
> - **To** → tải lên kho lưu trữ (S3/MinIO), trả về đường dẫn.
> - **Nhỏ** → giữ nội tuyến trong phản hồi.
>
> Cuối cùng, nếu mọi thứ ổn, Runtime **sao lưu các snapshot AST** lên kho (bất đồng bộ), **đánh dấu pipeline đã 'ấm'/sẵn sàng** — lần sau khỏi phải biên dịch lại — và **trả kết quả cuối cùng** cho Gateway."

---

## Phần 3 — Lõi clang_parser (C++): nơi duy nhất dùng Clang (2–3 phút)

> "Đây là phần thú vị nhất — **màu cam**. Nhớ lại: mọi thứ phía trên chỉ điều phối; **chỗ này mới thực sự gọi Clang**.
>
> Runtime bắn tiến trình `clang_parser`; chương trình **khởi động** và nạp các tùy chọn. Sau đó `CompilationService` **điều khiển pipeline cho từng file**.
> Với mỗi file, nó **giải ra lệnh biên dịch thật** từ `compile_commands` (hoặc cờ CLI) — để parse đúng ngữ cảnh build.
>
> Kế đến, một câu hỏi **quyết định hiệu năng**: *có sẵn cache AST dùng lại được không?*
> - **Có (warm)** → lấy thẳng file `.ast` đã serialized, khỏi biên dịch.
> - **Không (cold)** → kiểm tra thêm hai trường hợp lỗi: *đã từng thất bại cùng lệnh chưa?* và *có phải file stub tự sinh không?* — cả hai đều được **ghi lỗi và bỏ qua**. Còn không, nó **biên dịch source → file AST** và lưu vào cache.
>
> Sau khi có danh sách file `.ast`, `clang_parser` **nạp chúng**, **dựng lại AST context** (Translation Unit), rồi **trích xuất ngữ nghĩa theo từng nhóm**: thực thể/hàm, includes, macros, diagnostic.
> Kết quả từng file được **tích lũy** lại.
>
> Cuối cùng hỏi **chọn chế độ xuất**:
> - **Một file / một nhóm** → ghi `symbols.json`, `cfg.json`, `diagnostics.json`... rồi in một dòng *tóm tắt trạng thái* ra stdout (đây là chế độ Runtime dùng trong sản xuất).
> - **Một envelope duy nhất** → in luôn `metadata + index + results` ra stdout (chế độ tương thích/test).
>
> Kết quả đó chính là thứ Runtime đọc lại để đóng gói và trả về cho khách hàng — **vòng luẩn quẩn khép lại.**"

---

## Kết luận (30 giây)

> "Tóm lại, toàn bộ luồng là:
> **Khách → Gateway (nhận, định tuyến) → Runtime (điều phối, đóng gói, lưu trữ) → clang_parser (biên dịch + trích AST).**
> Ba điểm em muốn nhấn mạnh:
> 1. **Logic Clang tập trung ở một chỗ duy nhất** — phần C++, dễ bảo trì và kiểm soát.
> 2. **Cơ chế cache AST (warm/cold)** giúp lần parse sau không phải biên dịch lại từ đầu.
> 3. **Thiết kế tách tầng** làm mỗi phần có một trách nhiệm rõ ràng, độc lập nhau."

---

## Bản rút gọn 3 phút (chỉ khi cần)

> "**Toàn bộ Parser Layer chỉ là một đường ống 3 tầng:**
> 1. **Gateway** nhận yêu cầu, kiểm tra quyền, định tuyến đúng Runtime (đồng bộ hay bất đồng bộ).
> 2. **Runtime** tìm file nguồn, dựng PCH nếu cần, gọi `clang_parser`, gom kết quả thành JSON, gửi lên kho nếu to, và đánh dấu pipeline 'ấm'.
> 3. **clang_parser (C++)** là nơi duy nhất gọi Clang: nếu chưa có cache thì biên dịch source thành `.ast`, rồi nạp AST và trích ra symbols, CFG, includes, macros, diagnostics.
>
> Kết quả quay ngược lại Runtime → Gateway → khách hàng. Điểm nhấn: **cache AST giúp tái sử dụng; chỉ C++ 'chạm' Clang.**"
