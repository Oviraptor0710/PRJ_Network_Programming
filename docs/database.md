# Thiết kế cơ sở dữ liệu

Lược đồ chạy được nằm ở [db/schema.sql](../db/schema.sql). Quy tắc nghiệp vụ mà lược đồ phục vụ nằm ở [business-rules.md](business-rules.md).

## 1. Cách thiết kế

Làm theo 5 bước chuẩn, theo đúng thứ tự:

1. **Liệt kê thực thể (entity)** từ yêu cầu đề bài và quy tắc nghiệp vụ: người dùng, chuyến bay, ghế, đặt chỗ, hành khách, đơn thanh toán, vé, giao dịch, hoàn tiền, thông báo, email.
2. **Xác định quan hệ** và số lượng (một–một, một–nhiều), vẽ thành sơ đồ thực thể–quan hệ (ERD, Entity–Relationship Diagram) ở mục 2.
3. **Chuẩn hóa đến dạng chuẩn 3 (3NF, Third Normal Form):** mỗi thông tin chỉ lưu ở một chỗ. Ví dụ tên hãng nằm ở `airlines`, chuyến bay chỉ lưu mã hãng; giá nằm ở `flight_fares`, không lặp trong từng ghế.
4. **Đưa quy tắc nghiệp vụ vào ràng buộc** (`CHECK`, `UNIQUE`, khóa ngoại) để database tự từ chối dữ liệu sai, kể cả khi code C có lỗi (mục 4).
5. **Kiểm tra bằng dữ liệu thử:** đã chạy `schema.sql` trên SQLite và thử 9 tình huống sai (bán trùng ghế, trạng thái lạ, mã giao dịch trùng...), database đều từ chối đúng.

Một chỗ **cố ý không chuẩn hóa hoàn toàn**: `order_items.fare_price` chép giá vé tại thời điểm đặt. Giá trong `flight_fares` có thể đổi sau này, nhưng vé đã bán phải giữ giá cũ để tính hoàn tiền đúng.

## 2. Sơ đồ thực thể–quan hệ

```mermaid
erDiagram
    users ||--o{ bookings : "đặt"
    users ||--o{ notifications : "nhận"
    airlines ||--o{ flights : "khai thác"
    airports ||--o{ flights : "điểm đi / điểm đến"
    flights ||--|{ flight_fares : "giá theo hạng"
    flights ||--|{ seats : "có"
    flights ||--o{ flight_events : "thay đổi lịch"
    bookings ||--|{ passengers : "gồm"
    bookings ||--|{ orders : "thanh toán qua"
    orders ||--|{ order_items : "gồm"
    passengers ||--o{ order_items : "đi chặng"
    seats ||--o{ order_items : "được chọn"
    order_items ||--o| tickets : "thành vé khi PAID"
    tickets |o--o| tickets : "đổi sang"
    orders ||--o{ payments : "giao dịch VNPAY"
    payments ||--o{ refunds : "hoàn tiền"
    tickets ||--o| refunds : "hoàn cho vé"
```

## 3. Các bảng

| Nhóm | Bảng | Vai trò | Module sở hữu |
|---|---|---|---|
| Tài khoản | `users` | Tài khoản, mật khẩu đã băm | auth |
| Chuyến bay | `airlines`, `airports` | Danh mục hãng, sân bay | flight |
| | `flights` | Chuyến bay và trạng thái (đúng lịch, trễ, hủy...) | flight |
| | `flight_fares` | Giá theo hạng ghế | flight |
| | `flight_events` | Lịch sử trễ/đổi lịch/hủy, dùng để xét quyền hoàn 100% | flight |
| | `seats` | Sơ đồ ghế, trạng thái trống/giữ/đã bán | flight |
| Đặt vé | `bookings` | Một lần đặt, có mã đặt chỗ 6 ký tự | booking |
| | `passengers` | Hành khách trong lần đặt | booking |
| | `orders` | Đơn thanh toán (đặt mới hoặc đổi vé), trạng thái thanh toán | booking |
| | `order_items` | Một hành khách × một chặng × một ghế, kèm giá lúc đặt | booking |
| | `tickets` | Vé đã cấp, trạng thái hủy/hoàn/đổi | booking |
| Thanh toán | `payments` | Giao dịch VNPAY, mã giao dịch `vnp_TxnRef` | payment |
| | `refunds` | Yêu cầu hoàn tiền | booking tạo, payment gửi sang VNPAY |
| Thông báo | `notifications` | Hộp thư trong ứng dụng | notify |
| | `email_outbox` | Hàng đợi email, gửi lại khi lỗi | mailer |

