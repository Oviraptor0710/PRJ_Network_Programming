# PRJ_Network_Programming

Project môn Thực hành Lập trình mạng (IT4062): ứng dụng đặt vé máy bay bằng C.

## Môi trường phát triển

Mã socket trong bài giảng dùng POSIX trên Ubuntu. Trên Windows, mở project trong Ubuntu qua WSL2:

```powershell
wsl -d Ubuntu
```

```sh
cd /mnt/d/PRJ_Network_Programming
bash scripts/check-env.sh
```

Các công cụ cần dùng: `gcc`, `make`, `gdb`, `pkg-config`, OpenSSL headers và SQLite headers. Công cụ dòng lệnh `sqlite3` không cần để biên dịch, nhưng cần để tạo database (`make db`). Nếu thiếu gói trong Ubuntu:

```sh
sudo apt update
sudo apt install build-essential gdb pkgconf libssl-dev libsqlite3-dev
sudo apt install sqlite3 curl   # cần cho make db và make integration
sudo apt install libgtk-3-dev   # cần cho client GTK
sudo apt install ibus-unikey ibus-gtk3   # để gõ tiếng Việt trong client GTK
```

Script kiểm tra sẽ trả mã lỗi khác 0 khi môi trường còn thiếu thành phần.

## Build và chạy

```bash
make db                  # tạo build/flight.db (schema + chuyến bay mẫu 60 ngày kể từ ngày mai)
make build/server        # server
make build/client        # client dòng lệnh
make build/client_gtk    # client GTK 3
make test                # test đơn vị: chạy hết rồi mới tổng kết test nào sai (chạy từ thư mục gốc)
make integration         # test tích hợp nhiều client, kèm bản ThreadSanitizer (cần sqlite3)
make coverage            # test đơn vị kèm độ phủ, xuất báo cáo vào build/unit_test/ (cần python3, gcc 14 trở lên)
make load                # test chịu tải: 64 đến 2000 client giả lập (cần python3, khoảng 5 phút)
```

`make load` tự chạy server trên database riêng trong `build/load_test/`, không đụng `build/flight.db` và không gửi email. Đổi tham số bằng `ARGS`:

```bash
make load ARGS="--clients 64,500 --duration 60"         # tự chọn mức và thời gian đo
make load ARGS="--clients 500 --journal delete"         # tắt WAL để so sánh
make load ARGS="--repeat 3"                             # mỗi mức đo 3 lần, lấy trung vị
make load ARGS="--scenario race --clients 64"           # mọi client cùng đặt một ghế
make load ARGS="--scenario recovery --clients 1000"      # thời gian phục hồi sau quá tải (khoảng 2,5 phút)
```

Mỗi lần chạy lưu hai file cùng tên trong `build/load_test/`: `result-<ngày>-<giờ>.md` là báo cáo như trên terminal, `.json` là số liệu đầy đủ từng giây. `make clean` xóa cả thư mục `build/`, nên hãy chép file cần giữ ra chỗ khác.

Báo cáo có dòng **Chờ khóa ghi SQLite**: thời gian mỗi giao dịch ghi phải đợi đến lượt, và số lần đợi quá 5 giây nên bị lỗi. Số liệu này chỉ được đo trong bản `build/server_load`, `build/server` không ghi.

Cách thiết kế test đơn vị, các giá trị biên và cách đo độ phủ: [docs/unit-test-plan.md](docs/unit-test-plan.md).

Các kịch bản đo chính thức và ngưỡng đạt: [docs/load-test-plan.md](docs/load-test-plan.md).

Kịch bản `recovery` chạy 200 client (đổi bằng `--base-clients`), tăng lên mức `--clients`, rồi giảm về 200. **Thời gian phục hồi** tính từ lúc giảm tải đến khi `BOOK`, `PAY` và IPN không lỗi và đủ nhanh trong 5 giây liền; "đủ nhanh" là 95% không quá 100 ms hoặc gấp đôi lúc bình thường, lấy số lớn hơn.

`make db` xóa `build/flight.db` rồi tạo lại, nên tài khoản và vé đã có sẽ mất. Chạy lại `make db` khi `db/schema.sql` thay đổi hoặc khi chuyến bay mẫu đã hết hạn (60 ngày).

Muốn có sẵn người dùng và lịch sử đặt vé để demo, tắt server rồi chạy `make demo-data` (cần python3). Lệnh này chỉ thêm, không xóa dữ liệu cũ; xem [docs/sample-data.md](docs/sample-data.md) mục 7.

Sao lưu database có sẵn tài khoản và vé demo (dùng `.backup` thay cho `cp`, vì dữ liệu mới có thể còn nằm trong file `-wal`):

```bash
sqlite3 build/flight.db ".backup build/flight-demo-backup.db"
```

Dữ liệu mẫu sinh từ `data/*.csv` bằng `make sample-data` (cần python3), xem [docs/sample-data.md](docs/sample-data.md).

