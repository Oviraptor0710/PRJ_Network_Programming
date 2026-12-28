# Kiến trúc phần mềm

Tài liệu này mô tả cách tổ chức mã nguồn của server (mục 1 đến 6), client (mục 7) và phần dùng chung. Mô hình đồng thời (luồng, khóa) nằm ở mục 2 của [project-plan.md](project-plan.md); quy tắc nghiệp vụ ở [business-rules.md](business-rules.md); cơ sở dữ liệu ở [database.md](database.md). Sơ đồ thành phần: [diagrams/components.drawio](diagrams/components.drawio).

## 1. Kiểu kiến trúc

**Modular monolith (nguyên khối chia module).** Server là một chương trình C duy nhất, bên trong chia thành các module độc lập. Lý do: hai người, hai tuần, một máy; tách thành nhiều dịch vụ sẽ tốn công triển khai và liên lạc mà không có lợi ích.

Có hai loại module:

| Loại | Thư mục | Vai trò |
|---|---|---|
| **Module nền tảng** | `core/` | Hạ tầng mọi tính năng đều cần, không chứa luật nghiệp vụ |
| **Module tính năng** | `modules/<tên>/` | Một tính năng trọn vẹn: nhận lệnh, nghiệp vụ, truy vấn dữ liệu |

Mỗi module tính năng tự chia ba tầng bên trong (module chứa nhiều tầng, không phải tầng chứa nhiều module), mỗi tầng là file riêng:

```
<module>_handler.c   →   <module>.c, <module>_<việc>.c   →   <module>_repo.c
(giao thức)              (nghiệp vụ)                         (dữ liệu / SQL)
```

| Tầng | Được làm | Không được làm |
|---|---|---|
| Handler | Kiểm tra trạng thái phiên và số trường, đọc giá trị, gọi nghiệp vụ, gửi phản hồi qua `response.h` | Gọi repo, viết SQL |
| Nghiệp vụ | Áp luật nghiệp vụ, mở và đóng transaction bằng `db_begin_write()` / `db_end_write()`, gọi repo của module mình và nghiệp vụ của module khác | Gọi hàm `sqlite3_*`, đọc trường của bản tin, gửi phản hồi `RES` |
| Repo | Chạy câu SQL, đổi dòng dữ liệu thành struct, trả `STATUS_NOT_FOUND` khi không có dòng | Chứa luật nghiệp vụ, mở transaction |

Tầng nghiệp vụ vẫn nhận và truyền `sqlite3 *db` để nhiều module ghi chung một transaction, nhưng chỉ chuyển tiếp nó. Kiểm tra nhanh: lệnh sau chỉ được in ra các file `*_repo.c` và `core/db.c`.

```bash
grep -rl 'sqlite3_[a-z]*(' server --include='*.c'
```

Module không có lệnh hoặc không có bảng thì không có tầng tương ứng: `flight_operations` không có repo, `mailer` không có handler, `push` và `session` chỉ có một file.

## 2. Cấu trúc thư mục