Theo quy tắc modular monolith: module khác muốn đọc/ghi bảng của module nào thì gọi hàm của module đó, không tự viết SQL vào bảng đó. `seats` thuộc `flight` (kho chỗ của chuyến bay, tìm kiếm cần đếm ghế trống); `booking` giữ ghế bằng cách gọi hàm của `flight` trong cùng một transaction. Xem [architecture.md](architecture.md).

### 3.1. Chi tiết từng bảng

Quy ước chung: mọi bảng có khóa chính `id` kiểu `INTEGER PRIMARY KEY` (SQLite tự cấp số tăng dần khi thêm dòng, nên **server không tự đặt id**); tiền là số nguyên VND; mọi `..._at` là giờ Unix (giây, UTC); "nguồn" là nơi giá trị của cột được sinh ra. Cột `NULL` được ghi rõ; cột không ghi là bắt buộc có giá trị.

**`users`**: tài khoản và hồ sơ cá nhân mặc định (module auth)

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `id` | Số định danh người dùng, chính là `user id` ở protocol.md | Database cấp khi `REGISTER` |
| `username` | Tên đăng nhập | **Bắt buộc**, người dùng nhập khi `REGISTER`; duy nhất, 4–32 ký tự, không sửa được sau khi tạo |
| `email` | Email tài khoản | **Bắt buộc**, người dùng nhập; duy nhất, lưu chữ thường; sửa được qua `UPDATE_PROFILE`. Email luôn được xác thực bằng mã trước khi ghi nên không cần cột "đã xác thực" (tài khoản tạo trước ADR-019 thì chưa) |
| `phone` | Số điện thoại, có thể `NULL` | **Không bắt buộc**, người dùng nhập khi `REGISTER` hoặc `UPDATE_PROFILE` |
| `title` | Danh xưng mặc định: `MR` (ông, nam) hoặc `MS` (bà, nữ); có thể `NULL` | **Không bắt buộc**, cập nhật qua `UPDATE_PROFILE`, dùng để điền sẵn khi `BOOK` |
| `full_name` | Họ tên mặc định, có thể `NULL` | **Không bắt buộc**, tối đa 150 byte; cập nhật qua `UPDATE_PROFILE` |
| `birth_date` | Ngày sinh mặc định `YYYY-MM-DD`, có thể `NULL` | **Không bắt buộc**, từ `1900-01-01` đến hôm nay; cập nhật qua `UPDATE_PROFILE` |
| `id_number` | Số CCCD hoặc hộ chiếu mặc định, có thể `NULL` | **Không bắt buộc**, tối đa 20 byte; dữ liệu cá nhân nên bị che khi ghi log (protocol.md mục 11) |
| `password_hash`, `password_salt` | Mật khẩu đã băm bằng PBKDF2-HMAC-SHA256 và chuỗi muối ngẫu nhiên riêng của tài khoản | Server tính khi `REGISTER`, `CHANGE_PASSWORD`, `RESET_PASSWORD`; không bao giờ lưu mật khẩu rõ |
| `is_admin` | `1` là quản trị viên, `0` là người thường | Đặt trực tiếp trong database sau khi đăng ký (lệnh ở README); mặc định `0` |
| `created_at` | Lúc tạo tài khoản | Server |

Hồ sơ trong `users` chỉ dùng để hiển thị và điền sẵn cho các lần đặt vé mới; sửa `users` **không** tự động thay đổi dữ liệu trong bảng `passengers` hoặc `bookings` của các đặt chỗ cũ. Muốn sửa thông tin liên hệ của một đặt chỗ đã tạo thì dùng lệnh `UPDATE_CONTACT`.

