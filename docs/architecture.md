# Kiến trúc phần mềm

Tài liệu này mô tả cách tổ chức mã nguồn của server (và phần dùng chung với client). Mô hình đồng thời (luồng, khóa) nằm ở mục 2 của [project-plan.md](project-plan.md); quy tắc nghiệp vụ ở [business-rules.md](business-rules.md); cơ sở dữ liệu ở [database.md](database.md). Sơ đồ thành phần: [diagrams/components.drawio](diagrams/components.drawio).

## 1. Kiểu kiến trúc

**Modular monolith (nguyên khối chia module).** Server là một chương trình C duy nhất, bên trong chia thành các module độc lập. Lý do: hai người, hai tuần, một máy; tách thành nhiều dịch vụ sẽ tốn công triển khai và liên lạc mà không có lợi ích.

Có hai loại module:

| Loại | Thư mục | Vai trò |
|---|---|---|
| **Module nền tảng** | `core/` | Hạ tầng mọi tính năng đều cần, không chứa luật nghiệp vụ |
| **Module tính năng** | `modules/<tên>/` | Một tính năng trọn vẹn: nhận lệnh, nghiệp vụ, truy vấn dữ liệu |

Mỗi module tính năng tự chia ba lớp bên trong (module chứa nhiều tầng, không phải tầng chứa nhiều module):

```
handler  →  service  →  repo
(giao thức)  (nghiệp vụ)  (dữ liệu / SQL)
```

## 2. Cấu trúc thư mục

```
server/
  core/
    net.c        socket, luồng accept, mỗi client một luồng, bộ đệm ghép bản tin, conn_send()
    http.c       luồng accept HTTP, bảng route (/vnpay/ipn, /vnpay/return)
    scheduler.c  luồng nền 1 giây/lần, chạy các công việc do module đăng ký
    log.c        ghi bản tin gửi/nhận, che mật khẩu và token (bảng che ở protocol.md mục 11)
    db.c         connection mỗi luồng, transaction, busy_timeout
    crypto.c     HMAC (chữ ký VNPAY), PBKDF2 (mật khẩu), số ngẫu nhiên
    config.c     cổng, đường dẫn database, secret đọc từ biến môi trường (nạp từ file ngoài Git); hiện mới có config_hold_seconds()
  modules/
    auth/        users
    flight/      airlines, airports, flights, flight_fares, flight_events, seats
    booking/     bookings, passengers, orders, order_items, tickets
    payment/     payments, refunds, adapter VNPAY
    notify/      notifications, bảng client online, PUSH|
    mailer/      email_outbox, gửi SMTP, nội dung vé điện tử
  client.c       handle_client: vòng recv → framer → codec_split → dispatch_command cho một kết nối
  dispatch.c     chọn hàm xử lý theo tên lệnh bằng chuỗi if/else (xem mục 5);
                 nằm ngoài core/ vì phải #include handler của các module
  main.c         khởi động core, gọi hàm đăng ký của từng module
common/          dùng chung server và client (decisions.md ADR-002)
  status          status_t, mã lỗi trùng mã giao thức
  size_limits     kích thước buffer
  str             chép chuỗi an toàn, đổi chuỗi sang số
  codec           thoát ký tự, tách trường theo protocol.md
  framer          ghép bản tin từ dòng byte TCP
                  (đầu vào/ra và liên kết từng file: common-modules.md)
client/
  client_core/   kết nối TCP, luồng nhận, ghép bản tin, bảng request id đang chờ
  cli/           giao diện dòng lệnh
  gtk/           giao diện GTK
```

Mỗi module có một file `.h` công khai (những hàm module khác được gọi) và các file `.c` bên trong. `common/` không phụ thuộc `server/` hay `client/`; cả hai phía dùng chung nó nên định dạng bản tin không thể lệch nhau.

## 3. Mỗi module làm gì

| Module | Lệnh / việc chính | Bảng sở hữu |
|---|---|---|
| `auth` | Đăng ký, đăng nhập, phiên đăng nhập | `users` |
| `flight` | Tìm kiếm, so sánh, sơ đồ ghế, giữ/nhả ghế, đổi trạng thái chuyến (lệnh quản trị) | `airlines`, `airports`, `flights`, `flight_fares`, `flight_events`, `seats` |
| `booking` | Đặt chỗ, đơn, cấp vé, xem/hủy/đổi vé, tính phí | `bookings`, `passengers`, `orders`, `order_items`, `tickets` |
| `payment` | Tạo URL VNPAY, kiểm tra chữ ký IPN, `querydr`, hoàn tiền | `payments`, `refunds` |
| `notify` | Bảng client online, đẩy `PUSH\|`, hộp thư thông báo | `notifications` |
| `mailer` | Hàng đợi email, gửi SMTP, nội dung vé điện tử | `email_outbox` |

**Quy tắc sở hữu dữ liệu:** chỉ module sở hữu bảng mới được viết SQL vào bảng đó. Module khác muốn đọc hay ghi thì gọi hàm công khai của module chủ. Khác với bản thiết kế trước, bảng `seats` thuộc `flight` (sơ đồ ghế là kho chỗ của chuyến bay), vì tìm kiếm chuyến cần đếm ghế trống; nếu `seats` thuộc `booking` thì `flight` phải đọc bảng của `booking` hoặc gọi ngược lên `booking`.

## 4. Quy tắc phụ thuộc

Ba quy tắc, kiểm tra được bằng cách xem `#include`:

1. **Module tính năng được gọi `core`; `core` không bao giờ gọi module tính năng.** `core` chỉ biết "một hàm xử lý tên lệnh X" qua bảng đăng ký, không biết hàm đó thuộc module nào.
2. **Module chỉ gọi module khác qua file `.h` công khai**, không `#include` file `.c` hay đọc bảng của module khác.
3. **Không có vòng phụ thuộc** giữa các module. Đồ thị gọi hiện tại:

```
booking ──► flight
        ──► payment
        ──► notify
        ──► mailer
(auth, flight, payment, notify, mailer chỉ gọi core)
```

Hai chỗ tự nhiên sẽ tạo vòng, và cách phá vòng:

| Tình huống | Vòng nếu gọi thẳng | Cách xử lý |
|---|---|---|
| IPN báo thanh toán xong: `payment` phải báo `booking` cấp vé, mà `booking` đã gọi `payment` | booking ⇄ payment | `booking` đăng ký **hàm phản hồi (callback)** với `payment` lúc khởi động: `payment_on_result(booking_apply_payment_result)`. `payment` gọi qua con trỏ hàm, không `#include` `booking` |
| Chuyến bay trễ/hủy: `flight` phải tìm các vé bị ảnh hưởng, mà vé thuộc `booking` | flight ⇄ booking | `flight` phát sự kiện "chuyến đổi" qua callback; `booking` đăng ký nhận, tìm vé bị ảnh hưởng, rồi gọi `notify` và `mailer` |

Kiểu này gọi là **observer** (người quan sát): bên phát không cần biết ai nghe.

## 5. Các điểm móc nối giữa `core` và module

| Móc nối | Cách làm |
|---|---|
| Lệnh từ client | `server/dispatch.c` có một hàm `dispatch_command()` so tên lệnh bằng chuỗi `if / else if` (`strcmp(name, "BOOK") == 0` → `booking_handle_book(...)`). Hàm này `#include` handler của các module nên đặt ngoài `core/`, để `core` không gọi ngược module. Thêm lệnh mới = thêm một nhánh `else if`. Khi số lệnh nhiều, có thể đổi sang bảng tên lệnh → con trỏ hàm mà không đổi nơi gọi |
| Loại kết nối | `net_serve(port, max_clients, kind)` nhận `kind` (`CONN_APP` hoặc `CONN_HTTP`), gán theo listener (cổng nào thì loại đó). Luồng của kết nối rẽ nhánh bằng `if`: `CONN_APP` → `handle_client`, `CONN_HTTP` → `handle_http` |
| Route HTTP | `payment` đăng ký `http_register("/vnpay/ipn", payment_handle_ipn)` và `/vnpay/return` (đường dẫn khớp `.env.example`) |
| Việc chạy nền | Module đăng ký `scheduler_register(booking_expire_orders, 1s)`; `payment` và `booking` cùng lo đơn `VERIFYING`: `booking` đăng ký công việc, gọi `payment_query()` rồi áp kết quả |
| Đẩy tin cho client | `notify` tra bảng online rồi gọi `conn_send()` của `core/net`; nghiệp vụ không bao giờ gọi `send()` trực tiếp |
| Giao dịch xuyên module | `booking` mở transaction qua `core/db`, truyền handle xuống `flight_hold_seats(db, ...)`. Cùng một transaction nên giữ ghế và ghi đơn là nguyên tử |

## 6. Hai ví dụ chạy xuyên các module

**Đặt vé:**
1. `core/net` nhận bản tin `BOOK|...`, ghép đủ dòng, `core/log` ghi lại.
2. `dispatch_command()` (`server/dispatch.c`) so tên lệnh bằng `if / else if`, gọi `booking/handler`.
3. `handler` tách tham số, gọi `booking/service`.
4. `service` mở transaction (`core/db`), gọi `flight_hold_seats()` và `booking/repo`, rồi gọi `payment_create_url()`.
5. `handler` đóng gói phản hồi bằng `send_response(client, request, ...)`, truyền lại `request_t` đã nhận để phản hồi mang đúng request id và log che đúng trường; hàm này gọi `conn_send()`.

**Thanh toán xong:**
1. VNPAY gọi IPN → `core/http` → `payment/handler`: kiểm chữ ký bằng `core/crypto`, ghi `payments`.
2. `payment` gọi callback đã đăng ký → `booking/service` cấp vé trong một transaction.
3. `booking` gọi `notify` (đẩy `PUSH|TICKET|...`, lưu hộp thư) và `mailer` (đưa email vào hàng đợi). Không giữ khóa khi gọi hai module này.

## 7. Phía client

`client_core` là module dùng chung; `cli` và `gtk` chỉ là phần hiển thị. `client_core` không `#include` bất kỳ file nào của `cli` hay `gtk`. Luồng nhận trong `client_core` chuyển dữ liệu lên giao diện bằng callback; với GTK, callback đó dùng `g_idle_add()`.

## 8. Phân công theo module

Plan chia hai người: A (server, thanh toán), B (client, dữ liệu). Theo module, gợi ý:

| Người | Module |
|---|---|
| A | `core/net`, `core/http`, `server/dispatch.c`, `core/scheduler`, `core/log`, `auth`, `payment`, `notify` |
| B | `core/db`, `core/crypto`, `core/config`, `flight`, `mailer`, `client_core`, `cli`, `gtk` |
| Cả hai | `booking` (A viết giữ ghế, đơn, hủy; B viết tìm kiếm tích hợp, xem vé, in vé), giao diện giữa các module |

Mỗi người sở hữu thư mục riêng nên ít xung đột merge. Việc đổi file `.h` công khai là thay đổi giao diện giữa hai người, cần người kia xem trước khi merge (cùng quy tắc với đổi giao thức và lược đồ).