```
server/
  core/
    net.c        socket, luồng accept, mỗi client một luồng
    conn.c       khóa gửi của từng kết nối: conn_send() cho phản hồi, conn_try_send() cho tin PUSH
    scheduler.c  luồng nền 1 giây/lần, chạy các công việc do module đăng ký
    log.c        ghi bản tin gửi/nhận, che mật khẩu và token (bảng che ở protocol.md mục 11)
    db.c         connection mỗi luồng, busy_timeout, transaction ghi, hàm dùng chung để repo chạy câu SQL
    config.c     cổng, đường dẫn database, secret đọc từ biến môi trường (nạp từ file ngoài Git); hiện mới có config_hold_seconds()
    tls_conn.c   kết nối TLS ra ngoài (SMTP, VNPAY)
    http.c       cổng HTTP nhận IPN và Return URL, mỗi request một luồng ngắn; không biết gì về VNPAY
    https.c      gửi POST JSON qua HTTPS (querydr, hoàn tiền)
  modules/       mỗi module: <tên>_handler.c (giao thức), <tên>.c (nghiệp vụ), <tên>_repo.c (SQL)
    auth/        users: tài khoản, mật khẩu, hồ sơ
    session/     bảng phiên trong bộ nhớ, token RESUME, gửi dòng tới người đang online; không có bảng trong database
    flight/      airlines, airports, flights, flight_fares, flight_events, seats
    booking/     bookings, passengers, orders, order_items, tickets, refunds; nghiệp vụ chia theo việc:
                 booking_create, booking_manage (xem, hủy, đổi), booking_order, booking_paid, booking_expire
    payment/     payments; chia theo việc: payment (link VNPAY), payment_ipn (IPN, Return), payment_query (querydr),
                 payment_reconcile (đối soát đơn), payment_refund (gửi hoàn tiền)
    notify/      notifications
    push/        ghép và gửi tin PUSH|
    mailer/      email_outbox, gửi SMTP
    flight_operations/
                 điều hành bay, lệnh SET_FLIGHT_STATUS; không có bảng riêng
  client.c       handle_client: vòng recv → framer → codec_split → dispatch_command cho một kết nối
  dispatch.c     chọn handler theo tên lệnh bằng chuỗi if/else (xem mục 5); tự xử lý HELLO, PING, QUIT;
                 nằm ngoài core/ vì phải #include handler của các module
  response.c     client_t, request_t, gửi phản hồi, đọc giá trị từ trường; client.c, dispatch.c và mọi handler dùng chung
  main.c         khởi động core, gọi hàm đăng ký của từng module
common/          dùng chung server và client (decisions.md ADR-002)
  status          status_t, mã lỗi trùng mã giao thức
  size_limits     kích thước buffer
  str             chép chuỗi an toàn, đổi chuỗi sang số
  codec           thoát ký tự, tách trường theo protocol.md
  framer          ghép bản tin từ dòng byte TCP
                  (đầu vào/ra và liên kết từng file: common-modules.md)
client/
  client_core/   kết nối TCP, luồng nhận, ghép bản tin, bảng request id đang chờ,
                 tự kết nối lại bằng RESUME (cc_reconnect)
  cli/           giao diện dòng lệnh
  gtk/           giao diện GTK, chi tiết từng file ở mục 7
    assets/      bảng kiểu CSS và ảnh (nhúng vào file chạy bằng glib-compile-resources), phông chữ, CREDITS.md
```

Mỗi module có một file `.h` công khai `<tên>.h` (những hàm module khác được gọi). `<tên>_repo.h` và `booking_internal.h` chỉ dùng trong module đó; `<tên>_handler.h` chỉ dành cho `dispatch.c` (ngoại lệ: `payment` dùng lại chữ báo lỗi đơn của `booking_handler.h`). `common/` không phụ thuộc `server/` hay `client/`; cả hai phía dùng chung nó nên định dạng bản tin không thể lệch nhau.

## 3. Mỗi module làm gì

| Module | Lệnh / việc chính | Bảng sở hữu |
|---|---|---|
| `auth` | Xác thực email, đăng ký, đăng nhập, đặt lại mật khẩu, hồ sơ. `auth_code.c` giữ mã gửi qua email trong bộ nhớ | `users` |
| `session` | Phiên đăng nhập: mở, `RESUME`, kết thúc, ngắt kết nối cũ; gửi dòng tới người đang online. Lệnh `RESUME`, `LOGOUT` do `auth_handler.c` nhận | không (chỉ trong bộ nhớ) |
| `flight` | Tìm kiếm, so sánh, sơ đồ ghế, giữ/nhả ghế, đổi trạng thái chuyến (do `flight_operations` gọi) | `airlines`, `airports`, `flights`, `flight_fares`, `flight_events`, `seats` |
| `booking` | Đặt chỗ, đơn, cấp vé, xem/hủy/đổi vé, tính phí, hoàn tiền | `bookings`, `passengers`, `orders`, `order_items`, `tickets`, `refunds` |
| `payment` | Lệnh `PAY` (link VNPAY đã ký), kiểm tra IPN và Return URL, `querydr`, gửi hoàn tiền | `payments`; cập nhật `refunds` |
| `notify` | Hộp thư thông báo | `notifications` |
| `push` | Ghép tin `PUSH\|` và gửi tới người đang online (qua `session`) | không |
| `mailer` | Hàng đợi email, gửi SMTP, thử lại khi lỗi | `email_outbox` |
| `flight_operations` | `SET_FLIGHT_STATUS`: hoãn, đổi lịch, hủy chuyến và báo cho người có vé | không |

**Quy tắc sở hữu dữ liệu:** chỉ module sở hữu bảng mới được **ghi** vào bảng đó; module khác muốn ghi thì gọi hàm công khai của module chủ. **Đọc** cũng nên như vậy, trừ một ngoại lệ: `booking_repo.c` được `JOIN` chỉ đọc với `flights`, `airlines`, `seats`, `payments`, `users`, còn `payment_repo.c` với `orders`, `bookings`, `tickets`, vì tách thành nhiều truy vấn rời sẽ chậm và rối hơn. Khác với bản thiết kế trước, bảng `seats` thuộc `flight` (sơ đồ ghế là kho chỗ của chuyến bay), vì tìm kiếm chuyến cần đếm ghế trống; nếu `seats` thuộc `booking` thì `flight` phải đọc bảng của `booking` hoặc gọi ngược lên `booking`.