**`airlines`, `airports`**: danh mục có sẵn (dữ liệu mẫu, xem [sample-data.md](sample-data.md))

| Bảng.cột | Ý nghĩa |
|---|---|
| `airlines.code` | Mã hãng 2 ký tự theo IATA (`VN`, `VJ`, `QH`), là khóa chính |
| `airlines.name` | Tên hãng, ví dụ `Vietnam Airlines` |
| `airports.code` | Mã sân bay 3 ký tự theo IATA (`HAN`, `SGN`), là khóa chính |
| `airports.name`, `airports.city` | Tên sân bay và thành phố |

**`flights`**: một chuyến bay cụ thể (module flight)

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `id` | `flight id` ở protocol.md; phân biệt từng chuyến vì số hiệu lặp lại hằng ngày | Database cấp khi nạp dữ liệu mẫu |
| `airline_code` | Hãng khai thác | Khóa ngoại tới `airlines.code` |
| `flight_no` | Số hiệu **chuyến bay**, ví dụ `VN213`: mã của một dịch vụ bay (hãng + tuyến + khung giờ), lặp lại mỗi ngày. **Không phải** số hiệu máy bay (số đăng ký như `VN-A123`); project không lưu máy bay | Dữ liệu mẫu; cặp (`flight_no`, `depart_at`) duy nhất |
| `origin`, `destination` | Sân bay đi và đến | Khóa ngoại tới `airports.code`; phải khác nhau |
| `depart_at`, `arrive_at` | Giờ đi và giờ đến | Giờ đến phải sau giờ đi. `SET_FLIGHT_STATUS` sửa `depart_at` khi trễ hoặc đổi lịch |
| `status` | `SCHEDULED` (đúng lịch), `DELAYED` (trễ), `RESCHEDULED` (đổi lịch), `CANCELLED` (hủy), `DEPARTED` (đã bay) | Mặc định `SCHEDULED`; đổi qua `SET_FLIGHT_STATUS`. Ba trạng thái đầu đều được bán. `DEPARTED` là giá trị dự phòng, chưa có chỗ nào ghi: server nhận biết chuyến đã bay bằng `depart_at` |

**`flight_fares`**: giá theo hạng. Khóa chính là cặp (`flight_id`, `seat_class`), nên mỗi chuyến có tối đa một giá cho mỗi hạng.

| Cột | Ý nghĩa |
|---|---|
| `flight_id` | Chuyến, khóa ngoại tới `flights.id` |
| `seat_class` | `ECONOMY` (phổ thông) hoặc `BUSINESS` (thương gia) |
| `price` | Giá một khách một chặng, lớn hơn 0; dữ liệu mẫu |

**`flight_events`**: nhật ký thay đổi do hãng, dùng để xét quyền hoàn 100% hoặc đổi miễn phí của từng vé

| Cột | Ý nghĩa | Nguồn |
|---|---|---|
| `flight_id` | Chuyến bị thay đổi | Khóa ngoại |
| `kind` | `DELAYED`, `RESCHEDULED`, `CANCELLED` | Từ tham số của `SET_FLIGHT_STATUS` |
| `old_depart_at` | Giờ đi trước khi đổi | Server chép từ `flights.depart_at` |
| `new_depart_at` | Giờ đi mới; `NULL` khi hủy chuyến | Từ `SET_FLIGHT_STATUS` |
| `reason` | Lý do, có thể `NULL` | Quản trị viên nhập |
| `created_at` | Lúc ghi nhận; so với `orders.created_at` để biết vé đặt trước hay sau lần đổi | Server |

**`seats`**: từng ghế của từng chuyến. Đây là **nơi duy nhất** quyết định ghế còn trống hay không.

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `id` | Số định danh ghế (khác với số ghế `12A`) | Database cấp |
| `flight_id` | Ghế thuộc chuyến nào | Khóa ngoại |
| `seat_no` | Số ghế `12A` hiện cho người dùng | Dữ liệu mẫu; (`flight_id`, `seat_no`) duy nhất |
| `seat_class` | Hạng của ghế | `ECONOMY` hoặc `BUSINESS` |
| `status` | `AVAILABLE` (trống), `HELD` (đang giữ chờ thanh toán), `SOLD` (đã bán) | Mặc định `AVAILABLE`; `booking` đổi trong transaction |
| `hold_order_id` | Đơn đang giữ ghế; `NULL` nếu ghế không ở trạng thái `HELD` | Có giá trị khi và chỉ khi `status = 'HELD'` |

