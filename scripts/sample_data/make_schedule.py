#!/usr/bin/env python3
"""Lập lịch bay một ngày mẫu: data/airports.csv + data/routes.csv -> data/schedule.csv.

    python3 scripts/sample_data/make_schedule.py

Không có nguồn giờ bay miễn phí, nên giờ do script đặt. Muốn dùng giờ thật thì sửa dòng trong data/schedule.csv và đổi
cột source khác "generated" (ví dụ tên trang và ngày xem); lần chạy sau script giữ nguyên các dòng đó.
"""

import csv
import math
import pathlib

DATA = pathlib.Path(__file__).resolve().parents[2] / "data"
FIELDS = ["flight_no", "airline", "origin", "destination", "depart", "minutes", "price_cap", "source"]
MAIN_ROUTES = {("HAN", "SGN"), ("HAN", "DAD"), ("SGN", "DAD")}      # mỗi hãng hai chuyến mỗi ngày, tuyến khác một chuyến
TURBOPROP_AIRPORTS = {"CAH", "VKG", "VCS"}      # đường băng ngắn: chặng gần bay bằng máy bay cánh quạt, chậm hơn
FIRST_DEPARTURES = [360, 450, 540, 630, 720, 810, 900, 990, 1050]      # phút trong ngày, 06:00 đến 17:30, cộng lệch vài phút theo tuyến và hãng
TURNAROUND_MINUTES = 45
PRICE_CAPS = [(500, 1700000), (850, 2250000), (1000, 2890000), (1280, 3400000), (math.inf, 4000000)]    # Thông tư 44/2024


def read_csv(path):
    with open(path, encoding="utf-8", newline="") as file:
        return list(csv.DictReader(file))


def distance_km(a, b):
    lat1, lon1, lat2, lon2 = (math.radians(float(x)) for x in
                              (a["latitude"], a["longitude"], b["latitude"], b["longitude"]))
    h = math.sin((lat2 - lat1) / 2) ** 2 + math.cos(lat1) * math.cos(lat2) * math.sin((lon2 - lon1) / 2) ** 2
    return 2 * 6371 * math.asin(math.sqrt(h))


def flight_minutes(distance, origin, destination):
    is_slow = distance < 500 and {origin, destination} & TURBOPROP_AIRPORTS
    return 5 * round((20 + distance / (7.5 if is_slow else 10.5)) / 5)


def clock(minute):
    return f"{minute // 60:02d}:{minute % 60:02d}"


def main():
    airports = {row["code"]: row for row in read_csv(DATA / "airports.csv")}
    path = DATA / "schedule.csv"
    kept = [row for row in read_csv(path) if row["source"] != "generated"] if path.exists() else []
    taken_numbers = {row["flight_no"] for row in kept}
    kept_routes = {(row["airline"], row["origin"], row["destination"]) for row in kept}

    rows = list(kept)
    next_number = {}
    route_index = {}      # tuyến -> thứ tự, để các tuyến không cùng cất cánh một giờ
    airline_count = {}    # tuyến -> số hãng đã xếp, để các hãng trên một tuyến bay cách nhau
    for route in read_csv(DATA / "routes.csv"):
        if route["use"] != "yes":
            continue
        airline, a, b = route["airline"], route["origin"], route["destination"]
        distance = distance_km(airports[a], airports[b])
        minutes = flight_minutes(distance, a, b)
        cap = next(price for limit, price in PRICE_CAPS if distance < limit)
        index = route_index.setdefault((a, b), len(route_index))
        rank = airline_count.get((a, b), 0)
        airline_count[a, b] = rank + 1
        for trip in range(2 if (a, b) in MAIN_ROUTES else 1):
            slot = (index + rank * 2 + trip * 4) % len(FIRST_DEPARTURES)
            depart = FIRST_DEPARTURES[slot] + (index % 3) * 5 + rank * 5
            # Chiều về dùng lại máy bay vừa hạ cánh
            for origin, destination, start in ((a, b, depart), (b, a, depart + minutes + TURNAROUND_MINUTES)):
                number = next_number.get(airline, 101)
                while f"{airline}{number}" in taken_numbers:
                    number += 1
                next_number[airline] = number + 1
                if (airline, origin, destination) in kept_routes:
                    continue
                rows.append({"flight_no": f"{airline}{number}", "airline": airline, "origin": origin,
                             "destination": destination, "depart": clock(start), "minutes": minutes,
                             "price_cap": cap, "source": "generated"})

    with open(path, "w", encoding="utf-8", newline="") as file:
        writer = csv.DictWriter(file, FIELDS, lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)
    print(f"{len(rows)} chuyến mỗi ngày trên {len(route_index)} tuyến hai chiều, giữ {len(kept)} dòng nhập tay")


if __name__ == "__main__":
    main()
