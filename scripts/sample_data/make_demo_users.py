#!/usr/bin/env python3
"""Thêm người dùng mẫu và lịch sử đặt vé vào database có sẵn, để demo (docs/sample-data.md mục 7).

    python3 scripts/sample_data/make_demo_users.py [--db build/flight.db] [--users 1200] [--main-email ten@gmail.com]

Đây là dữ liệu MÔ PHỎNG, không phải người dùng thật. Script diễn lại khoảng 75 ngày sử dụng theo thứ tự thời gian, với cùng
quy tắc, phí và câu thông báo như server (docs/business-rules.md). Chỉ thêm, không sửa hay xóa tài khoản và vé đã có; sao lưu
database trước khi ghi, và ghi trong một transaction nên lỗi giữa chừng thì database không đổi.

Dữ liệu cố ý không trỏ tới người thật:
- email dùng đuôi .example, đuôi dành riêng không bao giờ gửi tới ai (server gửi email khi hoãn chuyến);
- số điện thoại và số căn cước dùng đầu số chưa cấp;
- mọi thư, giao dịch và khoản hoàn đều đã ở trạng thái kết thúc, nên việc nền của server không gửi gì đi.
"""

import argparse
import collections
import datetime
import hashlib
import heapq
import math
import os
import pathlib
import random
import sqlite3
import sys
import time
import unicodedata

HOUR, DAY = 3600, 86400
VIETNAM_OFFSET = 7 * HOUR
HISTORY_DAYS = 75
HOLD_SECONDS = 900
MAIN_USERNAME = "ngocanh95"
DEFAULT_PASSWORD = "Demo@2026"

# Khớp booking_manage.c
CANCEL_LEAD = {"ECONOMY": 24 * HOUR, "BUSINESS": 3 * HOUR}
REFUND_FEE = {"ECONOMY": 500000, "BUSINESS": 300000}
CHANGE_FEE = {"ECONOMY": 350000, "BUSINESS": 0}
MIN_LEAD = LONG_DELAY = 3 * HOUR

FAMILY_NAMES = {"Nguyễn": 34, "Trần": 12, "Lê": 10, "Phạm": 8, "Hoàng": 5, "Huỳnh": 4, "Phan": 4, "Vũ": 4, "Võ": 4, "Đặng": 3,
                "Bùi": 3, "Đỗ": 3, "Hồ": 2, "Ngô": 2, "Dương": 2, "Lý": 1, "Đinh": 1, "Trịnh": 1, "Mai": 1, "Tạ": 1, "Lương": 1,
                "Cao": 1, "Đoàn": 1, "Châu": 1}
MALE_NAMES = ["Minh Tuấn", "Quang Huy", "Đức Anh", "Hoàng Nam", "Văn Hùng", "Quốc Bảo", "Thành Đạt", "Tuấn Kiệt", "Gia Bảo",
              "Hữu Phước", "Trung Kiên", "Anh Khoa", "Việt Hoàng", "Công Danh", "Mạnh Cường", "Đăng Khôi", "Xuân Trường",
              "Thanh Tùng", "Ngọc Sơn", "Nhật Minh", "Bá Lộc", "Hải Đăng", "Duy Khánh", "Văn Thắng", "Phúc Thịnh", "Khắc Việt",
              "Chí Thanh", "Tiến Dũng", "Hồng Quân", "Long", "Phong", "Hiếu", "Trọng Nghĩa", "Đình Phú", "Bảo Lâm"]
FEMALE_NAMES = ["Thu Hà", "Ngọc Lan", "Thanh Thảo", "Phương Linh", "Thùy Dung", "Mai Anh", "Khánh Vy", "Bảo Trân", "Thị Hồng",
                "Minh Châu", "Hải Yến", "Quỳnh Như", "Thảo Nguyên", "Kim Ngân", "Diệu Linh", "Hồng Nhung", "Bích Ngọc",
                "Thanh Hằng", "Tường Vy", "Yến Nhi", "Cẩm Tú", "Lan Hương", "Thu Trang", "Mỹ Duyên", "Ánh Tuyết", "Hà My",
                "Trúc Quỳnh", "Như Ý", "Thị Loan", "Gia Hân", "Huyền Trang", "Vân Anh", "Tú Uyên", "An", "Thị Mận"]
FOREIGN_NAMES = [("Kim Min Jun", "MR"), ("Tanaka Yuki", "MS"), ("Emma Wilson", "MS"), ("Lucas Martin", "MR"),
                 ("Park Seo Yeon", "MS"), ("Daniel Fischer", "MR")]
EMAIL_DOMAINS = {"gmail.example": 78, "outlook.example": 7, "yahoo.example": 6, "icloud.example": 4, "congty.example": 5}
UNASSIGNED_PROVINCES = ["003", "005", "007", "009", "013", "016", "018", "021", "023", "028", "029", "032", "039", "041", "043",
                        "047", "050", "053", "055", "057", "059", "061", "063", "065", "069", "071", "073", "076", "078"]
UNASSIGNED_PHONES = ["053", "054", "057", "071", "072", "073", "074", "075"]
BANKS = {"NCB": 14, "VIETCOMBANK": 18, "TECHCOMBANK": 14, "MBBANK": 14, "BIDV": 11, "VIETINBANK": 9, "ACB": 7, "VPBANK": 6,
         "TPBANK": 4, "AGRIBANK": 3}
PAYMENT_ERRORS = {"24": 60, "51": 18, "11": 10, "13": 7, "09": 5}      # khách hủy, thiếu số dư, quá giờ, sai OTP, chưa đăng ký
REASONS = {"DELAYED": ["Tàu bay về muộn", "Thời tiết xấu tại sân bay đến", "Kiểm tra kỹ thuật tàu bay",
                       "Sương mù dày, tầm nhìn hạn chế", "Điều phối lưu lượng bay"],
           "RESCHEDULED": ["Điều chỉnh lịch khai thác", "Thay đổi giờ cất hạ cánh tại sân bay", "Đổi loại tàu bay khai thác"],
           "CANCELLED": ["Lý do khai thác", "Thời tiết xấu, sân bay tạm đóng cửa"]}
HOMES = {"HAN": 34, "SGN": 38, "DAD": 9, "HPH": 4, "VII": 3, "CXR": 3, "HUI": 2, "VCA": 3, "BMV": 2, "THD": 2}
LEISURE = {"PQC": 24, "DAD": 22, "CXR": 18, "DLI": 14, "HUI": 7, "UIH": 7, "VCS": 4, "VDO": 1, "VDH": 3}
HOMETOWNS = {"HAN": 10, "HPH": 12, "VII": 20, "THD": 17, "HUI": 9, "DAD": 9, "UIH": 6, "BMV": 6, "PXU": 4, "VDH": 5, "TBB": 3}
AIRLINE_WEIGHTS = {"budget": {"VN": 3, "VJ": 9, "VU": 4, "QH": 3, "9G": 3}, "normal": {"VN": 7, "VJ": 6, "VU": 2, "QH": 4, "9G": 3},
                   "premium": {"VN": 12, "VJ": 1, "VU": 1, "QH": 4, "9G": 3}}