**`bookings`**: một lần đặt (module booking)

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `id` | Khóa chính nội bộ; không đưa ra giao thức | Database cấp |
| `code` | `mã đặt chỗ`, 6 ký tự, giống mã đặt chỗ trên vé hãng bay | Server sinh ngẫu nhiên khi `BOOK`; duy nhất, trùng thì sinh lại |
| `user_id` | Người đặt | Khóa ngoại tới `users.id`, lấy từ phiên đăng nhập |
| `trip_type` | `ONE_WAY` (một chiều) hoặc `ROUND_TRIP` (khứ hồi) | Suy ra từ việc có `flight id về` trong `BOOK` hay không |
| `contact_email` | Email nhận thông báo và vé | Người dùng nhập trong `BOOK`; có thể khác `users.email` |
| `contact_phone` | Số điện thoại liên hệ. Cột cho phép `NULL`, nhưng lệnh `BOOK` bắt buộc có giá trị | Người dùng nhập trong `BOOK` |
| `created_at` | Lúc đặt | Server |

**`passengers`**: hành khách của một lần đặt

| Cột | Ý nghĩa | Nguồn |
|---|---|---|
| `booking_id` | Lần đặt chứa hành khách này | Khóa ngoại |
| `title` | Danh xưng: `MR` (ông, nam) hoặc `MS` (bà, nữ). Cột cho phép `NULL`, nhưng lệnh `BOOK` bắt buộc có giá trị | Người dùng chọn trong `BOOK` |
| `full_name` | Họ tên | Người dùng nhập trong `BOOK` |
| `birth_date` | Ngày sinh `YYYY-MM-DD`. Cột cho phép `NULL`, nhưng lệnh `BOOK` bắt buộc có giá trị | Người dùng nhập |
| `id_number` | Số CCCD (căn cước công dân) hoặc hộ chiếu. Cột cho phép `NULL`, nhưng lệnh `BOOK` bắt buộc có giá trị | Người dùng nhập; là dữ liệu cá nhân nên bị che khi ghi log (protocol.md mục 11) |

**`orders`**: mỗi lần thu tiền là một đơn

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `id` | `order id` ở protocol.md | Database cấp khi `BOOK`, hoặc khi `CHANGE_TICKET` phải trả thêm tiền |
| `booking_id` | Đơn thuộc lần đặt nào | Khóa ngoại; một lần đặt có thể có nhiều đơn |
| `kind` | `BOOKING` (đặt mới) hoặc `CHANGE` (đổi vé) | Server đặt theo lệnh tạo đơn |
| `status` | `HOLD` (đang giữ ghế, chưa tạo link), `PENDING_PAYMENT` (đã tạo link thanh toán), `VERIFYING` (đang hỏi lại VNPAY kết quả), `PAID`, `FAILED`, `EXPIRED` | Mặc định `HOLD`; chuyển trạng thái theo [business-rules.md](business-rules.md) |
| `amount` | Tổng tiền phải trả, từ 0 trở lên | Server tính từ `order_items` |
| `hold_expires_at` | Hạn giữ ghế = lúc tạo + `HOLD_SECONDS` | Server tính; luồng nền dùng để chuyển đơn sang `EXPIRED` |
| `verify_deadline` | Hạn cuối còn hỏi lại VNPAY khi `VERIFYING`, hoặc khi `EXPIRED` do người dùng tự hủy đơn đã có link (chỉ mục `idx_orders_cancelled`); `NULL` ở các trường hợp khác | Server |
| `created_at`, `updated_at` | Lúc tạo, lúc đổi gần nhất | Server |

