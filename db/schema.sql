-- Lược đồ cơ sở dữ liệu SQLite cho ứng dụng đặt vé máy bay.
-- Giải thích thiết kế: docs/database.md. Quy tắc nghiệp vụ: docs/business-rules.md.
-- Quy ước: tiền là số nguyên VND; thời gian là giờ Unix (giây, UTC).
-- Mỗi connection phải bật khóa ngoại: PRAGMA foreign_keys = ON;

PRAGMA foreign_keys = ON;
-- WAL: đọc và ghi không chặn nhau. Chế độ này lưu trong file database nên chỉ cần bật một lần lúc tạo.
PRAGMA journal_mode = WAL;

-- ---------------------------------------------------------------------------
-- Tài khoản
-- ---------------------------------------------------------------------------
CREATE TABLE users (
    id            INTEGER PRIMARY KEY,
    username      TEXT    NOT NULL UNIQUE CHECK (length(username) BETWEEN 4 AND 32),
    email         TEXT    NOT NULL UNIQUE,
    phone         TEXT,
    title         TEXT    CHECK (title IN ('MR', 'MS')),   -- danh xưng mặc định để điền sẵn khi đặt vé
    full_name     TEXT,                                    -- họ tên mặc định
    birth_date    TEXT,                                    -- YYYY-MM-DD
    id_number     TEXT,                                    -- số CCCD hoặc hộ chiếu
    password_hash BLOB    NOT NULL,                        -- PBKDF2-HMAC-SHA256
    password_salt BLOB    NOT NULL,
    is_admin      INTEGER NOT NULL DEFAULT 0 CHECK (is_admin IN (0, 1)),
    created_at    INTEGER NOT NULL
);

-- ---------------------------------------------------------------------------
-- Dữ liệu chuyến bay (dữ liệu mẫu)
-- ---------------------------------------------------------------------------
CREATE TABLE airlines (
    code TEXT PRIMARY KEY CHECK (length(code) = 2),   -- VN, VJ, QH
    name TEXT NOT NULL
);

CREATE TABLE airports (
    code TEXT PRIMARY KEY CHECK (length(code) = 3),   -- HAN, SGN, DAD
    name TEXT NOT NULL,
    city TEXT NOT NULL
);

CREATE TABLE flights (
    id           INTEGER PRIMARY KEY,
    airline_code TEXT    NOT NULL REFERENCES airlines(code),
    flight_no    TEXT    NOT NULL,                        -- VN213
    origin       TEXT    NOT NULL REFERENCES airports(code),
    destination  TEXT    NOT NULL REFERENCES airports(code),
    depart_at    INTEGER NOT NULL,
    arrive_at    INTEGER NOT NULL,
    status       TEXT    NOT NULL DEFAULT 'SCHEDULED'
                 CHECK (status IN ('SCHEDULED', 'DELAYED', 'RESCHEDULED', 'CANCELLED', 'DEPARTED')),
    CHECK (origin <> destination),
    CHECK (arrive_at > depart_at),
    UNIQUE (flight_no, depart_at)
);
CREATE INDEX idx_flights_search ON flights(origin, destination, depart_at);

-- Giá theo hạng ghế của từng chuyến.
CREATE TABLE flight_fares (
    flight_id  INTEGER NOT NULL REFERENCES flights(id),
    seat_class TEXT    NOT NULL CHECK (seat_class IN ('ECONOMY', 'BUSINESS')),
    price      INTEGER NOT NULL CHECK (price > 0),
    PRIMARY KEY (flight_id, seat_class)
);

-- Lịch sử thay đổi do hãng (trễ, đổi lịch, hủy) để xét quyền hoàn 100% của từng vé.
CREATE TABLE flight_events (
    id            INTEGER PRIMARY KEY,
    flight_id     INTEGER NOT NULL REFERENCES flights(id),
    kind          TEXT    NOT NULL CHECK (kind IN ('DELAYED', 'RESCHEDULED', 'CANCELLED')),
    old_depart_at INTEGER NOT NULL,
    new_depart_at INTEGER,                       -- NULL khi hủy chuyến
    reason        TEXT,
    created_at    INTEGER NOT NULL
);

