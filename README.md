# Hướng Dẫn Sử Dụng `compile_commands.json` Để Phân Tích Các Dự Án C++ Khác

Khi phân tích một dự án C++ thực tế (đặc biệt là các dự án lớn), trình phân tích cú pháp (Parser) cần biết chính xác các cờ biên dịch (compiler flags), đường dẫn include (`-I`), định nghĩa macro (`-D`), và chuẩn C++ sử dụng cho từng file `.cpp`. 

Tệp **`compile_commands.json`** (gọi là **Compilation Database**) chứa toàn bộ thông tin này cho từng file trong dự án. Tài liệu này hướng dẫn cách tạo và sử dụng nó để quét các dự án khác bằng công cụ `clang_parser` của bạn.

---

## 1. Cách Tạo `compile_commands.json` Từ Dự Án Mục Tiêu

Để quét dự án C++ của bạn hoặc của bên thứ ba, trước tiên bạn cần sinh ra file `compile_commands.json` tại thư mục gốc của dự án đó:

### Trường hợp 1: Dự án sử dụng CMake (Phổ biến nhất)
Khi cấu hình CMake cho dự án mục tiêu, bạn chỉ cần thêm cờ `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`:
```bash
cd /path/to/target-project
cmake -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
```
Sau khi chạy xong, file `compile_commands.json` sẽ xuất hiện trong thư mục `build/`.

### Trường hợp 2: Dự án sử dụng Make (Makefile) hoặc các build tool khác
Nếu dự án không dùng CMake, bạn có thể dùng công cụ **`bear`** (Build Ear) để ghi lại quá trình build:
```bash
cd /path/to/target-project
# Chạy câu lệnh build thông thường của dự án thông qua bear
bear -- make
```
File `compile_commands.json` sẽ tự động được sinh ra ở thư mục gốc của dự án.

---

## 2. Hướng Dẫn Chạy Parser Bằng Docker Compose (Khuyên Dùng)

Công cụ `entrypoint.sh` của bạn đã được lập trình sẵn để tự động tìm kiếm `compile_commands.json` tại thư mục gốc hoặc thư mục `build/` của dự án được quét.

### Bước 1: Cấu hình mount thư mục trong `.env`
Đảm bảo thư mục cha chứa các dự án cần quét của bạn đã được cấu hình trong file `.env`:
```ini
NFS_SERVER=192.168.1.100       # Địa chỉ NFS server
NFS_PATH=/exports/projects     # Thư mục gốc chứa các project trên NFS
```
*(Nếu chạy local không qua NFS, bạn có thể chỉnh sửa lại phần volumes trong `docker-compose.yml` để mount trực tiếp thư mục trên máy).*

### Bước 2: Chạy lệnh quét
Chỉ cần truyền đường dẫn của thư mục dự án bên trong container `/input/`:
```bash
docker compose run --rm parser /input/my_target_project -func=my_namespace::my_function
```

**Luồng xử lý tự động của hệ thống:**
1. Script `entrypoint.sh` sẽ quét và phát hiện file `compile_commands.json` tại `/input/my_target_project/compile_commands.json` hoặc `/input/my_target_project/build/compile_commands.json`.
2. Trình parser sẽ tự động sử dụng cờ `-p` để nạp toàn bộ cấu hình biên dịch chính xác của dự án đó và bắt đầu phân tích.
3. Kết quả CFG JSON sẽ xuất ra thư mục `./output/cfg/`.

### Cách chạy bằng lệnh Docker trực tiếp (không qua Docker Compose)

Nếu bạn không sử dụng Docker Compose mà muốn chạy bằng lệnh `docker run` truyền thống:

```bash
docker run --rm \
  -v /home/quang-tung/IdeaProjects/fmt:/home/quang-tung/IdeaProjects/fmt:ro \
  -v /home/quang-tung/IdeaProjects/clang-setup/output:/output \
  --user "$(id -u):$(id -g)" \
  clang-parser:runtime \
  /home/quang-tung/IdeaProjects/fmt \
  -func=fmt::file::dup2
```

> [!TIP]
> **Tại sao cần mount đường dẫn trùng khớp tuyệt đối?**
> * File `compile_commands.json` chứa các đường dẫn tuyệt đối đến file nguồn trên máy host (ví dụ `/home/quang-tung/IdeaProjects/fmt/...`).
> * Nếu bạn mount dự án vào một đường dẫn khác trong container (ví dụ `/input`), Clang Parser đọc `compile_commands.json` ra sẽ không tìm thấy file nguồn do đường dẫn bị lệch.
> * Vì vậy, việc **mount thư mục nguồn vào đúng đường dẫn tuyệt đối gốc** bên trong container (như `-v /home/quang-tung/IdeaProjects/fmt:/home/quang-tung/IdeaProjects/fmt:ro`) là kỹ thuật chuẩn xác nhất để đảm bảo Clang Parser phân tích thành công.