Tạo file cấu hình (một lần), rồi chạy server:

```bash
cp -n .env.example .env
make run
```

`make run` build server, nạp `.env` rồi chạy ở cổng `SERVER_PORT` ghi trong đó. Chạy thẳng `./build/server 5500` thì `.env` không được đọc. Để server gửi email, điền `SMTP_USERNAME` và `SMTP_APP_PASSWORD` trong `.env` (viết liền mật khẩu ứng dụng, không có khoảng trắng).

Thanh toán cần `VNPAY_TMN_CODE`, `VNPAY_HASH_SECRET` và `VNPAY_RETURN_URL` trong `.env`; thiếu thì server vẫn chạy nhưng lệnh thanh toán báo lỗi 902. Kiểm tra cấu hình bằng `bash scripts/check-vnpay-config.sh`. Cổng `HTTP_PORT` (8080) nhận IPN và Return URL. Cách để VNPAY gọi được vào máy cá nhân: [docs/vnpay-readiness.md](docs/vnpay-readiness.md).

Mở terminal khác để chạy client:

```bash
./build/client                      # kết nối tới 100.105.66.120:5500; server ở máy khác: ./build/client <host> <cổng>
./build/client_gtk
```

## Đặt vé bằng client dòng lệnh

Gõ `help` để xem mọi lệnh. Ví dụ (thay ngày bay, mã chuyến bay và mã đơn theo kết quả nhận được):

```text
register
login
search HAN SGN 2026-12-26 - 1 ECONOMY PRICE -
seatmap 2 ECONOMY
book ECONOMY|demo@example.com|2||1|Nguyen Van A||001204000123||
pay 1
bookings
```

Dấu `-` là trường rỗng; `search` cần đủ cả dấu `-` cuối (không lọc hãng). `pay` in ra link VNPAY, mở bằng trình duyệt để trả tiền; trả xong thì vé hiện trong `bookings`.

## Đặt vé bằng client GTK

1. Đăng nhập hoặc đăng ký. Khi đăng ký, bấm **Gửi mã tới email** rồi nhập mã 6 chữ số nhận được. Quên mật khẩu thì bấm **Quên mật khẩu?** để nhận mã qua email. Cả hai cần server đã cấu hình SMTP. Server ở máy khác thì mở **Cài đặt kết nối** để nhập địa chỉ.
2. **Tìm chuyến bay**: chọn một chiều hoặc khứ hồi, sân bay, ngày bay. Bấm vào ô của một hãng để chỉ xem hãng đó.
3. Kiểm tra email và số điện thoại đã điền sẵn, nhập hành khách (ngày sinh gõ tay hoặc bấm biểu tượng lịch), thêm hoặc xóa khách nếu cần (tối đa 9 khách và không quá số ghế còn trống) và bấm chọn ghế; khứ hồi thì chọn ghế riêng cho chiều đi và chiều về.
4. Bấm thanh toán để mở trang VNPAY trong trình duyệt, hoặc để sau rồi bấm **Thanh toán** trong **Đơn của tôi** trước khi hết hạn giữ ghế.

Đây là VNPAY sandbox (môi trường thử), không trừ tiền thật. **Không quét mã QR bằng ứng dụng ngân hàng thật**: ngân hàng sẽ báo người bán chưa đăng ký. Chọn **Thẻ nội địa và tài khoản ngân hàng**, ngân hàng **NCB**, rồi nhập [thẻ thử của VNPAY](https://sandbox.vnpayment.vn/apis/vnpay-demo/): số thẻ `9704198526191432198`, tên `NGUYEN VAN A`, ngày phát hành `07/15`, mã OTP `123456`.

Giao diện chuyển từ mẫu AeroPulse (giấy phép MIT) sang GTK. Màu, cỡ chữ và ảnh nằm trong `client/gtk/assets/`, sửa xong thì build lại; nguồn ảnh và phông chữ ghi ở [CREDITS.md](client/gtk/assets/CREDITS.md).

Gõ tiếng Việt kiểu Telex ở ô họ tên hành khách và ô lý do đổi chuyến; client tự bật bộ gõ `ibus-unikey` (UniKey của Windows không gõ được vào cửa sổ Linux và còn chặn phím của bộ gõ này, nên hãy chuyển UniKey sang chế độ **E**). Các ô khác luôn gõ chữ không dấu.

Mất kết nối thì client tự nối lại và giữ nguyên nội dung đang nhập. Server khởi động lại thì phải đăng nhập lại, vì server chỉ giữ phiên trong bộ nhớ.

## Tài khoản quản trị

Tài khoản này dùng được mục **Điều hành bay** (hoãn, đổi lịch, hủy chuyến). Đăng ký tài khoản trước, chạy lệnh sau rồi đăng nhập lại:

```bash
sqlite3 build/flight.db "UPDATE users SET is_admin = 1 WHERE username = 'ten'"
```