# kiểu khách: tỉ lệ, số ngày trung bình giữa hai lần đặt, đặt trước bao nhiêu ngày, xác suất khứ hồi, mức chi
PERSONAS = {"student": (22, 26, 16, 0.40, "budget"), "business": (15, 9, 4, 0.62, "premium"), "family": (20, 32, 24, 0.92, "normal"),
            "couple": (15, 26, 18, 0.88, "normal"), "friends": (8, 34, 22, 0.90, "budget"), "homecoming": (13, 24, 30, 0.60, "budget"),
            "browser": (7, 0, 0, 0, "normal"),
            # Khách mới, đặt một lần trên tuyến lớn cho vài ngày tới, để sơ đồ ghế các chuyến sắp bay không trống trơn
            "newcomer": (140, 60, 5, 0.35, "normal")}
TRUNK_ROUTES = {("HAN", "SGN"): 34, ("SGN", "HAN"): 34, ("SGN", "DAD"): 9, ("DAD", "SGN"): 8, ("HAN", "DAD"): 8, ("DAD", "HAN"): 7}
TET = [datetime.date(2027, 2, 6), datetime.date(2028, 1, 26)]
HOUR_WEIGHTS = [2, 1, 0.3, 0.2, 0.2, 0.6, 2, 4, 7, 9, 9, 8, 8, 7, 7, 7, 6, 5, 6, 8, 11, 12, 9, 5]


def day_of(timestamp):
    return (timestamp + VIETNAM_OFFSET) // DAY


def date_of(day):
    return datetime.date(1970, 1, 1) + datetime.timedelta(days=day)


def vietnam_time(timestamp, pattern):
    return time.strftime(pattern, time.gmtime(timestamp + VIETNAM_OFFSET))


def plain(text):
    text = unicodedata.normalize("NFD", text.replace("Đ", "D").replace("đ", "d"))
    return "".join(c for c in text if not unicodedata.combining(c))


def pick(rng, weights):
    return rng.choices(list(weights), list(weights.values()))[0]


