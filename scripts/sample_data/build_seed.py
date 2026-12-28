#!/usr/bin/env python3
"""Kiểm tra data/*.csv rồi sinh db/seed.sql. Có lỗi thì in hết lỗi và không ghi file.

    python3 scripts/sample_data/build_seed.py
"""

import csv
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[2]
DATA = ROOT / "data"
DAYS = 60

HEADER = """\
-- FILE TỰ SINH bởi scripts/sample_data/build_seed.py từ data/*.csv: sửa CSV rồi chạy lại script, đừng sửa file này.
-- Dữ liệu chuyến bay mẫu (docs/sample-data.md): {airlines} hãng, {airports} sân bay, {flights} chuyến mỗi ngày trong {days} ngày kể từ NGÀY MAI
-- (giờ Việt Nam) tính theo thời điểm chạy `make db`. Giá sinh theo công thức, chặn trên bằng giá trần phổ thông của từng
-- tuyến. Chạy sau db/schema.sql.

PRAGMA foreign_keys = ON;
"""

BODY = """\
CREATE TEMP TABLE days (d INTEGER);
WITH RECURSIVE counter(d) AS (SELECT 1 UNION ALL SELECT d + 1 FROM counter WHERE d < {days})
    INSERT INTO days SELECT d FROM counter;

-- Giờ 00:00 giờ Việt Nam của hôm nay, tính bằng giờ Unix
CREATE TEMP TABLE clock AS
    SELECT ((CAST(strftime('%s', 'now') AS INTEGER) + 25200) / 86400) * 86400 - 25200 AS today;

INSERT INTO flights (airline_code, flight_no, origin, destination, depart_at, arrive_at, status)
    SELECT s.airline, s.flight_no, s.origin, s.destination,
           clock.today + days.d * 86400 + s.depart * 60,
           clock.today + days.d * 86400 + (s.depart + s.minutes) * 60,
           'SCHEDULED'
    FROM days CROSS JOIN schedule s CROSS JOIN clock
    ORDER BY days.d, s.depart, s.flight_no;

-- Giá phổ thông = trần × hệ số hãng × (1 + dao động theo ngày và mã chuyến, tối đa +22,5%), làm tròn nghìn, không vượt trần.
-- Thương gia = 2,2 lần giá phổ thông.
INSERT INTO flight_fares (flight_id, seat_class, price)
    SELECT f.id, 'ECONOMY',
           MIN(s.cap, ((CAST(s.cap * c.factor * (1 + (((f.depart_at / 86400) * 7 + (f.id % 2) * 3) % 10) / 40.0) AS INTEGER)) / 1000) * 1000)
    FROM flights f
    JOIN schedule s ON s.flight_no = f.flight_no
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
DROP TABLE carriers;
DROP TABLE schedule;
"""


def read_csv(name):
    with open(DATA / name, encoding="utf-8", newline="") as file:
        return list(csv.DictReader(file))


def minute_of_day(text):
    match = re.fullmatch(r"([01]\d|2[0-3]):([0-5]\d)", text)
    return int(match[1]) * 60 + int(match[2]) if match else None


def is_positive_integer(text):
    return re.fullmatch(r"[1-9]\d*", text) is not None