## 4. Quy tắc phụ thuộc

Ba quy tắc, kiểm tra được bằng cách xem `#include`:

1. **Module tính năng được gọi `core`; `core` không bao giờ gọi module tính năng.** Việc chọn handler theo tên lệnh nằm ở `server/dispatch.c`, ngoài `core`.
2. **Module chỉ gọi module khác qua file `.h` công khai**, không `#include` file `.c` hay ghi vào bảng của module khác.
3. **Không có vòng phụ thuộc** giữa các module. Đồ thị gọi hiện tại:

```
payment           ──► booking, notify, push
flight_operations ──► booking, flight, notify, mailer, push
booking           ──► auth, flight, notify, mailer, push
push              ──► session
auth              ──► session, mailer
(flight, notify, mailer, session chỉ gọi core)
```

Một chỗ tự nhiên sẽ tạo vòng, và cách phá vòng:

| Tình huống | Vòng nếu gọi thẳng | Cách xử lý |
|---|---|---|
| Chuyến bay trễ/hủy: `flight` phải tìm các vé bị ảnh hưởng, mà vé thuộc `booking` | flight ⇄ booking | Module `flight_operations` đứng trên cả hai: gọi `booking_list_affected_users()` để tìm người có vé, `flight_apply_change()` để đổi chuyến, rồi gọi `notify`, `mailer` và `push` |

## 5. Các điểm móc nối giữa `core` và module

| Móc nối | Cách làm |
|---|---|
| Lệnh từ client | `server/dispatch.c` có một hàm `dispatch_command()` so tên lệnh bằng chuỗi `if / else if` (`strcmp(name, "BOOK") == 0` → `booking_handle_book(...)`). File này `#include` handler của các module nên đặt ngoài `core/`, để `core` không gọi ngược module. Thêm lệnh mới = thêm một nhánh `else if`. Khi số lệnh nhiều, có thể đổi sang bảng tên lệnh → con trỏ hàm mà không đổi nơi gọi |
| Cổng HTTP | `main.c` gọi `http_start(cổng)`. `core/http.h` khai báo hàm `handle_http_request()`, `http.c` gọi thẳng hàm này còn `payment_ipn.c` định nghĩa nó và tự phân biệt `/vnpay/ipn` và `/vnpay/return` |
| Việc chạy nền | Module đăng ký, ví dụ `scheduler_register(booking_expire_orders, 1)`; `payment` đăng ký `payment_reconcile_orders` và `payment_send_refunds` (5 giây). Các việc chạy lần lượt trên một luồng, nên gọi VNPAY chậm sẽ làm trễ việc khác |
| Đẩy tin cho client | Nghiệp vụ gọi `push_...()` sau khi commit; `push` ghép dòng rồi gọi `session_send_line()`, hàm này tìm kết nối của người dùng trong bảng phiên rồi gửi bằng `conn_try_send()` |
| Giao dịch xuyên module | `booking` mở transaction bằng `db_begin_write()`, truyền `db` xuống `flight_hold_seat(db, ...)`. Cùng một transaction nên giữ ghế và ghi đơn là nguyên tử |

## 6. Hai ví dụ chạy xuyên các module

**Đặt vé:**
1. `server/client.c` nhận bản tin `BOOK|...`, ghép đủ dòng, `core/log` ghi lại.
2. `dispatch_command()` (`server/dispatch.c`) so tên lệnh bằng `if / else if`, gọi `booking_handle_book()`.
3. `booking_handler.c` tách tham số, gọi `booking_create()`.
4. `booking_create.c` mở transaction (`core/db`), gọi `flight_hold_seat()` và các hàm `booking_repo_...()`.
5. Handler gửi phản hồi bằng `list_reply_...()` hoặc `send_response(client, request, ...)`, truyền lại `request_t` đã nhận để phản hồi mang đúng request id và log che đúng trường; các hàm này gọi `conn_send()`.

**Thanh toán xong:**
1. Client gửi `PAY|...`; `payment_handle_pay()` nhận link đã ký, client mở link bằng trình duyệt. Đơn sang `PENDING_PAYMENT`.
2. VNPAY gọi IPN → `core/http` → `payment_ipn.c` kiểm chữ ký, mã giao dịch, số tiền. Không có IPN thì `payment_reconcile_orders` hỏi `querydr`.
3. Trong một transaction, `payment` ghi `payments` rồi gọi `booking_mark_paid()` để cấp vé; `booking` gọi `notify` (lưu hộp thư) và `mailer` (đưa email vào hàng đợi).
4. Sau khi commit, `payment` gọi `push` để đẩy `PUSH|TICKET|...` và `PUSH|ORDER|...`.