class Flights:
    """Chuyến bay trong database; chuyến trước ngày đầu tiên có sẵn thì tạo thêm theo lịch bay hằng ngày."""

    def __init__(self, db):
        self.db = db
        self.info, self.by_day, self.seats, self.created = {}, {}, {}, 0
        self.routes, self.fares = collections.defaultdict(list), {}
        for row in db.execute("SELECT id, airline_code, flight_no, origin, destination, depart_at, arrive_at, status FROM flights"
                              " ORDER BY depart_at, id"):
            flight = dict(zip(("id", "airline", "number", "origin", "destination", "depart", "arrive", "status"), row))
            self.info[flight["id"]] = flight
            self.by_day[flight["number"], day_of(flight["depart"])] = flight
        if not self.info:
            sys.exit("Database chưa có chuyến bay nào: chạy make db trước.")
        days = [day for _, day in self.by_day]
        self.first_day, self.last_day = min(days), max(days)
        seen = set()
        for (number, _), flight in sorted(self.by_day.items(), key=lambda item: item[0][1]):
            if number in seen or flight["status"] != "SCHEDULED":
                continue
            seen.add(number)
            self.routes[flight["origin"], flight["destination"]].append(
                (number, (flight["depart"] + VIETNAM_OFFSET) % DAY, flight["arrive"] - flight["depart"], flight["airline"]))
        for flight_id, seat_class, price in db.execute("SELECT flight_id, seat_class, price FROM flight_fares"):
            self.fares[flight_id, seat_class] = price
        any_flight = next(iter(self.info))
        self.layout = db.execute("SELECT seat_no, seat_class FROM seats WHERE flight_id = ? ORDER BY id", (any_flight,)).fetchall()

    def get(self, template, day):
        number, start, duration, airline = template[:4]
        flight = self.by_day.get((number, day))
        if flight is not None or day >= self.first_day:
            return flight
        # Giá theo chu kỳ 10 ngày: lấy giá của chuyến cùng số hiệu, lệch bội số của 10 ngày
        source = next((self.by_day[number, d] for d in range(day + ((self.first_day - day + 9) // 10) * 10, self.last_day + 1, 10)
                       if (number, d) in self.by_day), None)
        if source is None:
            return None
        depart = day * DAY - VIETNAM_OFFSET + start
        flight = dict(source, depart=depart, arrive=depart + duration, status="SCHEDULED")
        flight["id"] = self.db.execute(
            "INSERT INTO flights (airline_code, flight_no, origin, destination, depart_at, arrive_at) VALUES (?, ?, ?, ?, ?, ?)",
            (airline, number, flight["origin"], flight["destination"], depart, depart + duration)).lastrowid
        for seat_class in ("ECONOMY", "BUSINESS"):
            price = self.fares[source["id"], seat_class]
            self.db.execute("INSERT INTO flight_fares VALUES (?, ?, ?)", (flight["id"], seat_class, price))
            self.fares[flight["id"], seat_class] = price
        self.db.executemany("INSERT INTO seats (flight_id, seat_no, seat_class) VALUES (?, ?, ?)",
                            [(flight["id"], seat_no, seat_class) for seat_no, seat_class in self.layout])
        self.info[flight["id"]] = self.by_day[number, day] = flight
        self.created += 1
        return flight

    def free_seats(self, flight, seat_class):
        if flight["id"] not in self.seats:
            self.seats[flight["id"]] = {seat_no: [seat_id, cls, status] for seat_id, seat_no, cls, status in self.db.execute(
                "SELECT id, seat_no, seat_class, status FROM seats WHERE flight_id = ?", (flight["id"],))}
        return [no for no, (_, cls, status) in self.seats[flight["id"]].items() if cls == seat_class and status == "AVAILABLE"]

    def set_seat(self, flight, seat_no, status):
        seat = self.seats[flight["id"]][seat_no]
        seat[2] = status
        self.db.execute("UPDATE seats SET status = ?, hold_order_id = NULL WHERE id = ?", (status, seat[0]))
        return seat[0]


class Simulation:
    def __init__(self, db, rng, now, user_count, password, main_email):
        self.db, self.rng, self.now, self.password, self.main_email = db, rng, now, password, main_email
        self.start = now - HISTORY_DAYS * DAY
        self.flights = Flights(db)
        self.cities = dict(db.execute("SELECT code, city FROM airports"))
        self.queue, self.sequence = [], 0
        self.tickets = {}
        self.usernames = {row[0].lower() for row in db.execute("SELECT username FROM users")}
        self.emails = {row[0] for row in db.execute("SELECT email FROM users")}
        self.identities = set()
        self.transaction_no = 15_100_000
        self.user_count = user_count

    # ---------- Hàng đợi việc theo thời gian ----------

    def at(self, when, action, *args):
        if when < self.now - 3000:                                 # chừa đủ thời gian để mọi đơn kịp đi tới trạng thái cuối
            self.sequence += 1
            heapq.heappush(self.queue, (int(when), self.sequence, action, args))

    def run(self):
        self.plan_main_user()
        for _ in range(self.user_count - 1):
            persona = pick(self.rng, {k: v[0] for k, v in PERSONAS.items()})
            age = self.rng.uniform(0, 9) if persona == "newcomer" else HISTORY_DAYS * self.rng.random() ** 1.3
            self.at(self.human_time(self.now - age * DAY), self.register, persona)
        for _ in range(16):
            self.at(self.start + self.rng.uniform(15, HISTORY_DAYS - 2) * DAY, self.airline_change, None, None)
        for hours, kind in ((30, "RESCHEDULED"), (22, "CANCELLED"), (9, "DELAYED"), (5, "DELAYED"), (2, "RESCHEDULED")):
            self.at(self.now - hours * HOUR, self.airline_change, kind, None)
        while self.queue:
            when, _, action, args = heapq.heappop(self.queue)
            action(when, *args)
        self.mark_notifications_read()

    def human_time(self, timestamp):
        """Giữ nguyên ngày, chọn lại giờ theo thói quen dùng trong ngày."""
        start = day_of(int(timestamp)) * DAY - VIETNAM_OFFSET
        chosen = start + self.rng.choices(range(24), HOUR_WEIGHTS)[0] * HOUR + self.rng.randrange(HOUR)
        return chosen if chosen < self.now - 600 else int(timestamp)      # giờ gốc ở tương lai thì self.at bỏ qua

    # ---------- Người ----------

    def make_person(self, gender=None, age=30, family_name=None):
        rng = self.rng
        gender = gender or rng.choice(("MR", "MS"))
        name = f"{family_name or pick(rng, FAMILY_NAMES)} {rng.choice(MALE_NAMES if gender == 'MR' else FEMALE_NAMES)}"
        born = date_of(day_of(self.now) - int(age * 365.25) - rng.randrange(365))
        while True:
            digit = (0 if born.year < 2000 else 2) + (gender == "MS")
            identity = f"{rng.choice(UNASSIGNED_PROVINCES)}{digit}{born.year % 100:02d}{rng.randrange(10 ** 6):06d}"
            if identity not in self.identities:
                break
        self.identities.add(identity)
        return {"title": gender, "name": name, "born": born.isoformat(), "identity": identity}

    def make_companions(self, persona, person):
        rng, age = self.rng, (day_of(self.now) - (datetime.date.fromisoformat(person["born"]) - datetime.date(1970, 1, 1)).days) / 365.25
        other = "MS" if person["title"] == "MR" else "MR"
        family_name = person["name"].split()[0]
        if persona == "family" or (persona == "newcomer" and age > 30):
            partner = self.make_person(other, max(24, age + rng.uniform(-4, 4)))
            father = family_name if person["title"] == "MR" else partner["name"].split()[0]
            children = [self.make_person(None, rng.uniform(1, min(17, age - 22)), father) for _ in range(rng.choice((1, 1, 2, 2, 3)))]
            elders = [self.make_person(None, age + rng.uniform(24, 31), family_name)] if rng.random() < 0.3 else []
            return [partner] + children + elders
        if persona == "couple":
            return [self.make_person(other, max(20, age + rng.uniform(-4, 4)))]
        if persona in ("friends", "newcomer"):
            return [self.make_person(None, max(18, age + rng.uniform(-2, 2))) for _ in range(rng.randint(2, 6))]
        if persona == "business":
            return [self.make_person(None, rng.uniform(25, 52))]
        return [self.make_person(rng.choice(("MR", "MS")), age + rng.uniform(-3, 3))]

    def make_username(self, person):
        rng = self.rng
        words = plain(person["name"]).lower().split()
        year = person["born"][:4]
        styles = [words[-1] + words[0], "".join(words[1:]) + year[2:], "".join(words[1:]) + words[0], words[-1] + year,
                  words[-1] + "".join(w[0] for w in words[:-1]) + str(rng.randint(1, 99)), "".join(words[1:]) + str(rng.randint(1, 999)),
                  "be" + words[-1] + year[2:], words[0] + words[-1] + str(rng.choice((88, 99, 123, 68, 79)))]
        while True:
            name = rng.choice(styles)[:28]
            if len(name) < 4 or name in self.usernames:
                name += str(rng.randint(1, 999))
            if name not in self.usernames:
                self.usernames.add(name)
                return name

    def make_email(self, person):
        rng, words = self.rng, plain(person["name"]).lower().split()
        base = rng.choice([".".join(words), "".join(words), words[-1] + "." + "".join(words[:-1]), "".join(words[1:]) + "." + words[0]])
        while True:
            email = base + rng.choice(["", "", person["born"][2:4], str(rng.randint(1, 999)), person["born"][:4]]) + "@" + pick(rng, EMAIL_DOMAINS)
            if email not in self.emails:
                self.emails.add(email)
                return email

    def make_phone(self):
        return f"{self.rng.choice(UNASSIGNED_PHONES)}{self.rng.randrange(10 ** 7):07d}"

    def insert_user(self, when, person, username, email, profile_level):
        salt = os.urandom(16)
        password_hash = hashlib.pbkdf2_hmac("sha256", self.password.encode(), salt, 100000, 32)
        phone = self.make_phone()
        full = profile_level == "full"
        user_id = self.db.execute(
            "INSERT INTO users (username, email, phone, title, full_name, birth_date, id_number, password_hash, password_salt,"
            " created_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
            (username, email, phone if profile_level != "empty" else None, person["title"] if full else None,
             person["name"] if profile_level != "empty" else None, person["born"] if full else None,
             person["identity"] if full else None, password_hash, salt, when)).lastrowid
        self.send_email(when - self.rng.randint(40, 200), email, "Mã xác thực email",
                        f"Mã xác thực email: {self.rng.randrange(10 ** 6):06d}\n\nMã có hiệu lực trong 10 phút. Nhập mã này vào ứng dụng"
                        " đặt vé để xác nhận email là của bạn.\nNếu bạn không yêu cầu, hãy bỏ qua email này.\n")
        return {"id": user_id, "username": username, "email": email, "phone": phone, "person": person}

    def register(self, when, persona):
        rng = self.rng
        age = {"student": rng.uniform(18, 24), "business": rng.uniform(27, 55), "family": rng.uniform(29, 48),
               "couple": rng.uniform(22, 36), "friends": rng.uniform(20, 31)}.get(persona, rng.uniform(21, 58))
        person = self.make_person(None, age)
        if persona in ("business", "browser") and rng.random() < 0.12:
            name, title = rng.choice(FOREIGN_NAMES)
            person.update(name=name, title=title, identity=f"M{rng.randrange(10 ** 8):08d}")
        user = self.insert_user(when, person, self.make_username(person), self.make_email(person),
                                rng.choices(("full", "part", "empty"), (62, 23, 15))[0])
        user.update(persona=persona, companions=self.make_companions(persona, person), home=pick(rng, HOMES),
                    hometown=pick(rng, HOMETOWNS), is_messy=rng.random() < 0.12)
        if persona != "browser":
            # Phần lớn đăng ký là để đặt vé ngay
            self.at(when + rng.uniform(4, 40) * 60 if rng.random() < 0.7 else self.human_time(when + rng.uniform(1, 9) * DAY),
                    self.next_trip, user)

    # ---------- Chọn chuyến ----------

    def choose_route(self, user):
        rng, persona, home = self.rng, user["persona"], user["home"]
        if persona == "newcomer":
            return pick(rng, TRUNK_ROUTES)
        for _ in range(30):
            if persona == "business":
                target = pick(rng, {"HAN": 40, "SGN": 40, "DAD": 15, "HPH": 3, "VCA": 3})
            elif persona == "homecoming" or (persona == "student" and rng.random() < 0.5):
                home, target = ("SGN" if user["hometown"] != "SGN" else "HAN"), user["hometown"]
            else:
                target = pick(rng, {**LEISURE, "HAN": 14, "SGN": 14})
            if target != home and (home, target) in self.flights.routes and (target, home) in self.flights.routes:
                return home, target
            if persona != "business" and rng.random() < 0.3:
                home = rng.choice(("HAN", "SGN"))
        return "HAN", "SGN"

    def find_flight(self, when, origin, destination, day, seat_class, count, budget, after=0, exclude=None):
        if day > self.flights.last_day:
            return None
        options, weights = [], []
        for template in self.flights.routes.get((origin, destination), []):
            depart = day * DAY - VIETNAM_OFFSET + template[1]
            if depart < when + MIN_LEAD + 600 or depart <= after:
                continue
            # Mỗi chuyến một độ hút khách cố định, để có chuyến gần kín và chuyến còn trống nhiều
            popularity = math.exp(1.35 * random.Random(f"{template[0]}/{day}").gauss(0, 1))
            options.append(template)
            weights.append(AIRLINE_WEIGHTS[budget].get(template[3], 3) * popularity)
        while options:
            index = self.rng.choices(range(len(options)), weights)[0]
            flight = self.flights.get(options.pop(index), day)
            weights.pop(index)
            if flight is None or flight["status"] == "CANCELLED" or flight["id"] == exclude or flight["depart"] <= max(after, when + MIN_LEAD):
                continue
            if len(self.flights.free_seats(flight, seat_class)) >= count:
                return flight
        return None

    def choose_seats(self, flight, seat_class, count):
        rng, free = self.rng, set(self.flights.free_seats(flight, seat_class))
        letters = "ABCDEF" if seat_class == "ECONOMY" else "ACDF"
        rows = sorted({int(no[:-1]) for no in free})
        if count == 1:
            wanted = {"A": 6, "F": 6, "C": 4, "D": 4, "B": 1, "E": 1}
            seats = sorted(free)
            return rng.choices(seats, [wanted[s[-1]] * (1.6 if int(s[:-1]) in (1, 10, 11) else 1) for s in seats])
        blocks = [[f"{row}{x}" for x in letters[i:i + count]] for row in rows for i in range(len(letters) - count + 1)]
        blocks = [block for block in blocks if free.issuperset(block)]
        if blocks:
            return rng.choice(blocks)
        ordered = sorted(free, key=lambda s: (int(s[:-1]), s[-1]))      # nhóm đông: các hàng liền nhau
        first = rng.randrange(len(ordered) - count + 1)
        return ordered[first:first + count]

    # ---------- Đặt vé và thanh toán ----------

    def next_trip(self, when, user):
        rng = self.rng
        _, gap, lead, round_trip, budget = PERSONAS[user["persona"]]
        origin, destination = self.choose_route(user)
        group = [user["person"]] + user["companions"]
        if user["persona"] == "business":
            group = group[:1 if rng.random() < 0.85 else 2]
        elif user["persona"] in ("student", "homecoming"):
            group = group[:1 if rng.random() < 0.72 else 2]
            if rng.random() < 0.08:
                group = [group[-1]]                                # đặt hộ người khác
        elif user["persona"] == "newcomer":
            group = group[:pick(rng, {1: 40, 2: 27, 3: 16, 4: 12, 5: 5})]
        elif user["persona"] == "friends":
            group = group[:rng.randint(3, len(group))]
        elif user["persona"] == "family" and rng.random() < 0.15:
            group = group[:2]
        seat_class = "BUSINESS" if budget == "premium" and len(group) <= 2 and rng.random() < 0.28 else "ECONOMY"
        if user["persona"] == "couple" and rng.random() < 0.08:
            seat_class = "BUSINESS"

        day = day_of(when) + 1 + int(min(rng.expovariate(1 / lead), 55))
        if user["persona"] == "newcomer":
            day = max(day_of(when), day_of(self.now)) + rng.choices(range(1, 9), (9, 9, 8, 7, 5, 4, 3, 2))[0]
        stay = rng.choices((1, 2, 3, 4, 5, 7), (2, 5, 6, 4, 2, 1))[0]
        if user["persona"] == "business":
            stay = rng.choice((1, 1, 2, 2, 3))
        elif user["persona"] in ("family", "couple", "friends") and rng.random() < 0.6:
            day += (4 - date_of(day).weekday()) % 7 + rng.choice((0, 0, 1))      # đi thứ sáu hoặc thứ bảy
            stay = rng.choice((2, 2, 3))
        tet = next((d for d in TET if d.toordinal() > date_of(day_of(when)).toordinal() + 20), None)
        if tet and user["persona"] in ("homecoming", "student", "family") and when > self.now - 35 * DAY and rng.random() < 0.45:
            tet_day = tet.toordinal() - datetime.date(1970, 1, 1).toordinal()
            if tet_day + 12 <= self.flights.last_day and (origin, user["hometown"]) in self.flights.routes:
                destination, day, stay = user["hometown"], tet_day - rng.randint(2, 9), rng.randint(9, 16)

        back = day + stay if rng.random() < round_trip else None
        outcome = pick(rng, {"PAID": 80, "FAILED": 7, "TIMEOUT": 5, "LINK_TIMEOUT": 3, "SELF_CANCEL": 5, "LATE": 0.4})
        self.book(when, user, group, origin, destination, day, back, seat_class, budget, outcome)
        if outcome != "PAID" and rng.random() < 0.65:              # hỏng lần đầu thì thường đặt lại
            self.at(when + rng.uniform(32, 90) * 60, self.book, user, group, origin, destination, day, back, seat_class, budget, "PAID")
        self.at(self.human_time(when + (1 + rng.expovariate(1 / gap)) * DAY), self.next_trip, user)

    def book(self, when, user, group, origin, destination, day, back, seat_class, budget, outcome, then=None):
        rng = self.rng
        legs = [self.find_flight(when, origin, destination, day, seat_class, len(group), budget)]
        if back is not None and legs[0]:
            legs.append(self.find_flight(when, destination, origin, back, seat_class, len(group), budget, after=legs[0]["arrive"]))
        if None in legs:
            return None

        contact_email = user.get("contact_email", user["email"])
        phone = user["phone"] if rng.random() < 0.88 else "+84" + user["phone"][1:]
        while True:
            code = "".join(rng.choices("ABCDEFGHJKLMNPQRSTUVWXYZ23456789", k=6))
            if not self.db.execute("SELECT 1 FROM bookings WHERE code = ?", (code,)).fetchone():
                break
        booking_id = self.db.execute(
            "INSERT INTO bookings (code, user_id, trip_type, contact_email, contact_phone, created_at) VALUES (?, ?, ?, ?, ?, ?)",
            (code, user["id"], "ROUND_TRIP" if back is not None else "ONE_WAY", contact_email, phone, when)).lastrowid
        booking = {"id": booking_id, "code": code, "user": user, "email": contact_email, "budget": budget}
        passengers = []
        for person in group:
            name = plain(person["name"]).upper() if user.get("is_messy") else person["name"]
            passengers.append((self.db.execute(
                "INSERT INTO passengers (booking_id, title, full_name, birth_date, id_number) VALUES (?, ?, ?, ?, ?)",
                (booking_id, person["title"], name, person["born"], person["identity"])).lastrowid, name))

        items = []
        for flight in legs:
            seats = self.choose_seats(flight, seat_class, len(group))
            price = self.flights.fares[flight["id"], seat_class]
            items += [{"passenger": p, "flight": flight, "seat": s, "class": seat_class, "price": price, "fee": 0, "old": None}
                      for p, s in zip(passengers, seats)]
        issued = self.settle(when, booking, "BOOKING", items, sum(item["price"] for item in items), outcome)
        if then:
            then(when, issued)
        elif issued:
            self.plan_after_sale(when, user, issued)
        return issued

    def settle(self, when, booking, kind, items, amount, outcome):
        """Tạo đơn rồi đi tới trạng thái cuối. Trả về các vé được cấp."""
        rng, user = self.rng, booking["user"]
        order_id = self.db.execute(
            "INSERT INTO orders (booking_id, kind, status, amount, hold_expires_at, created_at, updated_at) VALUES (?, ?, 'HOLD', ?, ?, ?, ?)",
            (booking["id"], kind, amount, when + (HOLD_SECONDS if amount else 0), when, when)).lastrowid
        for item in items:
            seat_id = self.flights.seats[item["flight"]["id"]][item["seat"]][0]
            item["id"] = self.db.execute(
                "INSERT INTO order_items (order_id, passenger_id, flight_id, seat_id, seat_class, fare_price, change_fee, replaces_ticket_id)"
                " VALUES (?, ?, ?, ?, ?, ?, ?, ?)", (order_id, item["passenger"][0], item["flight"]["id"], seat_id, item["class"],
                                                      item["price"], item["fee"], item["old"] and item["old"]["id"])).lastrowid
        first = min((item["flight"] for item in items), key=lambda f: f["depart"])
        trip = (f" {self.cities[first['origin']]} → {self.cities[first['destination']]}, bay {vietnam_time(first['depart'], '%d/%m/%Y')}"
                + (", khứ hồi" if len({item["flight"]["id"] for item in items}) > 1 else ""))

        payment_id, done = None, when
        if amount and outcome not in ("TIMEOUT",) and not (outcome == "SELF_CANCEL" and rng.random() < 0.6):
            link_at = when + rng.randint(6, 150)
            done = min(link_at + int(rng.lognormvariate(4.7, 0.6)) + 25, when + HOLD_SECONDS - 5)
            payment_id = self.db.execute("INSERT INTO payments (order_id, txn_ref, amount, created_at) VALUES (?, ?, ?, ?)",
                                         (order_id, f"{order_id}-{link_at}", amount, link_at)).lastrowid
        elif outcome == "SELF_CANCEL":
            done = when + rng.randint(30, 700)

        if outcome == "PAID":
            if payment_id:
                self.finish_payment(payment_id, "SUCCESS", "00", done)
            self.close_order(order_id, "PAID", done)
            tickets = [self.issue_ticket(done, booking, order_id, when, item, payment_id) for item in items]
            if amount:                                             # đổi miễn phí thì server không tạo thông báo và thư
                self.notify(done, user, "TICKET", f"Thanh toán thành công, đã cấp {len(tickets)} vé{trip} (mã đặt chỗ {booking['code']})")
                self.send_email(done, booking["email"], f"Vé điện tử, mã đặt chỗ {booking['code']}", self.ticket_email(booking, tickets))
            return tickets

        if outcome == "SELF_CANCEL":                               # khách tự hủy: server không tạo thông báo
            self.close_order(order_id, "EXPIRED", done, when + 2 * HOLD_SECONDS if payment_id else None)
            return []
        status, reason = "EXPIRED", "đã hết hạn thanh toán"
        if outcome == "FAILED":
            status, reason = "FAILED", "thanh toán không thành công"
            self.finish_payment(payment_id, "FAILED", pick(rng, PAYMENT_ERRORS), done)
        else:
            done = when + HOLD_SECONDS * (1 if outcome == "TIMEOUT" else 2) + rng.randint(1, 9)
        self.close_order(order_id, status, done)
        self.notify(done, user, "ORDER", f"Đổi vé sang chuyến{trip} (mã đặt chỗ {booking['code']}) {reason}, vé cũ vẫn giữ nguyên"
                    if kind == "CHANGE" else f"Đặt chỗ{trip} (mã đặt chỗ {booking['code']}) {reason}, ghế đã được nhả")
        if outcome == "LATE":                                      # tiền tới sau khi đơn hết hạn: hoàn toàn bộ
            paid = done + rng.randint(60, 900)
            self.finish_payment(payment_id, "SUCCESS", "00", paid)
            self.refund(paid, booking, payment_id, None, amount, 0, "LATE_PAYMENT")
        return []

    def close_order(self, order_id, status, when, verify_deadline=None):
        self.db.execute("UPDATE orders SET status = ?, updated_at = ?, verify_deadline = ? WHERE id = ?", (status, when, verify_deadline, order_id))

    def finish_payment(self, payment_id, status, code, when):
        self.transaction_no += self.rng.randint(1, 900)
        self.db.execute("UPDATE payments SET status = ?, vnp_transaction_no = ?, bank_code = ?, response_code = ?, paid_at = ?,"
                        " ipn_received_at = ? WHERE id = ?", (status, str(self.transaction_no), pick(self.rng, BANKS), code,
                                                              when if status == "SUCCESS" else None, when, payment_id))

    def issue_ticket(self, when, booking, order_id, ordered_at, item, payment_id):
        seat_id = self.flights.set_seat(item["flight"], item["seat"], "SOLD")
        while True:
            number = f"{self.rng.randrange(10 ** 13):013d}"
            if not self.db.execute("SELECT 1 FROM tickets WHERE ticket_no = ?", (number,)).fetchone():
                break
        ticket_id = self.db.execute("INSERT INTO tickets (ticket_no, order_item_id, seat_id, issued_at, updated_at) VALUES (?, ?, ?, ?, ?)",
                                    (number, item["id"], seat_id, when, when)).lastrowid
        old = item["old"]
        ticket = {"id": ticket_id, "number": number, "booking": booking, "status": "ISSUED", "ordered_at": ordered_at,
                  "payment": payment_id or (old and old["payment"]), **{k: item[k] for k in ("passenger", "flight", "seat", "class", "price")}}
        self.tickets[ticket_id] = ticket
        if old:
            self.close_ticket(when, old, "EXCHANGED", ticket_id)
        return ticket

    def close_ticket(self, when, ticket, status, exchanged_to=None):
        ticket["status"] = status
        self.db.execute("UPDATE tickets SET status = ?, exchanged_to = ?, updated_at = ? WHERE id = ?", (status, exchanged_to, when, ticket["id"]))
        self.flights.set_seat(ticket["flight"], ticket["seat"], "AVAILABLE")

    # ---------- Sau khi có vé: hủy, đổi, hãng đổi giờ ----------

    def plan_after_sale(self, when, user, tickets):
        rng, action = self.rng, self.rng.random()
        departs = min(t["flight"]["depart"] for t in tickets)
        moment = self.human_time(when + rng.uniform(0.05, 0.85) * (departs - when))
        if moment <= when + HOLD_SECONDS * 2:
            return
        if action < 0.09:
            chosen = tickets if rng.random() < 0.6 else [rng.choice(tickets)]
            for i, ticket in enumerate(chosen):
                self.at(moment + i * rng.randint(20, 70), self.cancel_ticket, ticket)
        elif action < 0.17:
            chosen = [rng.choice(tickets)] if len(tickets) > 2 else tickets[:1]
            self.at(moment, self.change_ticket, chosen[0], pick(rng, {"PAID": 85, "TIMEOUT": 8, "FAILED": 7}))

    def has_major_change(self, ticket):
        if ticket["flight"]["status"] == "CANCELLED":
            return True
        return any(created >= ticket["ordered_at"] and (kind == "RESCHEDULED" or new - old >= LONG_DELAY)
                   for kind, old, new, created in ticket["flight"].get("events", []))

    def cancel_ticket(self, when, ticket):
        remaining, is_airline = ticket["flight"]["depart"] - when, self.has_major_change(ticket)
        if ticket["status"] != "ISSUED" or remaining <= 0 or (not is_airline and remaining < CANCEL_LEAD[ticket["class"]]):
            return
        fee = 0 if is_airline else REFUND_FEE[ticket["class"]]
        amount = max(0, ticket["price"] - fee)
        # Vé đã đổi: giao dịch gần nhất có thể chỉ là phí đổi, nhỏ hơn tiền hoàn. Bỏ qua để không hoàn quá số đã thu
        paid, refunded = self.db.execute("SELECT p.amount, (SELECT COALESCE(SUM(amount), 0) FROM refunds WHERE payment_id = p.id)"
                                         " FROM payments p WHERE p.id = ?", (ticket["payment"],)).fetchone()
        if refunded + amount > paid:
            return
        self.close_ticket(when, ticket, "REFUNDED")
        if amount:
            self.refund(when, ticket["booking"], ticket["payment"], ticket, amount, fee, "AIRLINE_CHANGE" if is_airline else "USER_CANCEL")

    def refund(self, when, booking, payment_id, ticket, amount, fee, reason):
        rejected = ticket is not None and self.rng.random() < 0.05
        done = when + self.rng.randint(4, 70)
        refund_id = self.db.execute(
            "INSERT INTO refunds (payment_id, ticket_id, amount, fee, reason, status, response_code, created_at, updated_at)"
            " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)", (payment_id, ticket and ticket["id"], amount, fee, reason, "REJECTED" if rejected else "SUCCESS",
                                                    "95" if rejected else "00", when, done)).lastrowid
        self.db.execute("UPDATE refunds SET request_id = ? WHERE id = ?", (f"RF{refund_id}", refund_id))
        if ticket is None:
            reference = self.db.execute("SELECT txn_ref FROM payments WHERE id = ?", (payment_id,)).fetchone()[0]
            message = f"Giao dịch {reference} (mã đặt chỗ {booking['code']}) đã được hoàn {amount} đ do thanh toán đến sau khi đơn hết hạn"
        else:
            status = "REFUND_REJECTED" if rejected else "REFUNDED"
            self.db.execute("UPDATE tickets SET status = ?, updated_at = ? WHERE id = ?", (status, done, ticket["id"]))
            ticket["status"] = status
            message = (f"Yêu cầu hoàn tiền vé {ticket['number']} ({amount} đ) bị VNPAY từ chối" if rejected
                       else f"Vé {ticket['number']} đã được hoàn {amount} đ về phương thức thanh toán")
        self.notify(done, booking["user"], "REFUND", message, ticket_id=ticket and ticket["id"])

    def change_ticket(self, when, ticket, outcome="PAID"):
        flight, is_airline = ticket["flight"], self.has_major_change(ticket)
        if ticket["status"] != "ISSUED" or flight["depart"] - when < (600 if is_airline else MIN_LEAD):
            return
        for shift in self.rng.sample([-2, -1, 1, 1, 2, 3, 5, 0], 8):
            new = self.find_flight(when, flight["origin"], flight["destination"], day_of(flight["depart"]) + shift, ticket["class"], 1,
                                   ticket["booking"]["budget"], exclude=flight["id"])
            if new and self.is_trip_in_order(ticket, new):
                break
        else:
            return
        price = self.flights.fares[new["id"], ticket["class"]]
        fee = 0 if is_airline else CHANGE_FEE[ticket["class"]]
        amount = 0 if is_airline else fee + max(0, price - ticket["price"])
        item = {"passenger": ticket["passenger"], "flight": new, "seat": self.choose_seats(new, ticket["class"], 1)[0], "class": ticket["class"],
                "price": price, "fee": fee, "old": ticket}
        self.settle(when, ticket["booking"], "CHANGE", [item], amount, outcome if amount else "PAID")

    def is_trip_in_order(self, ticket, new):
        """Khứ hồi: người dùng không đổi chiều đi sang sau chiều về."""
        for other in self.tickets.values():
            if other["booking"] is ticket["booking"] and other["passenger"] == ticket["passenger"] and other is not ticket \
                    and other["status"] == "ISSUED":
                is_before = other["flight"]["depart"] < ticket["flight"]["depart"]
                if (is_before and new["depart"] <= other["flight"]["arrive"]) or (not is_before and new["arrive"] >= other["flight"]["depart"]):
                    return False
        return True

    def airline_change(self, when, kind, flight):
        rng = self.rng
        kind = kind or pick(rng, {"DELAYED": 75, "RESCHEDULED": 15, "CANCELLED": 10})
        sold = collections.defaultdict(list)
        for ticket in self.tickets.values():
            if ticket["status"] == "ISSUED":
                sold[ticket["flight"]["id"]].append(ticket)
        if flight is None:
            horizon = {"DELAYED": 1.5, "RESCHEDULED": 14, "CANCELLED": 8}[kind] * DAY
            options = [f for f in map(self.flights.info.get, sold) if when + 4 * HOUR < f["depart"] < when + horizon and not f.get("events")
                       and f["status"] == "SCHEDULED"
                       and all(t["booking"]["user"]["username"] != MAIN_USERNAME for t in sold[f["id"]])]
            if not options:
                return
            options.sort(key=lambda f: -len(sold[f["id"]]))
            flight = rng.choice(options[:6])
        old = flight["depart"]
        if kind == "DELAYED":
            shift = rng.choice((30, 45, 45, 60, 75, 90, 120, 200)) * 60
        else:
            shift = rng.choice((-90, -60, 75, 120, 150, 210)) * 60
        new, reason = (0 if kind == "CANCELLED" else old + shift), rng.choice(REASONS[kind])
        if new and self.db.execute("SELECT 1 FROM flights WHERE flight_no = ? AND depart_at = ?", (flight["number"], new)).fetchone():
            return
        self.apply_change(when, flight, kind, new, reason, sold[flight["id"]])

    def apply_change(self, when, flight, kind, new, reason, tickets):
        rng, old = self.rng, flight["depart"]
        self.db.execute("INSERT INTO flight_events (flight_id, kind, old_depart_at, new_depart_at, reason, created_at) VALUES (?, ?, ?, ?, ?, ?)",
                        (flight["id"], kind, old, new or None, reason, when))
        if new:
            flight["arrive"] += new - old
            flight["depart"] = new
        flight["status"] = kind
        flight.setdefault("events", []).append((kind, old, new, when))
        self.db.execute("UPDATE flights SET status = ?, depart_at = ?, arrive_at = ? WHERE id = ?", (kind, flight["depart"], flight["arrive"], flight["id"]))

        old_text, new_text = vietnam_time(old, "%H:%M %d/%m/%Y"), vietnam_time(new, "%H:%M %d/%m/%Y")
        message = {"DELAYED": f"Chuyến {flight['number']} bị hoãn: giờ đi mới {new_text} (giờ cũ {old_text}). Lý do: {reason}",
                   "RESCHEDULED": f"Chuyến {flight['number']} đổi giờ đi từ {old_text} sang {new_text}. Lý do: {reason}",
                   "CANCELLED": f"Chuyến {flight['number']} (giờ đi {old_text}) đã bị hủy. Lý do: {reason}"}[kind]
        told = set()
        for ticket in tickets:
            user, email = ticket["booking"]["user"], ticket["booking"]["email"]
            if user["id"] not in told:
                self.notify(when, user, "FLIGHT", message, flight_id=flight["id"])
            if (user["id"], email) not in told:
                self.send_email(when, email, f"Thay đổi chuyến bay {flight['number']}", message)
            told |= {user["id"], (user["id"], email)}
            if self.has_major_change(ticket) and user["username"] != MAIN_USERNAME:
                choice = rng.random()
                reply_at = when + rng.uniform(0.2, 0.6) * min(flight["depart"] - when, 30 * HOUR)
                if choice < (0.45 if kind == "CANCELLED" else 0.2):
                    self.at(reply_at, self.cancel_ticket, ticket)
                elif choice < (0.9 if kind == "CANCELLED" else 0.45):
                    self.at(reply_at, self.change_ticket, ticket)

    # ---------- Thông báo và thư ----------

    def notify(self, when, user, kind, message, flight_id=None, ticket_id=None):
        self.db.execute("INSERT INTO notifications (user_id, kind, message, flight_id, ticket_id, created_at) VALUES (?, ?, ?, ?, ?, ?)",
                        (user["id"], kind, message, flight_id, ticket_id, when))
        user.setdefault("notified", []).append(self.db.execute("SELECT last_insert_rowid()").fetchone()[0])
        self.notified_users = getattr(self, "notified_users", {})
        self.notified_users[user["id"]] = user

    def mark_notifications_read(self):
        for user in self.notified_users.values():
            is_careful = user["username"] == MAIN_USERNAME or self.rng.random() < 0.7
            for notification_id in user["notified"]:
                created = self.db.execute("SELECT created_at FROM notifications WHERE id = ?", (notification_id,)).fetchone()[0]
                read_at = int(created + self.rng.lognormvariate(7.5, 1.8) + 5)
                if read_at < self.now - 60 and self.rng.random() < (1 if user["username"] == MAIN_USERNAME else 0.94 if is_careful else 0.3):
                    self.db.execute("UPDATE notifications SET read_at = ? WHERE id = ?", (read_at, notification_id))
        # Tài khoản chính luôn có tin mới để demo
        self.db.execute("UPDATE notifications SET read_at = NULL WHERE user_id = (SELECT id FROM users WHERE username = ?) AND created_at > ?",
                        (MAIN_USERNAME, self.now - 2 * DAY))

    def send_email(self, when, email, subject, body):
        self.db.execute("INSERT INTO email_outbox (to_email, subject, body, status, attempts, next_try_at, created_at)"
                        " VALUES (?, ?, ?, 'SENT', 1, ?, ?)", (email, subject, body, when + 60 + self.rng.randint(1, 6), when))

    @staticmethod
    def ticket_email(booking, tickets):
        body = f"Cảm ơn bạn đã đặt vé. Mã đặt chỗ: {booking['code']}\n\n"
        for t in tickets:
            f = t["flight"]
            body += (f"Vé {t['number']} - {t['passenger'][1]}\n  Chuyến {f['number']}, {f['origin']} -> {f['destination']}, khởi hành"
                     f" {vietnam_time(f['depart'], '%d/%m/%Y %H:%M')} (giờ Việt Nam)\n  Ghế {t['seat']}, hạng {t['class']}\n\n")
        return body

    # ---------- Tài khoản chính để demo: có đủ mọi tình huống ----------

    def plan_main_user(self):
        today = day_of(self.now)
        moment = lambda days_ago, hour, minute: (today - days_ago) * DAY - VIETNAM_OFFSET + hour * HOUR + minute * 60

        def start(when):
            me = {"title": "MS", "name": "Trần Ngọc Anh", "born": "1995-08-17", "identity": "039195274816"}
            user = self.insert_user(when, me, MAIN_USERNAME, "ngocanh.tran95@gmail.example", "full")
            husband = {"title": "MR", "name": "Lê Hoàng Phúc", "born": "1992-03-05", "identity": "053092618340"}
            child = {"title": "MS", "name": "Lê Bảo Ngân", "born": "2020-11-22", "identity": "039320507213"}
            user.update(persona="family", companions=[husband, child], home="HAN", hometown="VII")
            if self.main_email:
                user["contact_email"] = self.main_email
            family = [me, husband, child]
            cancel = lambda at, tickets: tickets and self.at(at + 2 * DAY + 3 * HOUR, self.cancel_ticket, tickets[-1])
            change = lambda at, tickets: tickets and self.at(at + DAY + 5 * HOUR, self.change_ticket, tickets[0])
            postpone = lambda at, tickets: tickets and self.at(self.now - 7 * HOUR, self.postpone, tickets[0]["flight"])
            keep = lambda at, tickets: None
            # (giờ đặt, khách, tuyến, ngày đi, ngày về, hạng, kết quả, việc tiếp theo)
            for at, group, origin, target, day, back, seat_class, outcome, then in [
                    (moment(61, 20, 14), [me], "HAN", "DAD", today - 54, None, "ECONOMY", "PAID", keep),
                    (moment(44, 21, 37), family, "HAN", "PQC", today - 31, today - 27, "ECONOMY", "PAID", keep),
                    (moment(24, 12, 8), [me], "HAN", "SGN", today - 20, today - 18, "BUSINESS", "PAID", keep),
                    (moment(15, 9, 22), [me, husband], "HAN", "HUI", today + 16, today + 19, "ECONOMY", "PAID", cancel),
                    (moment(11, 22, 5), [me], "HAN", "SGN", today + 9, None, "ECONOMY", "PAID", change),
                    (moment(8, 20, 41), family, "HAN", "CXR", today + 24, today + 28, "ECONOMY", "FAILED", keep),
                    (moment(8, 21, 26), family, "HAN", "CXR", today + 24, today + 28, "ECONOMY", "PAID", keep),
                    (moment(5, 13, 2), [me], "HAN", "DLI", today + 12, None, "ECONOMY", "SELF_CANCEL", keep),
                    (moment(4, 19, 50), [me, husband], "HAN", "SGN", today + 4, today + 6, "ECONOMY", "PAID", postpone),
                    (moment(2, 23, 11), [me], "HAN", "DAD", today + 30, None, "ECONOMY", "TIMEOUT", keep)]:
                self.at(at, self.book, user, group, origin, target, day, back, seat_class, "normal", outcome, then)

        self.at(moment(62, 19, 48), start)

    def postpone(self, when, flight):
        """Đổi giờ một chuyến sắp bay của tài khoản chính: demo được hoàn 100% hoặc đổi miễn phí."""
        if flight["status"] == "SCHEDULED":
            self.apply_change(when, flight, "RESCHEDULED", flight["depart"] + 75 * 60, "Điều chỉnh lịch khai thác",
                              [t for t in self.tickets.values() if t["flight"] is flight and t["status"] == "ISSUED"])


CHECKS = {
    "khóa ngoại sai": "SELECT COUNT(*) FROM pragma_foreign_key_check",
    "ghế SOLD không có vé": "SELECT COUNT(*) FROM seats s WHERE status = 'SOLD' AND NOT EXISTS (SELECT 1 FROM tickets t WHERE t.seat_id = s.id AND t.status = 'ISSUED')",
    "vé hiệu lực mà ghế chưa SOLD": "SELECT COUNT(*) FROM tickets t JOIN seats s ON s.id = t.seat_id WHERE t.status = 'ISSUED' AND s.status <> 'SOLD'",
    "đơn PAID thiếu vé": "SELECT COUNT(*) FROM orders o JOIN order_items i ON i.order_id = o.id LEFT JOIN tickets t ON t.order_item_id = i.id WHERE (o.status = 'PAID') <> (t.id IS NOT NULL)",
    "đơn PAID sai số tiền đã thu": "SELECT COUNT(*) FROM orders o WHERE o.status = 'PAID' AND o.amount > 0 AND o.amount <> (SELECT COALESCE(SUM(amount), 0) FROM payments p WHERE p.order_id = o.id AND p.status = 'SUCCESS')",
    "hoàn nhiều hơn đã thu": "SELECT COUNT(*) FROM (SELECT p.amount a, SUM(r.amount) b FROM refunds r JOIN payments p ON p.id = r.payment_id GROUP BY p.id) WHERE b > a",
    "ghế khác chuyến với vé": "SELECT COUNT(*) FROM order_items i JOIN seats s ON s.id = i.seat_id WHERE s.flight_id <> i.flight_id OR s.seat_class <> i.seat_class",
    "đặt sau giờ bay": "SELECT COUNT(*) FROM orders o JOIN order_items i ON i.order_id = o.id JOIN flights f ON f.id = i.flight_id WHERE o.created_at >= f.depart_at",
}


def main():
    parser = argparse.ArgumentParser(description="Thêm người dùng mẫu để demo")
    parser.add_argument("--db", default="build/flight.db")
    parser.add_argument("--users", type=int, default=1200)
    parser.add_argument("--password", default=DEFAULT_PASSWORD, help="mật khẩu chung của các tài khoản mẫu")
    parser.add_argument("--main-email", help=f"email thật của bạn, nhận thư về các vé của tài khoản {MAIN_USERNAME}")
    parser.add_argument("--seed", type=int, default=2026)
    args = parser.parse_args()
    if not pathlib.Path(args.db).is_file():
        sys.exit(f"Không thấy {args.db}: chạy make db trước.")
    if args.users < 1 or not 8 <= len(args.password) <= 128 or not all("!" <= c <= "~" for c in args.password):
        sys.exit("Cần ít nhất 1 người dùng và mật khẩu 8 đến 128 ký tự không dấu, không khoảng trắng.")

    db = sqlite3.connect(args.db, timeout=10, isolation_level=None)
    db.execute("PRAGMA foreign_keys = ON")
    if db.execute("SELECT 1 FROM users WHERE username = ?", (MAIN_USERNAME,)).fetchone():
        sys.exit(f"Database đã có người dùng mẫu (tài khoản {MAIN_USERNAME}), không thêm lần nữa.")
    before = {name: db.execute(sql).fetchone()[0] for name, sql in CHECKS.items()}
    backup_path = pathlib.Path(args.db).with_name(f"{pathlib.Path(args.db).stem}-before-demo-{time.strftime('%Y%m%d-%H%M%S')}.db")
    with sqlite3.connect(backup_path) as backup:
        db.backup(backup)
    print(f"Đã sao lưu database cũ vào {backup_path}")

    db.execute("BEGIN IMMEDIATE")
    try:
        simulation = Simulation(db, random.Random(args.seed), int(time.time()), args.users, args.password, args.main_email)
        simulation.run()
        for name, sql in CHECKS.items():
            count = db.execute(sql).fetchone()[0]
            if count > before[name]:
                raise RuntimeError(f"dữ liệu sinh ra bị lỗi: {name} ({count - before[name]} dòng)")
        db.execute("COMMIT")
    except BaseException:
        db.execute("ROLLBACK")
        print("Có lỗi, database giữ nguyên như cũ.", file=sys.stderr)
        raise

    print(f"Đã thêm {simulation.flights.created} chuyến bay trong quá khứ. Tổng số dòng hiện có:")
    for table in ("users", "bookings", "passengers", "orders", "tickets", "payments", "refunds", "flight_events", "notifications"):
        print(f"  {table:<14}{db.execute(f'SELECT COUNT(*) FROM {table}').fetchone()[0]}")
    print(f"Đăng nhập bằng {MAIN_USERNAME} / {args.password} (mọi tài khoản mẫu dùng chung mật khẩu này). Vài tài khoản nhiều vé khác:")
    for username, name, count in db.execute(
            "SELECT u.username, u.full_name, COUNT(*) FROM users u JOIN bookings b ON b.user_id = u.id WHERE u.username <> ?"
            " AND u.full_name IS NOT NULL GROUP BY u.id ORDER BY 3 DESC, u.id LIMIT 5", (MAIN_USERNAME,)):
        print(f"  {username:<24}{name}, {count} lần đặt")
    db.close()


if __name__ == "__main__":
    main()