def find_errors(airlines, airports, schedule):
    errors = []
    airline_codes = {row["code"] for row in airlines}
    airport_codes = {row["code"] for row in airports}
    for rows, pattern, what in ((airlines, r"[A-Z0-9]{2}", "hãng"), (airports, r"[A-Z]{3}", "sân bay")):
        codes = [row["code"] for row in rows]
        errors += [f"mã {what} sai dạng: {code}" for code in codes if not re.fullmatch(pattern, code)]
        errors += [f"mã {what} trùng: {code}" for code in sorted(set(codes)) if codes.count(code) > 1]
        errors += [f"{row['code']}: thiếu tên" for row in rows if not row["name"].strip()]
    # AIRLINE_NAME_SIZE trong common/size_limits.h
    errors += [f"{row['code']}: tên hãng quá 40 byte" for row in airlines if len(row["name"].encode()) > 40]
    errors += [f"{row['code']}: hệ số giá phải trong khoảng 0 đến 1" for row in airlines
               if not 0 < float(row["price_factor"]) <= 1]

    numbers = set()
    directions = {(row["airline"], row["origin"], row["destination"]) for row in schedule}
    for row in schedule:
        name = row["flight_no"]
        if name in numbers:
            errors.append(f"{name}: số hiệu trùng")
        numbers.add(name)
        if not re.fullmatch(re.escape(row["airline"]) + r"\d{3,4}", name):
            errors.append(f"{name}: số hiệu phải là mã hãng và 3 đến 4 chữ số")
        if row["airline"] not in airline_codes:
            errors.append(f"{name}: hãng {row['airline']} không có trong airlines.csv")
        for code in (row["origin"], row["destination"]):
            if code not in airport_codes:
                errors.append(f"{name}: sân bay {code} không có trong airports.csv")
        if row["origin"] == row["destination"]:
            errors.append(f"{name}: điểm đi trùng điểm đến")
        if (row["airline"], row["destination"], row["origin"]) not in directions:
            errors.append(f"{name}: hãng không có chuyến chiều về")
        if minute_of_day(row["depart"]) is None:
            errors.append(f"{name}: giờ đi {row['depart']} không đúng dạng HH:MM")
        if not is_positive_integer(row["minutes"]) or not 30 <= int(row["minutes"]) <= 180:
            errors.append(f"{name}: thời gian bay phải từ 30 đến 180 phút")
        if not is_positive_integer(row["price_cap"]):
            errors.append(f"{name}: giá trần phải là số nguyên dương")
    served = {row["origin"] for row in schedule}
    errors += [f"{code}: sân bay không có chuyến nào" for code in sorted(airport_codes - served)]
    return errors


def text(value):
    return "'" + value.replace("'", "''") + "'"


def values(rows):
    return ",\n".join("    (" + ", ".join(row) + ")" for row in rows) + ";\n"


def main():
    airlines, airports, schedule = read_csv("airlines.csv"), read_csv("airports.csv"), read_csv("schedule.csv")
    errors = find_errors(airlines, airports, schedule)
    if errors:
        raise SystemExit("\n".join(errors) + f"\n{len(errors)} lỗi, không ghi db/seed.sql")

    parts = [
        HEADER.format(airlines=len(airlines), airports=len(airports), flights=len(schedule), days=DAYS),
        "INSERT INTO airlines (code, name) VALUES\n" + values([text(r["code"]), text(r["name"])] for r in airlines),
        "INSERT INTO airports (code, name, city) VALUES\n"
        + values([text(r["code"]), text(r["name"]), text(r["city"])] for r in airports),
        "-- Hệ số giá theo hãng\nCREATE TEMP TABLE carriers (code TEXT PRIMARY KEY, factor REAL);\n"
        "INSERT INTO carriers VALUES\n" + values([text(r["code"]), r["price_factor"]] for r in airlines),
        "-- Lịch bay một ngày: giờ đi (phút trong ngày), số phút bay, giá trần phổ thông (đ)\n"
        "CREATE TEMP TABLE schedule (flight_no TEXT PRIMARY KEY, airline TEXT, origin TEXT, destination TEXT, "
        "depart INTEGER, minutes INTEGER, cap INTEGER);\nINSERT INTO schedule VALUES\n"
        + values([text(r["flight_no"]), text(r["airline"]), text(r["origin"]), text(r["destination"]),
                  str(minute_of_day(r["depart"])), r["minutes"], r["price_cap"]] for r in schedule),
        BODY.format(days=DAYS),
    ]
    (ROOT / "db" / "seed.sql").write_text("\n".join(parts), encoding="utf-8")
    total = len(schedule) * DAYS
    print(f"db/seed.sql: {len(schedule)} chuyến/ngày × {DAYS} ngày = {total} chuyến, {total * 44} ghế")


if __name__ == "__main__":
    main()