**`order_items`**: dòng hàng của đơn = một hành khách × một chặng × một ghế

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `order_id`, `passenger_id`, `flight_id`, `seat_id` | Dòng này thuộc đơn nào, của ai, chặng nào, ghế nào | Khóa ngoại; một đơn không chọn cùng ghế hai lần |
| `seat_class` | Hạng đã chọn | Người dùng chọn |
| `fare_price` | Giá vé chặng này **tại lúc đặt** | Chép từ `flight_fares.price`; giữ nguyên dù giá sau này đổi (mục 1) |
| `change_fee` | Phí đổi vé, mặc định `0` | Server tính ở đơn `CHANGE` |
| `replaces_ticket_id` | Vé cũ bị thay thế; `NULL` nếu không phải đơn `CHANGE` | Từ `CHANGE_TICKET` |

**`tickets`**: vé đã cấp, chỉ tạo khi đơn `PAID`

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `ticket_no` | `số vé`, 13 chữ số, người dùng nhìn thấy | Server sinh khi đơn `PAID`; duy nhất |
| `order_item_id` | Dòng hàng đã sinh ra vé này | Khóa ngoại; mỗi dòng hàng có tối đa một vé |
| `seat_id` | Ghế của vé | Chép từ dòng hàng; chỉ mục `uq_tickets_active_seat` đảm bảo một ghế chỉ có một vé `ISSUED` |
| `status` | `ISSUED` (đang hiệu lực), `CANCEL_REQUESTED` (đã yêu cầu hủy, chờ hoàn tiền), `REFUNDING` (đang hoàn), `REFUNDED` (đã hoàn), `REFUND_REJECTED` (VNPAY từ chối hoàn), `EXCHANGED` (đã đổi sang vé khác) | Mặc định `ISSUED` |
| `exchanged_to` | Vé mới thay cho vé này; `NULL` nếu chưa đổi | Có giá trị khi `status = 'EXCHANGED'` |
| `issued_at`, `updated_at` | Lúc cấp, lúc đổi trạng thái gần nhất | Server |

**`payments`**: một lần giao dịch với VNPAY của một đơn

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `order_id` | Đơn đang thanh toán | Khóa ngoại |
| `txn_ref` | Mã giao dịch phía chúng ta, gửi VNPAY làm `vnp_TxnRef` | **Server sinh** khi `PAY`; duy nhất, để nhận biết và không xử lý trùng kết quả |
| `amount` | Số tiền giao dịch, lớn hơn 0 | Bằng `orders.amount` |
| `status` | `PENDING` (chờ), `SUCCESS`, `FAILED` | Mặc định `PENDING`; đổi khi nhận thông báo thanh toán từ VNPAY (IPN, Instant Payment Notification) |
| `vnp_transaction_no` | Mã giao dịch phía VNPAY | **VNPAY** trả về; `NULL` đến khi có kết quả |
| `bank_code` | Mã ngân hàng người dùng đã trả | VNPAY trả về; `NULL` đến khi có kết quả |
| `response_code` | Mã kết quả VNPAY (`vnp_ResponseCode`) | VNPAY trả về; `NULL` đến khi có kết quả |
| `paid_at` | Lúc thanh toán thành công; `NULL` nếu chưa | Từ kết quả VNPAY |
| `ipn_received_at` | Lúc nhận thông báo thanh toán **đầu tiên**; thông báo đến lần hai thì bỏ qua (idempotent: xử lý nhiều lần cho cùng kết quả) | Server; `NULL` đến khi nhận |
| `queried_at` | Lần gần nhất hỏi VNPAY bằng `querydr`; mỗi giao dịch chỉ hỏi tối đa 1 lần/phút | Server; `NULL` khi chưa hỏi |
| `created_at` | Lúc tạo giao dịch | Server |