-- Sơ đồ ghế. Trạng thái ghế là nơi duy nhất quyết định ghế còn trống hay không.
CREATE TABLE seats (
    id          INTEGER PRIMARY KEY,
    flight_id   INTEGER NOT NULL REFERENCES flights(id),
    seat_no     TEXT    NOT NULL,                -- 12A
    seat_class  TEXT    NOT NULL CHECK (seat_class IN ('ECONOMY', 'BUSINESS')),
    status      TEXT    NOT NULL DEFAULT 'AVAILABLE'
                CHECK (status IN ('AVAILABLE', 'HELD', 'SOLD')),
    hold_order_id INTEGER REFERENCES orders(id), -- đơn đang giữ ghế (khi HELD)
    UNIQUE (flight_id, seat_no),
    CHECK ((status = 'HELD') = (hold_order_id IS NOT NULL))
);
CREATE INDEX idx_seats_free ON seats(flight_id, seat_class, status);

-- ---------------------------------------------------------------------------
-- Đặt chỗ, đơn thanh toán, vé
-- ---------------------------------------------------------------------------
-- Một lần đặt (mã đặt chỗ 6 ký tự, giống PNR của hãng bay).
CREATE TABLE bookings (
    id            INTEGER PRIMARY KEY,
    code          TEXT    NOT NULL UNIQUE CHECK (length(code) = 6),
    user_id       INTEGER NOT NULL REFERENCES users(id),
    trip_type     TEXT    NOT NULL CHECK (trip_type IN ('ONE_WAY', 'ROUND_TRIP')),
    contact_email TEXT    NOT NULL,
    contact_phone TEXT,                          -- lệnh BOOK bắt buộc có
    created_at    INTEGER NOT NULL
);
CREATE INDEX idx_bookings_user ON bookings(user_id);

CREATE TABLE passengers (
    id          INTEGER PRIMARY KEY,
    booking_id  INTEGER NOT NULL REFERENCES bookings(id),
    title       TEXT    CHECK (title IN ('MR', 'MS')),   -- danh xưng; lệnh BOOK bắt buộc có
    full_name   TEXT    NOT NULL,
    birth_date  TEXT,                            -- YYYY-MM-DD
    id_number   TEXT                             -- CCCD hoặc hộ chiếu
);

-- Mỗi lần thu tiền là một đơn: đặt mới (BOOKING) hoặc đổi vé (CHANGE).
CREATE TABLE orders (
    id              INTEGER PRIMARY KEY,
    booking_id      INTEGER NOT NULL REFERENCES bookings(id),
    kind            TEXT    NOT NULL CHECK (kind IN ('BOOKING', 'CHANGE')),
    status          TEXT    NOT NULL DEFAULT 'HOLD'
                    CHECK (status IN ('HOLD', 'PENDING_PAYMENT', 'VERIFYING', 'PAID', 'FAILED', 'EXPIRED')),
    amount          INTEGER NOT NULL CHECK (amount >= 0),
    hold_expires_at INTEGER NOT NULL,
    verify_deadline INTEGER,                     -- hạn cuối hỏi querydr: đơn VERIFYING, hoặc EXPIRED do khách tự hủy khi đã có link
    created_at      INTEGER NOT NULL,
    updated_at      INTEGER NOT NULL
);
-- Luồng nền quét đơn chưa kết thúc theo hạn.
CREATE INDEX idx_orders_open ON orders(status, hold_expires_at)
    WHERE status IN ('HOLD', 'PENDING_PAYMENT', 'VERIFYING');
-- Đơn khách tự hủy khi đã có link, còn phải hỏi VNPAY.
CREATE INDEX idx_orders_cancelled ON orders(verify_deadline)
    WHERE status = 'EXPIRED' AND verify_deadline IS NOT NULL;

-- Dòng hàng của đơn: một hành khách trên một chặng, với một ghế và giá cố định lúc đặt.
CREATE TABLE order_items (
    id                 INTEGER PRIMARY KEY,
    order_id           INTEGER NOT NULL REFERENCES orders(id),
    passenger_id       INTEGER NOT NULL REFERENCES passengers(id),
    flight_id          INTEGER NOT NULL REFERENCES flights(id),
    seat_id            INTEGER NOT NULL REFERENCES seats(id),
    seat_class         TEXT    NOT NULL CHECK (seat_class IN ('ECONOMY', 'BUSINESS')),
    fare_price         INTEGER NOT NULL CHECK (fare_price >= 0),  -- giá vé chặng này
    change_fee         INTEGER NOT NULL DEFAULT 0 CHECK (change_fee >= 0),
    replaces_ticket_id INTEGER REFERENCES tickets(id),             -- chỉ có ở đơn CHANGE
    UNIQUE (order_id, seat_id)
);