---

## 3. Hướng Dẫn Chạy Trực Tiếp Trên Máy Host (Không Qua Docker)

Nếu chạy trực tiếp file binary trên máy host, bạn sử dụng cờ `-p` để trỏ tới thư mục chứa file `compile_commands.json`:

### Cú pháp:
```bash
./build/clang_parser -p <thư_mục_chứa_compile_commands.json> -func=<tên_hàm> -cfg-out=./output/cfg <đường_dẫn_file_nguồn_muốn_quét>
```

### Ví dụ thực tế:
Giả sử bạn muốn phân tích file `src/main.cpp` của một dự án khác tên là `my-app` có file `compile_commands.json` nằm trong thư mục `build/`:
```bash
./build/clang_parser -p /path/to/my-app/build -func=App::run -cfg-out=./output/cfg /path/to/my-app/src/main.cpp
```

### Lưu ý quan trọng khi dùng cờ `-p`:
*   **Không dùng dấu `--` ở cuối lệnh**: Khi đã truyền `-p` để dùng Compilation Database, bạn **không** được chèn thêm các cờ compiler tùy biến sau dấu `--` ở cuối lệnh (như `-- -std=c++17...`), vì Clang sẽ ưu tiên đọc cờ biên dịch trực tiếp từ database.
*   **Đường dẫn tuyệt đối**: File `compile_commands.json` thường chứa các đường dẫn tuyệt đối đến mã nguồn lúc compile. Đảm bảo các file nguồn được quét có đường dẫn khớp chính xác với đường dẫn được ghi nhận bên trong file JSON đó.

## 4. Tự Động Quản Lý Cache AST (`.ast`) Bằng C++

Để tối ưu hóa hiệu năng tối đa khi quét các dự án lớn, `clang_parser` được tích hợp sẵn cơ chế **Tự động quản lý Cache AST bằng C++** mà không phụ thuộc vào bất kỳ script chạy ngoài nào:

### Cơ chế hoạt động tự động:
1.  **Kiểm tra tính hợp lệ**: Khi bạn chạy lệnh quét dự án, Parser C++ sẽ tự động tính mã băm MD5 cho đường dẫn tuyệt đối của từng file nguồn, kiểm tra file cache `.ast` tương ứng trong thư mục `./output/ast/`.
2.  **Tự động cập nhật (Incremental Build)**: 
    *   Nếu chưa có cache hoặc file nguồn đã bị thay đổi, Parser tự động biên dịch *in-process* file nguồn đó thành `.ast` để cập nhật cache.
    *   Nếu file bị lỗi biên dịch, Parser sẽ tạo file `.failed` tương ứng để ghi nhận lỗi, bỏ qua không compile lại ở các lần chạy sau để tránh tốn thời gian.
3.  **Tái sử dụng siêu tốc**: Lần chạy tiếp theo, Parser tự động nạp các cây AST nhị phân đã biên dịch từ thư mục cache mà không cần chạy lại Lexer, Preprocessor hay Semantic Analysis.

### Cách chạy thông thường (Tự động cache):
Bạn chỉ cần chạy lệnh quét dự án như bình thường, hệ thống sẽ tự động thực hiện cơ chế cache:
```bash
docker run --rm \
  -v /home/quang-tung/IdeaProjects/fmt:/home/quang-tung/IdeaProjects/fmt:ro \
  -v /home/quang-tung/IdeaProjects/clang-setup/output:/output \
  --user "$(id -u):$(id -g)" \
  clang-parser:runtime \
  /home/quang-tung/IdeaProjects/fmt \
  -func=fmt::file::dup2
```

### Mẹo chạy tối ưu tức thời (Chỉ quét 1 file AST mục tiêu):
Nếu bạn chỉ quan tâm đến CFG của một hàm cụ thể nằm trong một file nguồn (ví dụ: hàm `fmt::file::dup2` trong `os.cc`), thay vì truyền cả thư mục dự án, bạn có thể truyền thẳng file `.ast` mục tiêu đã được cache trong `./output/ast/`:

```bash
docker run --rm \
  -v /home/quang-tung/IdeaProjects/fmt:/home/quang-tung/IdeaProjects/fmt:ro \
  -v /home/quang-tung/IdeaProjects/clang-setup/output:/output \
  --user "$(id -u):$(id -g)" \
  --entrypoint /app/clang_parser \
  clang-parser:runtime \
  /output/ast/os_4c49c080f32d.ast \
  -func=fmt::file::dup2 \
  -cfg-out=/output/cfg \
  --
```
*   **Thời gian phản hồi**: **Chỉ khoảng ~1 giây** (bao gồm cả thời gian khởi chạy container Docker). Cực kỳ hữu ích khi chạy tích hợp vào IDE hoặc CI/CD!