**`refunds`**: một yêu cầu hoàn tiền

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `payment_id` | Giao dịch gốc cần hoàn | Khóa ngoại |
| `ticket_id` | Vé được hoàn, duy nhất nên một vé chỉ hoàn một lần; `NULL` khi hoàn cả đơn (thông báo thanh toán đến muộn sau khi đơn đã hết hạn) | Khóa ngoại |
| `amount` | Số tiền hoàn cho khách | Server tính theo business-rules |
| `fee` | Phí bị giữ lại, mặc định `0` | Server tính |
| `reason` | `USER_CANCEL` (người dùng hủy), `AIRLINE_CHANGE` (hãng đổi hoặc hủy chuyến), `LATE_PAYMENT` (thanh toán đến sau hạn) | Server đặt theo tình huống |
| `status` | `REQUESTED` (đã tạo), `SENT` (đã gửi VNPAY), `SUCCESS`, `REJECTED` | Mặc định `REQUESTED` |
| `request_id` | Mã yêu cầu hoàn gửi VNPAY (`vnp_RequestId`); duy nhất để không hoàn hai lần. **Không liên quan** tới `request id` của giao thức client–server | Server sinh |
| `response_code` | Mã kết quả VNPAY; `NULL` đến khi có | VNPAY trả về |
| `created_at`, `updated_at` | Lúc tạo, lúc đổi gần nhất | Server |

**`notifications`**: hộp thư trong ứng dụng

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `id` | `notification id` ở protocol.md | Database cấp |
| `user_id` | Người nhận | Khóa ngoại |
| `kind` | `ORDER`, `TICKET`, `FLIGHT`, `REFUND`, `ACCOUNT` | Server đặt theo sự kiện |
| `message` | Nội dung hiện cho người dùng | Server soạn |
| `flight_id`, `ticket_id` | Chuyến hoặc vé liên quan; `NULL` nếu không có. Dùng để tìm `mã đặt chỗ` khi trả `NOTIFICATIONS` | Khóa ngoại |
| `created_at` | Lúc tạo | Server |
| `read_at` | Lúc đọc; `NULL` nghĩa là chưa đọc | Đặt khi `MARK_READ` |

**`email_outbox`**: hàng đợi email, luồng nền gửi dần và gửi lại khi lỗi

| Cột | Ý nghĩa | Nguồn / ràng buộc |
|---|---|---|
| `to_email`, `subject`, `body` | Người nhận, tiêu đề, nội dung | Server soạn |
| `status` | `PENDING` (chờ gửi), `SENT`, `FAILED` | Mặc định `PENDING` |
| `attempts` | Số lần đã thử gửi, từ 0 đến 5 | Tăng mỗi lần gửi lỗi |
| `next_try_at` | Sớm nhất lúc nào được thử lại | Server tính; luồng nền chỉ lấy dòng đã đến hạn |
| `last_error` | Lỗi của lần thử gần nhất; `NULL` nếu chưa lỗi | Server ghi |
| `created_at` | Lúc xếp hàng | Server |

### Vì sao tách `bookings`, `orders`, `tickets`?

- **Đặt chỗ (`bookings`)** là thứ người dùng nhìn thấy: mã đặt chỗ, hành khách. Nó tồn tại lâu dài.
- **Đơn (`orders`)** là mỗi lần thu tiền. Một đặt chỗ có thể có nhiều đơn: đơn đặt mới, rồi đơn đổi vé sau đó.
- **Vé (`tickets`)** chỉ sinh ra khi đơn `PAID`. Đơn hết hạn thì không có vé nào, dữ liệu vé luôn sạch.

### Vì sao không có bảng tuyến bay (`routes`)?

> **Quyết định tạm thời:** tuyến bay **không có bảng riêng**. Một tuyến chính là **cặp sân bay** (`flights.origin`, `flights.destination`).

- Mã sân bay theo IATA là mã chung toàn thế giới, không thuộc hãng nào. Nên `HAN → SGN` của Vietnam Airlines và của Vietjet tự nhiên là **cùng một tuyến**, và `COMPARE` chỉ cần nhóm các chuyến có cùng cặp sân bay theo hãng.
- Tìm theo tuyến và ngày đã có chỉ mục `idx_flights_search` (`origin`, `destination`, `depart_at`).
- Tuyến không có chuyến nào thì `SEARCH` và `COMPARE` trả `n = 0`, không phải lỗi.
- Khi nào cần đổi: nếu phải lưu thông tin riêng của tuyến (khoảng cách, thời gian bay chuẩn) hoặc muốn chặn tuyến không tồn tại, thì thêm bảng `routes (origin, destination)` rồi cho `flights` tham chiếu tới nó.

