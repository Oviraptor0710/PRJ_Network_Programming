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
    tickets ||--o{ refunds : "hoàn cho vé"
```

## 3. Các bảng

| Nhóm | Bảng | Vai trò | Module sở hữu |
|---|---|---|---|
| Tài khoản | `users` | Tài khoản, mật khẩu đã băm | auth |
| Chuyến bay | `airlines`, `airports` | Danh mục hãng, sân bay | flight |
| | `flights` | Chuyến bay và trạng thái (đúng lịch, trễ, hủy...) | flight |
| | `flight_fares` | Giá theo hạng ghế | flight |
| | `flight_events` | Lịch sử trễ/đổi lịch/hủy, dùng để tạo thông báo | flight |
| | `seats` | Sơ đồ ghế, trạng thái trống/giữ/đã bán | flight |
| Đặt vé | `bookings` | Một lần đặt, có mã đặt chỗ 6 ký tự | booking |
| | `passengers` | Hành khách trong lần đặt | booking |
| | `orders` | Đơn thanh toán (đặt mới hoặc đổi vé), trạng thái thanh toán | booking |
| | `order_items` | Một hành khách × một chặng × một ghế, kèm giá lúc đặt | booking |
| | `tickets` | Vé đã cấp, trạng thái hủy/hoàn/đổi | booking |
| Thanh toán | `payments` | Giao dịch VNPAY, mã giao dịch `vnp_TxnRef` | payment |
| | `refunds` | Yêu cầu hoàn tiền | payment |
| Thông báo | `notifications` | Hộp thư trong ứng dụng | notify |
| | `email_outbox` | Hàng đợi email, gửi lại khi lỗi | mailer |

Theo quy tắc modular monolith: module khác muốn đọc/ghi bảng của module nào thì gọi hàm của module đó, không tự viết SQL vào bảng đó. `seats` thuộc `flight` (kho chỗ của chuyến bay, tìm kiếm cần đếm ghế trống); `booking` giữ ghế bằng cách gọi hàm của `flight` trong cùng một transaction. Xem [architecture.md](architecture.md).

### Vì sao tách `bookings`, `orders`, `tickets`?

- **Đặt chỗ (`bookings`)** là thứ người dùng nhìn thấy: mã đặt chỗ, hành khách. Nó tồn tại lâu dài.
- **Đơn (`orders`)** là mỗi lần thu tiền. Một đặt chỗ có thể có nhiều đơn: đơn đặt mới, rồi đơn đổi vé sau đó.
- **Vé (`tickets`)** chỉ sinh ra khi đơn `PAID`. Đơn hết hạn thì không có vé nào, dữ liệu vé luôn sạch.

## 4. Quy tắc nghiệp vụ được database bảo vệ

| Quy tắc | Ràng buộc |
|---|---|
| Một ghế không bán cho hai người | Chỉ mục duy nhất `uq_tickets_active_seat`: một ghế chỉ có một vé `ISSUED` |
| Ghế đang giữ phải biết đơn nào giữ | `CHECK ((status = 'HELD') = (hold_order_id IS NOT NULL))` |
| Một đơn không chọn cùng ghế hai lần | `UNIQUE (order_id, seat_id)` |
| Trạng thái chỉ nhận giá trị hợp lệ | `CHECK (status IN (...))` ở mọi bảng có trạng thái |
| Không xử lý trùng giao dịch VNPAY | `payments.txn_ref` và `refunds.request_id` là `UNIQUE` |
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
  AND f.status IN ('SCHEDULED', 'DELAYED')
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
- Nên bật `PRAGMA journal_mode = WAL` một lần cho file database: đọc và ghi không chặn nhau.
- Luôn dùng câu lệnh có tham số (`sqlite3_prepare_v2` + `sqlite3_bind_*`), không ghép chuỗi SQL, để tránh SQL injection.
- Máy hiện chưa có công cụ dòng lệnh `sqlite3`. Cài để xem database khi debug: `sudo apt install sqlite3 libsqlite3-dev`.
