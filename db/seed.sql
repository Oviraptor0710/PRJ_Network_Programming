-- Dữ liệu chuyến bay mẫu (docs/sample-data.md): 3 hãng, 10 sân bay, 12 tuyến hai chiều, lịch bay 21 ngày kể từ NGÀY MAI
-- (giờ Việt Nam) tính theo thời điểm chạy `make db`, nên luôn còn hạn đặt khi demo. Giá sinh theo công thức, chặn trên
-- bằng giá trần phổ thông của từng tuyến. Chạy sau db/schema.sql.

PRAGMA foreign_keys = ON;

INSERT INTO airlines (code, name) VALUES
    ('VN', 'Vietnam Airlines'),
    ('VJ', 'Vietjet Air'),
    ('VU', 'Vietravel Airlines');

INSERT INTO airports (code, name, city) VALUES
    ('HAN', 'Nội Bài', 'Hà Nội'),
    ('SGN', 'Tân Sơn Nhất', 'TP. Hồ Chí Minh'),
    ('DAD', 'Đà Nẵng', 'Đà Nẵng'),
    ('CXR', 'Cam Ranh', 'Nha Trang'),
    ('PQC', 'Phú Quốc', 'Phú Quốc'),
    ('HPH', 'Cát Bi', 'Hải Phòng'),
    ('VII', 'Vinh', 'Vinh'),
    ('HUI', 'Phú Bài', 'Huế'),
    ('DLI', 'Liên Khương', 'Đà Lạt'),
    ('VCA', 'Cần Thơ', 'Cần Thơ');

-- Tuyến một chiều: số phút bay, giá trần phổ thông (đ). Mỗi tuyến được nhân đôi theo chiều ngược lại bên dưới.
CREATE TEMP TABLE base_routes (a TEXT, b TEXT, minutes INTEGER, cap INTEGER, has_vu INTEGER);
INSERT INTO base_routes VALUES
    ('HAN', 'SGN', 130, 3400000, 1),
    ('HAN', 'DAD',  80, 2250000, 1),
    ('SGN', 'DAD',  80, 2250000, 1),
    ('HAN', 'CXR', 125, 3400000, 0),
    ('SGN', 'CXR',  50, 1700000, 0),
    ('HAN', 'PQC', 140, 3400000, 1),
    ('SGN', 'PQC',  50, 1700000, 1),
    ('HAN', 'DLI', 125, 3400000, 0),
    ('SGN', 'HPH', 125, 3400000, 1),
    ('SGN', 'VII', 105, 2890000, 0),
    ('SGN', 'HUI',  80, 2250000, 0),
    ('HAN', 'VCA', 140, 3400000, 0);

CREATE TEMP TABLE routes (id INTEGER PRIMARY KEY, origin TEXT, destination TEXT, minutes INTEGER, cap INTEGER, has_vu INTEGER);
INSERT INTO routes (origin, destination, minutes, cap, has_vu)
    SELECT a, b, minutes, cap, has_vu FROM base_routes
    UNION ALL
    SELECT b, a, minutes, cap, has_vu FROM base_routes;

-- Mỗi hãng bay hai chuyến mỗi ngày trên tuyến của mình; hệ số giá theo hãng (VN cao nhất, VJ thấp nhất)
CREATE TEMP TABLE carriers (code TEXT, factor REAL, first_hour_offset INTEGER);
INSERT INTO carriers VALUES ('VN', 0.85, 0), ('VJ', 0.55, 1800), ('VU', 0.65, 3600);

CREATE TEMP TABLE slots (slot INTEGER, hour INTEGER);
INSERT INTO slots VALUES (0, 7), (1, 17);

CREATE TEMP TABLE days (d INTEGER);
WITH RECURSIVE counter(d) AS (SELECT 1 UNION ALL SELECT d + 1 FROM counter WHERE d < 21)
    INSERT INTO days SELECT d FROM counter;

-- Giờ 00:00 giờ Việt Nam của hôm nay, tính bằng giờ Unix
CREATE TEMP TABLE clock AS
    SELECT ((CAST(strftime('%s', 'now') AS INTEGER) + 25200) / 86400) * 86400 - 25200 AS today;

INSERT INTO flights (airline_code, flight_no, origin, destination, depart_at, arrive_at, status)
    SELECT c.code,
           c.code || (100 + r.id * 2 + s.slot),
           r.origin, r.destination,
           clock.today + days.d * 86400 + s.hour * 3600 + c.first_hour_offset,
           clock.today + days.d * 86400 + s.hour * 3600 + c.first_hour_offset + r.minutes * 60,
           'SCHEDULED'
    FROM routes r
    JOIN carriers c ON c.code <> 'VU' OR r.has_vu = 1
    CROSS JOIN slots s
    CROSS JOIN days
    CROSS JOIN clock;

-- Giá phổ thông = trần × hệ số hãng × (1 + dao động theo ngày và khung giờ, tối đa +22,5%), làm tròn nghìn, không vượt trần.
-- Thương gia = 2,2 lần giá phổ thông.
INSERT INTO flight_fares (flight_id, seat_class, price)
    SELECT f.id, 'ECONOMY',
           MIN(r.cap, ((CAST(r.cap * c.factor * (1 + (((f.depart_at / 86400) * 7 + (f.id % 2) * 3) % 10) / 40.0) AS INTEGER)) / 1000) * 1000)
    FROM flights f
    JOIN routes r ON r.origin = f.origin AND r.destination = f.destination
    JOIN carriers c ON c.code = f.airline_code;

INSERT INTO flight_fares (flight_id, seat_class, price)
    SELECT flight_id, 'BUSINESS', ((CAST(price * 2.2 AS INTEGER)) / 1000) * 1000
    FROM flight_fares WHERE seat_class = 'ECONOMY';

-- Sơ đồ ghế: thương gia hàng 1-2 (A, C, D, F), phổ thông hàng 10-15 (A-F)
CREATE TEMP TABLE seat_template (seat_no TEXT, seat_class TEXT);
WITH RECURSIVE rows(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM rows WHERE n < 15),
               letters(l) AS (VALUES ('A'), ('B'), ('C'), ('D'), ('E'), ('F'))
    INSERT INTO seat_template
        SELECT rows.n || letters.l, CASE WHEN rows.n <= 2 THEN 'BUSINESS' ELSE 'ECONOMY' END
        FROM rows CROSS JOIN letters
        WHERE (rows.n <= 2 AND letters.l IN ('A', 'C', 'D', 'F')) OR rows.n >= 10;

INSERT INTO seats (flight_id, seat_no, seat_class)
    SELECT f.id, t.seat_no, t.seat_class FROM flights f CROSS JOIN seat_template t;

DROP TABLE seat_template;
DROP TABLE clock;
DROP TABLE days;
DROP TABLE slots;
DROP TABLE carriers;
DROP TABLE routes;
DROP TABLE base_routes;