## 4. Quy tắc nghiệp vụ được database bảo vệ

| Quy tắc | Ràng buộc |
|---|---|
| Một ghế không bán cho hai người | Chỉ mục duy nhất `uq_tickets_active_seat`: một ghế chỉ có một vé `ISSUED` |
| Ghế đang giữ phải biết đơn nào giữ | `CHECK ((status = 'HELD') = (hold_order_id IS NOT NULL))` |
| Một đơn không chọn cùng ghế hai lần | `UNIQUE (order_id, seat_id)` |
| Trạng thái chỉ nhận giá trị hợp lệ | `CHECK (status IN (...))` ở mọi bảng có trạng thái |
| Không xử lý trùng giao dịch, không hoàn hai lần | `payments.txn_ref`, `refunds.request_id` và `refunds.ticket_id` là `UNIQUE` |
| Chuyến bay hợp lệ | Điểm đi khác điểm đến; giờ đến sau giờ đi |
| Không lưu tham chiếu sai | Khóa ngoại ở mọi quan hệ (phải bật `PRAGMA foreign_keys = ON` cho **mỗi** connection) |

Những quy tắc **không** đặt trong database mà kiểm tra trong code (module booking): hạn chót hủy/đổi theo giờ bay, cách tính phí, chuyển trạng thái đúng chiều. Lý do: chúng phụ thuộc thời gian hiện tại và có thể đổi, viết bằng C dễ đọc và dễ test hơn trigger SQL.

## 5. Các truy vấn quan trọng

**Tìm chuyến** (dùng chỉ mục `idx_flights_search`):

```sql
SELECT f.id, f.flight_no, a.name, f.depart_at, f.arrive_at, ff.price,
       (SELECT COUNT(*) FROM seats s
         WHERE s.flight_id = f.id AND s.seat_class = :class AND s.status = 'AVAILABLE') AS free_seats
FROM flights f
JOIN airlines a      ON a.code = f.airline_code
JOIN flight_fares ff ON ff.flight_id = f.id AND ff.seat_class = :class
WHERE f.origin = :from AND f.destination = :to
  AND f.depart_at BETWEEN :day_start AND :day_end
  AND f.depart_at >= :now + 3 * 3600
  AND f.status IN ('SCHEDULED', 'DELAYED', 'RESCHEDULED')
  AND free_seats >= :passengers
ORDER BY ff.price;
```

**Giữ ghế** (trong `booking_mutex` và `BEGIN IMMEDIATE`, kiểm tra số dòng bị ảnh hưởng):

```sql
UPDATE seats SET status = 'HELD', hold_order_id = :order_id
WHERE id = :seat_id AND status = 'AVAILABLE';
-- sqlite3_changes() phải bằng 1; bằng 0 nghĩa là ghế đã có người → ROLLBACK cả đơn.
```

**Luồng nền tìm đơn quá hạn** (dùng chỉ mục `idx_orders_open`):

```sql
SELECT id, status FROM orders
WHERE status IN ('HOLD', 'PENDING_PAYMENT') AND hold_expires_at <= :now;
```

## 6. Ghi chú khi dùng trong C

- Mỗi luồng mở một connection riêng, đặt `sqlite3_busy_timeout(db, 5000)` và `PRAGMA foreign_keys = ON`.
- `db/schema.sql` bật `PRAGMA journal_mode = WAL` một lần lúc tạo: đọc và ghi không chặn nhau, nhưng mỗi lúc vẫn chỉ một luồng được ghi. SQLite tạo thêm file `-wal` và `-shm` cạnh file database; khi xóa hoặc sao chép database phải tính cả hai file này.
- Luôn dùng câu lệnh có tham số (`sqlite3_prepare_v2` + `sqlite3_bind_*`), không ghép chuỗi SQL, để tránh SQL injection.
- Máy hiện chưa có công cụ dòng lệnh `sqlite3`. Cài để xem database khi debug: `sudo apt install sqlite3 libsqlite3-dev`.