-- Vé chỉ được tạo khi đơn PAID.
CREATE TABLE tickets (
    id            INTEGER PRIMARY KEY,
    ticket_no     TEXT    NOT NULL UNIQUE CHECK (length(ticket_no) = 13),
    order_item_id INTEGER NOT NULL UNIQUE REFERENCES order_items(id),
    seat_id       INTEGER NOT NULL REFERENCES seats(id),
    status        TEXT    NOT NULL DEFAULT 'ISSUED'
                  CHECK (status IN ('ISSUED', 'CANCEL_REQUESTED', 'REFUNDING', 'REFUNDED',
                                    'REFUND_REJECTED', 'EXCHANGED')),
    exchanged_to  INTEGER REFERENCES tickets(id),
    issued_at     INTEGER NOT NULL,
    updated_at    INTEGER NOT NULL
);
-- Chặn bán trùng ghế ở mức database: một ghế chỉ có một vé còn hiệu lực.
CREATE UNIQUE INDEX uq_tickets_active_seat ON tickets(seat_id) WHERE status = 'ISSUED';

-- ---------------------------------------------------------------------------
-- Thanh toán và hoàn tiền (VNPAY)
-- ---------------------------------------------------------------------------
CREATE TABLE payments (
    id               INTEGER PRIMARY KEY,
    order_id         INTEGER NOT NULL REFERENCES orders(id),
    txn_ref          TEXT    NOT NULL UNIQUE,    -- vnp_TxnRef do server sinh
    amount           INTEGER NOT NULL CHECK (amount > 0),
    status           TEXT    NOT NULL DEFAULT 'PENDING'
                     CHECK (status IN ('PENDING', 'SUCCESS', 'FAILED')),
    vnp_transaction_no TEXT,                     -- mã giao dịch phía VNPAY
    bank_code        TEXT,
    response_code    TEXT,                       -- vnp_ResponseCode
    paid_at          INTEGER,
    ipn_received_at  INTEGER,                    -- lần IPN đầu tiên, phục vụ idempotent
    queried_at       INTEGER,                    -- lần hỏi querydr gần nhất
    created_at       INTEGER NOT NULL
);
CREATE INDEX idx_payments_order ON payments(order_id);

CREATE TABLE refunds (
    id           INTEGER PRIMARY KEY,
    payment_id   INTEGER NOT NULL REFERENCES payments(id),
    ticket_id    INTEGER UNIQUE REFERENCES tickets(id), -- NULL khi hoàn cả đơn (IPN đến muộn)
    amount       INTEGER NOT NULL CHECK (amount > 0),
    fee          INTEGER NOT NULL DEFAULT 0 CHECK (fee >= 0),
    reason       TEXT    NOT NULL CHECK (reason IN ('USER_CANCEL', 'AIRLINE_CHANGE', 'LATE_PAYMENT')),
    status       TEXT    NOT NULL DEFAULT 'REQUESTED'
                 CHECK (status IN ('REQUESTED', 'SENT', 'SUCCESS', 'REJECTED')),
    request_id   TEXT    UNIQUE,                 -- vnp_RequestId gửi sang VNPAY
    response_code TEXT,
    created_at   INTEGER NOT NULL,
    updated_at   INTEGER NOT NULL
);

-- ---------------------------------------------------------------------------
-- Thông báo và email
-- ---------------------------------------------------------------------------
-- Hộp thư trong ứng dụng: người dùng offline vẫn xem được khi đăng nhập lại.
CREATE TABLE notifications (
    id         INTEGER PRIMARY KEY,
    user_id    INTEGER NOT NULL REFERENCES users(id),
    kind       TEXT    NOT NULL CHECK (kind IN ('ORDER', 'TICKET', 'FLIGHT', 'REFUND', 'ACCOUNT')),
    message    TEXT    NOT NULL,
    flight_id  INTEGER REFERENCES flights(id),
    ticket_id  INTEGER REFERENCES tickets(id),
    created_at INTEGER NOT NULL,
    read_at    INTEGER
);
CREATE INDEX idx_notifications_user ON notifications(user_id, read_at);

-- Hàng đợi email: luồng nền gửi lại khi SMTP lỗi.
CREATE TABLE email_outbox (
    id          INTEGER PRIMARY KEY,
    to_email    TEXT    NOT NULL,
    subject     TEXT    NOT NULL,
    body        TEXT    NOT NULL,
    status      TEXT    NOT NULL DEFAULT 'PENDING' CHECK (status IN ('PENDING', 'SENT', 'FAILED')),
    attempts    INTEGER NOT NULL DEFAULT 0 CHECK (attempts BETWEEN 0 AND 5),
    next_try_at INTEGER NOT NULL,
    last_error  TEXT,
    created_at  INTEGER NOT NULL
);
CREATE INDEX idx_email_due ON email_outbox(status, next_try_at);
