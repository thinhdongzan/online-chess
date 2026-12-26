# Cờ vua trực tuyến — Bài tập lớn IT4062

Ứng dụng cho phép hai người chơi cờ vua qua mạng, đồng thời hỗ trợ nhiều người kết nối và nhiều trận diễn ra song song. Server viết bằng C quản lý trạng thái chính, kiểm tra nước đi và quyết định kết quả. Người chơi có thể tham gia qua **giao diện dòng lệnh (`bin/client`)** hoặc **giao diện Web (`web/`)** kết nối trực tiếp tới cùng một server TCP.

## Thành viên nhóm

| STT | Họ và tên | MSSV | GitHub |
| --- | --- | --- | --- |
| 1 | Nguyễn Đức Mạnh | 20235775 | [ManhNguyen213](https://github.com/ManhNguyen213) |
| 2 | Đồng Văn Thịnh | 20235840 | [thinhdongzan](https://github.com/thinhdongzan) |

## 1. Chuẩn bị và biên dịch

Chạy các lệnh shell từ thư mục chứa `Makefile`. Dự án dùng socket POSIX, trình biên dịch C hỗ trợ GNU11 (GCC hoặc Clang), Make và thư viện phát triển SQLite 3. Bộ kiểm thử Unity đã có trong `tests/unity/`.

**Ubuntu/Debian**

```bash
sudo apt update
sudo apt install build-essential libsqlite3-dev bash lcov
```

**macOS** — Nếu chưa có bộ công cụ dòng lệnh của Xcode, chạy `xcode-select --install`.

```bash
make
```

Lệnh trên tạo `bin/server` và `bin/client`. Có thể dùng `make server` hoặc `make client` để biên dịch riêng. Dùng `make clean` để xóa `bin/`, `build/` và các báo cáo coverage trước khi biên dịch lại.

## 2. Chạy server và chơi thử

**Terminal 1** — Khởi động server và giữ terminal này mở.

```bash
./bin/server 8080 chess.db
```

Cú pháp là `./bin/server [port] [db_path]`. Server mặc định lắng nghe trên `0.0.0.0:8080` và dùng `chess.db` để lưu tài khoản, điểm, lịch sử và log trận. Nhấn `Ctrl+C` để dừng.

**Terminal 2** — Khởi động client A.

```bash
./bin/client 127.0.0.1 8080 logs_a
```

**Terminal 3** — Khởi động client B.

```bash
./bin/client 127.0.0.1 8080 logs_b
```

Cú pháp là `./bin/client [server_ip] [port] [log_dir]`. Giá trị mặc định lần lượt là `127.0.0.1`, `8080` và `logs`. Nếu chơi qua mạng LAN, thay `127.0.0.1` bằng địa chỉ IPv4 của máy chạy server. Dùng thư mục log riêng khi chạy hai client trên cùng máy.

### Thử một ván cờ

Nhập từng lệnh tại dấu nhắc `>` của client và chờ phản hồi trước khi chuyển bước. Bỏ qua bước đăng ký nếu tài khoản đã tồn tại. Thay các giá trị trong dấu `< >` bằng ID thực tế, bỏ cả hai dấu ngoặc.

| Bước | Client A (Trắng) | Client B (Đen) |
| --- | --- | --- |
| 1 | `register alice pass1234` | `register bob pass1234` |
| 2 | `login alice pass1234` | `login bob pass1234` |
| 3 | `list` để tìm ID của Bob | |
| 4 | `challenge <user_id_cua_bob>` | Chờ thông báo mời đấu |
| 5 | Chờ trận bắt đầu | `accept <challenge_id>` |
| 6 | `move f2 f3` | `move e7 e5` sau lượt Trắng |
| 7 | `move g2 g4` | `move d8 h4` sau lượt Trắng |

Đen chiếu hết và được cộng 3 điểm, Trắng bị trừ 3 điểm. Hai client tự nhận log. Dùng `history` để xem lịch sử, `log <match_id>` để tải lại log, `help` để xem danh sách lệnh và `quit` để thoát. Chỉ có thể thách đấu người đang rảnh và chênh lệch tối đa 10 hạng.

## 3. Chạy giao diện Web (Web UI)

Ngoài client dòng lệnh, dự án bổ sung giao diện Web (`web/`) sử dụng HTML/CSS/JavaScript thuần kết hợp cầu nối **WebSocket ↔ TCP (`web/bridge.js`)** viết bằng **Node.js thuần** (không cần `npm install`).

**Yêu cầu:** Máy đã cài `Node.js` (khuyên dùng v18+).

**Terminal 1** — Khởi động C server (như mục 2).

```bash
./bin/server 8080 chess.db
```

**Terminal 2** — Khởi động cầu nối WebSocket–TCP và máy chủ web tĩnh.

```bash
node web/bridge.js 3000 127.0.0.1 8080
```

Cú pháp là `node web/bridge.js [web_port] [tcp_host] [tcp_port] [--quiet]`. Giá trị mặc định lần lượt là `3000`, `127.0.0.1` và `8080`. Cầu nối sẽ in log giao tiếp thời gian thực giữa trình duyệt và C server (tự động ẩn mật khẩu); thêm cờ `--quiet` nếu muốn tắt log.

**Trình duyệt** — Mở [http://localhost:3000](http://localhost:3000) (có thể mở 2 tab để tự đấu thử, hoặc đấu trực tiếp giữa 1 tab Web và 1 cửa sổ `./bin/client` trên cùng server).

**Tính năng chính trên Web UI:**
- Đăng ký, đăng nhập và quản lý phiên; tự báo lỗi từ server.
- Sảnh chờ trực tuyến, thách đấu trong phạm vi chênh lệch tối đa 10 hạng, đếm ngược lời mời 60 giây.
- Bàn cờ SVG hỗ trợ cả **click chọn ô** và **kéo thả (drag & drop)**, tự xoay theo màu quân, hộp chọn quân phong cấp và cảnh báo chiếu Vua.
- Xem lịch sử trận đấu, xem trực tiếp hoặc tải biên bản `match_<id>.txt`.
- Hỗ trợ chuyển đổi giao diện **Tối / Sáng** (lưu tự động trên trình duyệt).

## 4. Unit test

```bash
make test
```

Make biên dịch và chạy lần lượt các bộ kiểm thử `tests/unit/test_*.c`. Các bài kiểm thử mạng tự tạo server cục bộ nên môi trường chạy phải cho phép mở socket. Kiểm tra từng bộ có `0 Failures` và kết thúc bằng `OK`. Để chạy riêng bộ kiểm thử luật cờ, dùng hai lệnh sau.

```bash
make bin/test_chess
./bin/test_chess
```

## 5. Đo độ bao phủ mã nguồn

```bash
make coverage
```

[Script coverage](tests/scripts/run_coverage.sh) dùng Bash và `gcov` tương thích với trình biên dịch. Script biên dịch lại các mô-đun với `--coverage -O0`, chạy unit test và in tỷ lệ dòng đã thực thi cho từng mô-đun. Hai tệp `main.c` và công cụ sinh tải nằm ngoài phạm vi đo.

- Xem dòng `OVERALL` và kết luận `PASS` hoặc `FAIL`. Ngưỡng mặc định là **90%**. Để thử ngưỡng khác, dùng `COVERAGE_THRESHOLD=95 make coverage`.
- Dữ liệu đo nằm trong `build/cov/`. Nếu có `lcov` và `genhtml` và bước tạo báo cáo thành công, mở `coverage_html/index.html` bằng trình duyệt. Mỗi lần chạy sẽ thay thế báo cáo cũ.

## 6. Kiểm thử tải

**Dùng cơ sở dữ liệu riêng.** Mỗi lần chạy tạo thêm tài khoản bot và có thể ghi kết quả trận. Ví dụ dưới đây dùng cổng 9090 để tách khỏi server chơi thử.

**Terminal 1** — Biên dịch và khởi động server kiểm thử.

```bash
make server load-test
./bin/server 9090 load_test.db
```

**Terminal 2** — Chạy lần lượt các kịch bản bên dưới. `make load-test` chỉ biên dịch công cụ. Các lệnh `./bin/load_test` mới tạo tải TCP.

### C1 — Kết nối đồng thời và danh sách người chơi

```bash
./bin/load_test 127.0.0.1 9090 100 10
./bin/load_test 127.0.0.1 9090 500 10
```

Hai đối số cuối là số client và số vòng gửi `LIST_READY`. Ví dụ đầu tiên yêu cầu 1.000 phản hồi sau khi đăng ký và đăng nhập. Xem số client hoàn thành, tỷ lệ thành công, thông lượng (msg/s) và độ trễ (ms). Nếu gặp lỗi `Too many open files`, kiểm tra `ulimit -n` ở cả hai terminal. Server cũng giới hạn descriptor theo `FD_SETSIZE` của `select()`.

### C2 — Nhiều trận song song

```bash
./bin/load_test matches 127.0.0.1 9090 50 load_test.db
./bin/load_test matches 127.0.0.1 9090 100 load_test.db
./bin/load_test matches 127.0.0.1 9090 200 load_test.db
```

Mỗi cặp gồm hai bot chơi ván chiếu hết ở mục 2. Kiểm tra `C2 PASS`, số nước mỗi giây (moves/s), độ trễ trung bình, p95, p99, số log nhận đủ và `delta_score=0`.

### C3 — Gửi phân mảnh, đọc chậm và ngắt kết nối

```bash
./bin/load_test torture 127.0.0.1 9090 50 load_test.db
```

Với 50 cặp bình thường và 2 cặp gây nhiễu, công cụ mở 104 kết nối. Một bot gửi nước cuối từng byte. Ở bàn còn lại, Trắng ngắt kết nối bằng TCP RST và Đen tạm dừng đọc log. Kết quả mong đợi gồm `RST=BLACK_WIN/DISCONNECT`, `log_complete=1`, `normal_logs_before_final_byte=100/100` và `C3 PASS`.

C2 và C3 nhận từ 1 đến 200 cặp thường. Đối số cuối tùy chọn là đường dẫn tới **đúng tệp SQLite mà server đang dùng** để kiểm tra điểm từng bot và tổng điểm trước, sau khi đấu. Nếu chạy công cụ trên máy khác không truy cập được tệp này, bỏ đối số đó để chỉ kiểm tra qua giao thức.

Cả ba kịch bản trả mã thoát `0` khi đạt yêu cầu. Khi có lỗi, xem các bộ đếm `local`, `transport`, `timeout`, `protocol` và `rejected` ở cuối báo cáo.

## Tài liệu

- [Yêu cầu và phạm vi](docs/requirements.md)
- [Thiết kế kỹ thuật và giao thức TCP](docs/technical-design.md)
- [Kế hoạch triển khai](docs/implementation-plan.md)
- [Kế hoạch kiểm thử](docs/testing-plan.md)
- [Báo cáo kết quả kiểm thử](docs/test-report.md)