## 7. Phía client

`client_core` là module dùng chung; `cli` và `gtk` chỉ là phần hiển thị. `client_core` không `#include` bất kỳ file nào của `cli` hay `gtk`. Luồng nhận trong `client_core` chuyển dữ liệu lên giao diện bằng callback; với GTK, callback đó dùng `g_idle_add()`.

Client không chia ba tầng trong từng module như server, vì không có SQL và luật nghiệp vụ (giá, phí, giữ ghế) do server quyết định. Client GTK chia **tầng chung cho cả chương trình, module theo màn hình**:

| Tầng | File trong `client/gtk/` | Việc |
|---|---|---|
| Điều hướng | `main.c` | Cửa sổ chính, chuyển trang, phiên đăng nhập, tự kết nối lại, nhận tin `PUSH` |
| Màn hình | `login.c`, `profile.c`, `search.c`, `booking.c` (hành khách, ghế), `payment.c`, `tickets.c`, `notify.c`, `flight_operations.c` | Mỗi màn hình một file: dựng widget, kiểm tra ô nhập, gửi yêu cầu, hiện kết quả |
| Phần riêng của "Đơn của tôi" | `ticket_card.c` (khung vé, chi tiết, lưu để in), `ticket_change.c` (hủy, đổi vé), `tickets_internal.h` | Chỉ `tickets.c` và hai file này dùng |
| Widget dùng chung | `widgets.c`, `flight_card.c`, `datepicker.c`, `format.c` (giờ, tiền, tên thành phố), `style.c` (CSS) | Không gửi yêu cầu tới server |
| Đường tới server | `request.c`, `reply.c` | `request.c` gửi yêu cầu và kết nối trên luồng phụ; `reply.c` đổi phản hồi thành struct có tên trường |
| Mạng | `client/client_core/` | Kết nối TCP, luồng nhận, khớp request id, địa chỉ server mặc định |

Quy tắc phụ thuộc:

- Màn hình không gọi `cc_request()` hay `cc_connect()`: hai hàm này chặn luồng gọi nên sẽ làm đơ cửa sổ. Dùng `request_async()`, `connect_async()` trong `request.c`; hàm nhận kết quả luôn chạy trên luồng giao diện.
- Màn hình không đọc phản hồi bằng số thứ tự trường (`cc_field(response, 5)`). Chỉ `reply.c` biết thứ tự đó, nên giao thức đổi thì sửa một file. `reply.c` không dùng GTK và có kiểm thử riêng `tests/test_reply.c`. Tin `PUSH` được đọc ở một chỗ duy nhất, hàm `push_arrived()` trong `main.c`.
- Màn hình gọi nhau qua các hàm khai báo trong `app.h` (ví dụ `open_payment()`, `refresh_bookings()`), không dùng biến của nhau.
- Địa chỉ server mặc định là `CC_DEFAULT_HOST` và `CC_DEFAULT_PORT` trong `client_core.h`; cả `cli` và `gtk` dùng chung, người dùng đổi được lúc chạy.

Ví dụ, khi bấm "Giữ ghế và thanh toán":

1. `booking.c` kiểm tra ô nhập, khóa nút rồi gọi `request_start(book_done, ..., "BOOK", ...)`.
2. `request.c` tạo luồng phụ gọi `cc_request()`; `client_core` gửi dòng `BOOK|...` và chờ luồng nhận ghép đủ phản hồi mang đúng request id.
3. Có phản hồi, `request.c` dùng `g_idle_add()` để gọi `book_done()` trên luồng giao diện.
4. `book_done()` gọi `report_error()` nếu lỗi; thành công thì lấy mã đơn bằng `booked_order_id()` của `reply.c` rồi gọi `open_payment()` để sang màn hình thanh toán.

## 8. Phân công theo module

Plan chia hai người: A (server, thanh toán), B (client, dữ liệu). Theo module, gợi ý:

| Người | Module |
|---|---|
| A | `core/net`, `core/http`, `core/https`, `server/dispatch.c`, `server/response.c`, `core/scheduler`, `core/log`, `auth`, `session`, `payment`, `notify` |
| B | `core/db`, `core/config`, `flight`, `mailer`, `client_core`, `cli`, `gtk` |
| Cả hai | `booking` (A viết giữ ghế, đơn, hủy; B viết tìm kiếm tích hợp, xem vé, in vé), giao diện giữa các module |

Mỗi người sở hữu thư mục riêng nên ít xung đột merge. Việc đổi file `.h` công khai là thay đổi giao diện giữa hai người, cần người kia xem trước khi merge (cùng quy tắc với đổi giao thức và lược đồ).
