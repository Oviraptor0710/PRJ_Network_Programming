#!/usr/bin/env python3
"""Kiểm thử chịu tải: tự chạy server trên database riêng, giả lập nhiều client TCP rồi in bảng số liệu.

Chạy từ thư mục gốc của dự án (chỉ cần Python 3, không cần cài thêm gói):

  python3 tests/load_test.py                             các mức mặc định, mỗi mức 30 giây
  python3 tests/load_test.py --clients 64,500 --duration 60
  python3 tests/load_test.py --clients 500 --journal delete   tắt WAL để so sánh
  python3 tests/load_test.py --repeat 3              mỗi mức đo 3 lần, bảng cuối lấy trung vị
  python3 tests/load_test.py --scenario race --clients 64   mọi client cùng đặt một ghế
  python3 tests/load_test.py --scenario recovery --clients 1000   đo thời gian phục hồi sau quá tải

Mọi file nằm trong build/load_test/; không đụng tới build/flight.db, không gửi email và không gọi VNPAY:
sau mỗi lệnh PAY, script đóng vai VNPAY và tự gửi IPN đã ký bằng khóa thử tới cổng HTTP của server.
Mỗi lần chạy lưu hai file cùng tên: result-<ngày>-<giờ>.md là báo cáo như trên terminal, .json là số liệu đầy đủ.

Cách tính:
- Mỗi client làm tuần tự: gửi một lệnh, chờ đủ phản hồi, nghỉ rồi gửi lệnh tiếp.
- Độ trễ gồm cả yêu cầu lỗi; yêu cầu quá thời gian chờ được tính bằng đúng thời gian chờ,
  để server quá tải không làm số liệu trông đẹp hơn.
- Chờ khóa ghi là thời gian server chạy BEGIN IMMEDIATE, đo ngay trong server (server/core/db.c), gồm cả việc nền.
- Thời gian phục hồi tính từ lúc các client dư rời đi đến giây đầu tiên mà từ đó RECOVERY_STABLE_SECONDS giây liền
  đều bình thường: BOOK, PAY, IPN không lỗi và 95% không chậm hơn ngưỡng (xem recovery_summary).
- Chỉ tính yêu cầu gửi trong khoảng đo (sau --warmup). LOGIN và kết nối được tính ở giai đoạn vào.
"""

import argparse
import asyncio
import collections
import hashlib
import hmac
import json
import multiprocessing
import os
import random
import resource
import shlex
import signal
import socket
import sqlite3
import statistics
import subprocess
import sys
import threading
import time
import urllib.parse

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(ROOT, "build", "load_test")
SERVER = os.path.join(ROOT, "build", "server_load")
PASSWORD = "matkhau123"
PBKDF2_ITERATIONS = 100000      # khớp server/modules/auth/auth.c
RECONNECT_SECONDS = 1
WRITE_COMMANDS = ("BOOK", "PAY", "IPN")     # các lệnh cần khóa ghi, bị ảnh hưởng rõ nhất khi quá tải
RECOVERY_STABLE_SECONDS = 5     # số giây liền phải bình thường mới coi là đã phục hồi
RECOVERY_MIN_LIMIT_MS = 100     # ngưỡng không thấp hơn mức này, kẻo dao động vài ms bị coi là chưa phục hồi
SQLITE_BUSY = 5                 # mã SQLite khi hết thời gian chờ khóa
VNPAY_TMN_CODE, VNPAY_HASH_SECRET = "LOADTEST", "load-test-secret"    # khóa thử, không gọi VNPAY thật

# Nhóm mã phản hồi (docs/protocol.md mục 6.3)
OK, BUSINESS, SERVER_ERROR, FULL, SCRIPT, TIMEOUT, CUT, ABANDONED = (
    "ok", "business", "server_error", "full", "script", "timeout", "cut", "abandoned")
# ABANDONED: client tự rời đi khi đang chờ (kịch bản recovery), không phải lỗi của server
BUSINESS_CODES = {220, 221}     # ghế đã có người, hết ghế: server làm đúng
SERVER_ERROR_CODES = {900, 901}


def classify(code):
    if 100 <= code < 200:
        return OK
    if code in BUSINESS_CODES:
        return BUSINESS
    if code in SERVER_ERROR_CODES:
        return SERVER_ERROR
    if code == 903:
        return FULL
    return SCRIPT


# ---------- Client giả lập ----------

class ConnectionCut(Exception):
    pass


class Connection(asyncio.Protocol):
    """Ghép dòng, gom RES + n dòng ROW thành một phản hồi, bỏ qua PUSH."""

    def __init__(self):
        self.buffer = b""
        self.transport = None
        self.closed = False
        self.rejected_full = False
        self.last_id = 0
        self.waiting_id = None
        self.future = None
        self.late_commands = {}     # yêu cầu đã quá thời gian chờ: id -> tên lệnh
        self.late_orders = []       # đơn từ phản hồi BOOK đến muộn
        self.header = None
        self.rows_left = 0

    def connection_made(self, transport):
        self.transport = transport
        transport.get_extra_info("socket").setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def data_received(self, data):
        lines = (self.buffer + data).split(b"\n")
        self.buffer = lines.pop()
        for line in lines:
            if line.startswith(b"ROW|"):
                self.rows_left -= 1
                if self.rows_left == 0:
                    self.finish(self.header)
            elif line.startswith(b"RES|"):
                fields = line.split(b"|")
                self.rows_left = int(fields[4]) if fields[2] == b"101" else 0
                self.header = fields
                if self.rows_left == 0:
                    self.finish(fields)

    def finish(self, fields):
        request_id, code = int(fields[1]), int(fields[2])
        if code == 903:
            self.rejected_full = True
        if request_id == self.waiting_id and not self.future.done():
            self.future.set_result((time.perf_counter(), code, fields))
        elif self.late_commands.pop(request_id, None) == "BOOK" and code == 101:
            self.late_orders.append(fields[6].decode())

    def connection_lost(self, error):
        self.closed = True
        if self.future is not None and not self.future.done():
            self.future.set_exception(ConnectionCut())


class Worker:
    """Một tiến trình, chạy nhiều client bằng asyncio."""

    def __init__(self, options, first, count, shared):
        self.options = options
        self.first = first
        self.count = count
        self.shared = shared
        self.random = random.Random(options["seed"] + first)
        self.records = []           # (lệnh, lúc gửi, lúc xong, nhóm kết quả, mã)
        self.connects = []          # thời gian kết nối (giây)
        self.events = collections.Counter()

    async def request(self, connection, command, *fields):
        if connection.closed:
            raise ConnectionCut()
        connection.last_id += 1
        request_id = connection.last_id
        connection.waiting_id = request_id
        connection.future = asyncio.get_running_loop().create_future()
        line = "|".join([command, str(request_id), *map(str, fields)]) + "\n"
        start = time.perf_counter()
        connection.transport.write(line.encode())
        try:
            end, code, reply = await asyncio.wait_for(connection.future, self.options["timeout"])
        except asyncio.TimeoutError:
            connection.late_commands[request_id] = command
            self.records.append((command, start, start + self.options["timeout"], TIMEOUT, 0))
            return 0, None
        except ConnectionCut:
            self.records.append((command, start, time.perf_counter(), CUT, 0))
            raise
        except asyncio.CancelledError:
            self.records.append((command, start, time.perf_counter(), ABANDONED, 0))
            raise
        self.records.append((command, start, end, classify(code), code))
        return code, reply

    async def enter(self, index):
        """Kết nối, HELLO, LOGIN. Trả None nếu không vào được."""
        start = time.perf_counter()
        try:
            _, connection = await asyncio.wait_for(
                asyncio.get_running_loop().create_connection(Connection, "127.0.0.1", self.options["port"]),
                self.options["timeout"])
        except (OSError, asyncio.TimeoutError):
            self.events["connect_failed"] += 1
            return None
        try:
            code, _ = await self.request(connection, "HELLO", 1, "load")
        except ConnectionCut:
            code = -1
        if code != 100:
            if connection.rejected_full:
                self.events["full"] += 1
            else:
                # Server đóng ngay sau 903 nên dòng 903 có thể bị mất; không đoán, đếm riêng
                self.events["closed_before_hello" if code == -1 else "connect_failed"] += 1
            connection.transport.abort()
            return None
        # Tính đến lúc HELLO xong: bắt tay TCP xong chưa có nghĩa là server đã nhận client
        self.connects.append(time.perf_counter() - start)
        try:
            code, _ = await self.request(connection, "LOGIN", "load%05d" % index, PASSWORD)
        except ConnectionCut:
            self.events["cut"] += 1
            code = -1
        if code != 100:
            self.events["login_failed"] += 1
            connection.transport.abort()
            return None
        return connection

    async def book(self, connection, flight_id, seat=""):
        return await self.request(connection, "BOOK", "ECONOMY", "load@example.com", "0900000000", flight_id, "", 1,
                                  "MR", "Khach Thu Tai", "2000-01-01", "001204000123", seat, "")

    async def pause(self):
        think = self.options["think"]
        await asyncio.sleep(self.random.uniform(0.5 * think, 1.5 * think))

    async def step(self, connection, unpaid):
        """Một hành động: 65% SEARCH, 15% SEATMAP, 10% PING, 10% đặt vé (BOOK, PAY rồi IPN)."""
        unpaid += connection.late_orders
        connection.late_orders.clear()
        dice = self.random.random()
        if not unpaid and dice < 0.65:
            origin, destination, day = self.random.choice(self.options["routes"])
            await self.request(connection, "SEARCH", origin, destination, day, "", 1, "ECONOMY", "PRICE", "")
        elif not unpaid and dice < 0.80:
            await self.request(connection, "SEATMAP", self.random.choice(self.options["flights"]), "ECONOMY")
        elif not unpaid and dice < 0.90:
            await self.request(connection, "PING")
        else:
            if not unpaid:
                code, reply = await self.book(connection, self.random.choice(self.options["flights"]))
                if code != 101:
                    return
                unpaid.append(reply[6].decode())
                await self.pause()
            # Lỗi hệ thống hay quá thời gian chờ thì giữ đơn lại để trả tiền lần sau
            code, reply = await self.request(connection, "PAY", unpaid[0])
            if code == 100 and not await self.send_ipn(reply[4].decode()):
                return
            if code not in (0, 900, 901):
                unpaid.pop(0)

    async def send_ipn(self, link):
        """Báo thanh toán thành công cho link vừa nhận, như máy chủ VNPAY. Trả True nếu server đã ghi nhận."""
        # Trong giao thức, '%' của link được thoát thành %25 nên phải giải mã một lần trước khi tách tham số
        asked = dict(urllib.parse.parse_qsl(urllib.parse.urlsplit(urllib.parse.unquote(link)).query))
        query = urllib.parse.urlencode(sorted({
            "vnp_Amount": asked["vnp_Amount"], "vnp_BankCode": "NCB", "vnp_ResponseCode": "00",
            "vnp_TmnCode": VNPAY_TMN_CODE, "vnp_TransactionNo": "14000001", "vnp_TransactionStatus": "00",
            "vnp_TxnRef": asked["vnp_TxnRef"]}.items()))
        signature = hmac.new(VNPAY_HASH_SECRET.encode(), query.encode(), hashlib.sha512).hexdigest()
        request = "GET /vnpay/ipn?%s&vnp_SecureHash=%s HTTP/1.1\r\nHost: localhost\r\n\r\n" % (query, signature)

        async def exchange():
            reader, writer = await asyncio.open_connection("127.0.0.1", self.options["http_port"])
            try:
                writer.write(request.encode())
                return await reader.read()
            finally:
                writer.close()

        start = time.perf_counter()
        try:
            body = await asyncio.wait_for(exchange(), self.options["timeout"])
        except asyncio.TimeoutError:
            self.records.append(("IPN", start, start + self.options["timeout"], TIMEOUT, 0))
            return False
        except OSError:
            self.records.append(("IPN", start, time.perf_counter(), CUT, 0))
            return False
        except asyncio.CancelledError:
            self.records.append(("IPN", start, time.perf_counter(), ABANDONED, 0))
            raise
        is_ok = b'"RspCode":"00"' in body
        self.records.append(("IPN", start, time.perf_counter(), OK if is_ok else SERVER_ERROR, 100 if is_ok else 900))
        return is_ok

    async def wait_for_start(self):
        while self.shared["start"].value == 0:
            await asyncio.sleep(0.05)
        await asyncio.sleep(max(0.0, self.shared["start"].value - time.perf_counter()))

    def add_alive(self, amount):
        with self.shared["alive"].get_lock():
            self.shared["alive"].value += amount

    async def client(self, index, entered):
        await asyncio.sleep(max(0.0, self.options["ramp_start"]
                                + self.options["ramp"] * index / self.options["clients"] - time.perf_counter()))
        connection = await self.enter(index)
        entered.release()
        if connection is None:
            return
        self.add_alive(1)
        unpaid = []
        await self.wait_for_start()
        if self.options["scenario"] == "race":
            try:
                await self.book(connection, self.options["race_flight"], self.options["race_seat"])
            except ConnectionCut:
                self.events["cut"] += 1
            self.add_alive(-1)
            connection.transport.abort()
            return

        end = self.shared["start"].value + self.options["warmup"] + self.options["duration"]
        if self.options["scenario"] == "recovery":
            overload_end = end + self.options["duration"]
            if index >= self.options["base_clients"]:
                # Client dư: đã đăng nhập sẵn, chỉ gửi lệnh trong lúc quá tải rồi rời đi ngay, kể cả khi đang chờ
                await asyncio.sleep(max(0.0, end - time.perf_counter()))
                try:
                    await asyncio.wait_for(self.work(connection, index, unpaid, overload_end),
                                           max(0.0, overload_end - time.perf_counter()))
                except asyncio.TimeoutError:
                    pass
                return
            end = overload_end + self.options["recovery"]
        await self.work(connection, index, unpaid, end)

    async def work(self, connection, index, unpaid, end):
        """Gửi lệnh liên tục đến lúc end, rồi đóng kết nối."""
        try:
            await asyncio.sleep(self.random.uniform(0, self.options["think"]))
            while time.perf_counter() < end:
                try:
                    await self.step(connection, unpaid)
                    await self.pause()
                except ConnectionCut:
                    # Bị ngắt giữa chừng: đếm rồi vào lại như người dùng thật
                    self.events["cut"] += 1
                    self.add_alive(-1)
                    connection = None
                    await asyncio.sleep(RECONNECT_SECONDS)
                    connection = await self.enter(index)
                    if connection is None:
                        return
                    self.add_alive(1)
        finally:
            if connection is not None:
                self.add_alive(-1)
                connection.transport.abort()

    async def main(self):
        entered = asyncio.Semaphore(0)
        tasks = [asyncio.create_task(self.client(i, entered)) for i in range(self.first, self.first + self.count)]
        for _ in tasks:
            await entered.acquire()
        self.shared["ready"].release()
        await asyncio.gather(*tasks)


def run_worker(options, first, count, shared, pipe):
    signal.signal(signal.SIGINT, signal.SIG_IGN)
    worker = Worker(options, first, count, shared)
    asyncio.run(worker.main())
    pipe.send((worker.records, worker.connects, worker.events))
    pipe.close()


# ---------- Database và server ----------

def create_database(path, client_count, journal):
    for suffix in ("", "-journal", "-wal", "-shm"):
        if os.path.exists(path + suffix):
            os.remove(path + suffix)
    db = sqlite3.connect(path)
    for name in ("schema.sql", "seed.sql"):
        with open(os.path.join(ROOT, "db", name), encoding="utf-8") as file:
            db.executescript(file.read())
    # Thêm thẳng tài khoản, dùng chung salt nên chỉ băm một lần; server vẫn băm đủ ở mỗi LOGIN
    salt = b"load-test-salt-1"
    password_hash = hashlib.pbkdf2_hmac("sha256", PASSWORD.encode(), salt, PBKDF2_ITERATIONS, 32)
    db.executemany(
        "INSERT INTO users (username, email, password_hash, password_salt, created_at) VALUES (?, ?, ?, ?, ?)",
        [("load%05d" % i, "load%05d@example.com" % i, password_hash, salt, int(time.time()))
         for i in range(client_count)])
    db.commit()
    # Bỏ chuyến trong 24 giờ tới: gần giờ bay thì không đặt được (mã 211)
    soon = int(time.time()) + 86400
    flights = [row[0] for row in db.execute("SELECT id FROM flights WHERE depart_at > ?", (soon,))]
    routes = db.execute("SELECT DISTINCT origin, destination, date(depart_at, 'unixepoch', '+7 hours') "
                        "FROM flights WHERE depart_at > ?", (soon,)).fetchall()
    seat = db.execute("SELECT flight_id, seat_no FROM seats WHERE seat_class = 'ECONOMY' AND flight_id = ? LIMIT 1",
                      (flights[0],)).fetchone()
    # Không chọn thì giữ chế độ do db/schema.sql đặt, tức đúng như server thật
    mode = db.execute("PRAGMA journal_mode" + (" = " + journal if journal else "")).fetchone()[0]
    db.close()
    return flights, routes, seat, mode


def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def start_server(db_path, log_path):
    port, http_port = free_port(), free_port()
    env = {key: value for key, value in os.environ.items() if not key.startswith("SMTP_")}
    env.update(DB_PATH=db_path, LOG_FILE=log_path, HOLD_SECONDS="900", HTTP_PORT=str(http_port),
               VNPAY_TMN_CODE=VNPAY_TMN_CODE, VNPAY_HASH_SECRET=VNPAY_HASH_SECRET,
               VNPAY_RETURN_URL="http://localhost:%d/vnpay/return" % http_port,
               VNPAY_QUERY_URL="http://127.0.0.1:1/query", VNPAY_REFUND_URL="http://127.0.0.1:1/refund")
    server = subprocess.Popen([SERVER, str(port)], env=env, cwd=ROOT, stdout=subprocess.DEVNULL)
    for _ in range(100):
        # Đọc /proc thay vì kết nối thử, để không tạo thêm client
        with open("/proc/net/tcp") as file:
            if any(line.split()[1].endswith(":%04X" % port) and line.split()[3] == "0A" for line in file.readlines()[1:]):
                return server, port, http_port
        if server.poll() is not None:
            break
        time.sleep(0.05)
    server.kill()
    sys.exit("Server không chạy được, xem " + log_path)


# ---------- Số liệu hạ tầng ----------

def cpu_seconds(pid):
    with open("/proc/%d/stat" % pid) as file:
        fields = file.read().rsplit(")", 1)[1].split()
    return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")


def tcp_counters():
    """Bộ đếm của nhân Linux, tính cho cả máy chứ không riêng server."""
    result = {}
    for path in ("/proc/net/snmp", "/proc/net/netstat"):
        with open(path) as file:
            lines = file.read().splitlines()
        for names, values in zip(lines[::2], lines[1::2]):
            result.update(zip(names.split()[1:], values.split()[1:]))
    return {name: int(result.get(name, 0)) for name in ("RetransSegs", "ListenOverflows")}


class Sampler(threading.Thread):
    """Mỗi giây ghi một lần: CPU, bộ nhớ, luồng, file mở, ghi đĩa của server và số client còn sống."""

    def __init__(self, server_pid, worker_pids, alive):
        super().__init__(daemon=True)
        self.server_pid, self.worker_pids, self.alive = server_pid, worker_pids, alive
        self.samples = []
        self.stopping = threading.Event()

    def read(self):
        status = {}
        with open("/proc/%d/status" % self.server_pid) as file:
            for line in file:
                key, _, value = line.partition(":")
                status[key] = value
        with open("/proc/%d/io" % self.server_pid) as file:
            io = dict(line.split(": ") for line in file)
        workers = []
        for pid in self.worker_pids:
            try:
                workers.append(cpu_seconds(pid))
            except OSError:
                workers.append(None)    # tiến trình client đã xong
        return {"time": time.perf_counter(), "cpu": cpu_seconds(self.server_pid), "workers": workers,
                "rss_mb": int(status["VmRSS"].split()[0]) / 1024, "threads": int(status["Threads"]),
                "files": len(os.listdir("/proc/%d/fd" % self.server_pid)),
                "written": int(io["write_bytes"]), "alive": self.alive.value}

    def run(self):
        try:
            previous = self.read()
            while not self.stopping.wait(1):
                now = self.read()
                seconds = now["time"] - previous["time"]
                self.samples.append({
                    "time": now["time"], "alive": now["alive"], "threads": now["threads"], "files": now["files"],
                    "rss_mb": round(now["rss_mb"], 1),
                    "cpu_percent": round(100 * (now["cpu"] - previous["cpu"]) / seconds, 1),
                    "disk_mb_s": round((now["written"] - previous["written"]) / seconds / 1e6, 2),
                    "generator_cpu_percent": round(max([0] + [100 * (b - a) / seconds for a, b in
                        zip(previous["workers"], now["workers"]) if a is not None and b is not None]), 1)})
                previous = now
        except OSError:
            pass    # server đã thoát; run_level báo lỗi


def read_lock_waits(path):
    """Đọc các lần chờ khóa ghi từ log của server: (lúc bắt đầu, số giây chờ, mã SQLite).

    Server dùng CLOCK_MONOTONIC, cùng đồng hồ với time.perf_counter() trên Linux.
    """
    waits = []
    with open(path, encoding="utf-8", errors="replace") as file:
        for line in file:
            fields = line.split()
            if len(fields) == 5 and fields[1] == "LOCK_WAIT":
                waits.append((int(fields[2]) / 1e9, int(fields[3]) / 1e9, int(fields[4])))
    return waits


# ---------- Kiểm tra dữ liệu ----------

def check_data(path, records, scenario):
    """Trả danh sách (tên, đạt, chi tiết). Chạy sau khi server dừng."""
    total = collections.Counter((command, group) for command, _, _, group, _ in records)
    db = sqlite3.connect(path)
    one = lambda sql: db.execute(sql).fetchone()[0]
    checks = []

    def equal(name, left, right=0):
        checks.append((name, left == right, "%s, mong đợi %s" % (left, right)))

    def between(name, value, command):
        # Quá thời gian chờ, bị ngắt, client rời đi: server có thể đã ghi mà client không biết
        low = total[command, OK]
        high = low + total[command, TIMEOUT] + total[command, CUT] + total[command, ABANDONED]
        checks.append((name, low <= value <= high, "%d, client ghi nhận %d%s" % (
            value, low, "" if high == low else " đến %d" % high)))

    checks.append(("database không hỏng", one("PRAGMA integrity_check") == "ok", ""))
    equal("khóa ngoại sai", len(db.execute("PRAGMA foreign_key_check").fetchall()))
    equal("ghế thuộc hơn một đơn còn hiệu lực", one(
        "SELECT COUNT(*) FROM (SELECT 1 FROM order_items i JOIN orders o ON o.id = i.order_id "
        "WHERE o.status IN ('HOLD', 'PENDING_PAYMENT', 'VERIFYING', 'PAID') GROUP BY i.seat_id HAVING COUNT(*) > 1)"))
    equal("ghế SOLD so với vé đã cấp", one("SELECT COUNT(*) FROM seats WHERE status = 'SOLD'"),
          one("SELECT COUNT(*) FROM tickets WHERE status = 'ISSUED'"))
    equal("vé đã cấp so với chỗ trong đơn PAID", one("SELECT COUNT(*) FROM tickets"), one(
        "SELECT COUNT(*) FROM order_items i JOIN orders o ON o.id = i.order_id WHERE o.status = 'PAID'"))
    equal("ghế HELD so với chỗ trong đơn chờ thanh toán", one("SELECT COUNT(*) FROM seats WHERE status = 'HELD'"), one(
        "SELECT COUNT(*) FROM order_items i JOIN orders o ON o.id = i.order_id WHERE o.status IN ('HOLD', 'PENDING_PAYMENT', 'VERIFYING')"))
    between("số đơn trong database", one("SELECT COUNT(*) FROM orders"), "BOOK")
    between("số lần trả tiền trong database", one(
        "SELECT COUNT(*) FROM payments WHERE status = 'SUCCESS'"), "IPN")
    if scenario == "race":
        equal("số đơn giữ được ghế tranh chấp", one("SELECT COUNT(*) FROM orders"), 1)
    db.close()
    return checks


# ---------- Báo cáo ----------

def percentile(ordered, fraction):
    return ordered[min(len(ordered) - 1, int(len(ordered) * fraction))]


def latency(seconds):
    ordered = sorted(seconds)
    if not ordered:
        return None
    return {"p50_ms": round(percentile(ordered, 0.50) * 1000, 1), "p95_ms": round(percentile(ordered, 0.95) * 1000, 1),
            "p99_ms": round(percentile(ordered, 0.99) * 1000, 1), "max_ms": round(ordered[-1] * 1000, 1)}


def summarize(options, start, records, connects, events, samples, tcp, checks, mode, lock_waits):
    race = options["scenario"] == "race"
    begin = start + (0 if race else options["warmup"])
    end = float("inf") if race else begin + options["duration"]
    commands = {}
    for name in ("LOGIN", "PING", "SEARCH", "SEATMAP", "BOOK", "PAY", "IPN"):
        if name == "LOGIN":
            rows = [r for r in records if r[0] == name]
        else:
            rows = [r for r in records if r[0] == name and begin <= r[1] < end]
        if not rows:
            continue
        finished = [r for r in records if r[0] == name and r[3] == OK and begin <= r[2] < end]
        commands[name] = {
            "requests": len(rows), "groups": dict(collections.Counter(r[3] for r in rows)),
            "codes": dict(collections.Counter(str(r[4]) for r in rows if r[4])),
            "ok_per_second": None if race or name == "LOGIN" else round(len(finished) / options["duration"], 1),
            **latency([r[2] - r[1] for r in rows])}
    measured = [c for name, c in commands.items() if name != "LOGIN"]
    total = sum(c["requests"] for c in measured)
    groups = collections.Counter()
    for command in measured:
        groups.update(command["groups"])
    waits = [w for w in lock_waits if begin <= w[0] < end]
    window = [s for s in samples if begin <= s["time"] < end] or samples
    peak = lambda key: max((s[key] for s in window), default=0)
    average = lambda key: round(sum(s[key] for s in window) / max(1, len(window)), 1)
    return {
        "clients": options["clients"], "scenario": options["scenario"], "journal_mode": mode,
        "duration": options["duration"], "think": options["think"], "timeout": options["timeout"],
        "alive_min": min((s["alive"] for s in window), default=0), "alive_max": peak("alive"),
        "connect": latency(connects), "events": dict(events), "commands": commands,
        "ok_per_second": round(sum(c["ok_per_second"] or 0 for c in measured), 1),
        "requests": total, "groups": dict(groups),
        "error_percent": round(100 * sum(groups[g] for g in (SERVER_ERROR, FULL, TIMEOUT, CUT)) / max(1, total), 3),
        "server": {"cpu_avg": average("cpu_percent"), "cpu_max": peak("cpu_percent"), "rss_max_mb": peak("rss_mb"),
                   "threads_max": peak("threads"), "files_max": peak("files"), "disk_avg_mb_s": average("disk_mb_s")},
        "lock_wait": {"count": len(waits), "timeouts": sum(w[2] == SQLITE_BUSY for w in waits),
                      **latency([w[1] for w in waits])} if waits else None,
        "generator_cpu_max": peak("generator_cpu_percent"), "tcp": tcp,
        "checks": [{"name": n, "ok": ok, "detail": d} for n, ok, d in checks], "samples": samples}


def recovery_summary(options, start, records, phases):
    """Tính thời gian phục hồi. phases: tóm tắt của ba giai đoạn bình thường, quá tải, sau quá tải."""
    base_begin = start + options["warmup"]
    overload_begin = base_begin + options["duration"]
    overload_end = overload_begin + options["duration"]
    failures = (SERVER_ERROR, FULL, TIMEOUT, CUT)
    writes = [r for r in records if r[0] in WRITE_COMMANDS and r[3] != ABANDONED]

    def measure(begin, end):
        rows = [r for r in writes if begin <= r[1] < end]     # xếp theo lúc gửi
        times = latency([r[2] - r[1] for r in rows])
        return {"writes": len(rows), "p95_ms": times and times["p95_ms"], "errors": sum(r[3] in failures for r in rows)}

    base, overload = measure(base_begin, overload_begin), measure(overload_begin, overload_end)
    limit = max(RECOVERY_MIN_LIMIT_MS, 2 * (base["p95_ms"] or 0))
    # Giây không có lệnh ghi nào cũng là chưa bình thường: client có thể đang kẹt chờ phản hồi
    normal = lambda m: m["writes"] > 0 and m["errors"] == 0 and m["p95_ms"] <= limit
    seconds = [measure(overload_end + i, overload_end + i + 1) for i in range(int(options["recovery"]))]
    recovered = None
    for i in range(len(seconds) - RECOVERY_STABLE_SECONDS + 1):
        if all(normal(m) for m in seconds[i:i + RECOVERY_STABLE_SECONDS]):
            recovered = i
            break
    return {"base_clients": options["base_clients"], "limit_ms": limit, "base_ok": normal(base),
            "overloaded": not normal(overload), "recovered_after_s": recovered,
            "slow_seconds_later": 0 if recovered is None else sum(not normal(m) for m in seconds[recovered:]),
            "base": base, "overload": overload, "per_second": seconds,
            "phases": [{"name": name, "ok_per_second": p["ok_per_second"], "error_percent": p["error_percent"],
                        "write_p95_ms": measure(begin, end)["p95_ms"],
                        "lock_wait_p95_ms": p["lock_wait"] and p["lock_wait"]["p95_ms"],
                        "threads_max": p["server"]["threads_max"]}
                       for name, begin, end, p in zip(
                           ("bình thường", "quá tải", "sau quá tải"), (base_begin, overload_begin, overload_end),
                           (overload_begin, overload_end, overload_end + options["recovery"]), phases)]}


class Report:
    """In báo cáo ra terminal, đồng thời gom cùng nội dung đó thành markdown."""

    def __init__(self, title):
        self.blocks = [("heading", "# " + title)]

    def heading(self, text, note=None):
        if note:
            print("\n(%s)" % note)
        print("\n== " + text)
        self.blocks.append(("heading", "## " + text))
        if note:
            self.blocks.append(("note", "*%s*" % note))

    def subheading(self, text):
        print("\n" + text)
        self.blocks.append(("heading", "### " + text))

    def line(self, text):
        print(text)
        self.blocks.append(("line", "- " + text))

    def table(self, header_format, header, row_format, rows, notes=None):
        """notes: {ô đầu của hàng: ghi chú}; terminal in ngay dưới hàng đó, markdown in sau bảng."""
        notes = notes or {}
        lines = ["| %s |" % " | ".join(header), "|---|" + "---:|" * (len(header) - 1)]
        print(header_format % header)
        for row in rows:
            print(row_format % row)
            if row[0] in notes:
                print("         " + notes[row[0]])
            # Mỗi cột một định dạng, cách nhau bằng dấu cách
            lines.append("| %s |" % " | ".join((f % value).strip() for f, value in zip(row_format.split(), row)))
        self.blocks.append(("table", "\n".join(lines)))
        for name, note in notes.items():
            self.blocks.append(("line", "- %s: %s" % (name, note)))

    def checks(self, checks):
        lines = ["| kết quả | kiểm tra | chi tiết |", "|---|---|---|"]
        for check in checks:
            print("  %s %s%s" % ("ok  " if check["ok"] else "SAI ", check["name"],
                                 " (%s)" % check["detail"] if check["detail"] else ""))
            lines.append("| %s | %s | %s |" % ("ok" if check["ok"] else "**SAI**", check["name"], check["detail"]))
        self.blocks.append(("table", "\n".join(lines)))

    def markdown(self):
        text, previous = "", None
        for kind, block in self.blocks:
            if previous:
                text += "\n" if kind == previous == "line" else "\n\n"
            text, previous = text + block, kind
        return text + "\n"


def print_recovery(report, clients, r):
    report.subheading("Ba giai đoạn (%d -> %d -> %d client; độ trễ 95%%, ms)" % (
        r["base_clients"], clients, r["base_clients"]))
    show = lambda value: "-" if value is None else "%.0f" % value
    report.table("%-12s %9s %7s %14s %10s %7s", ("giai đoạn", "đạt/giây", "lỗi %", "BOOK/PAY/IPN", "chờ khóa", "luồng"),
                 "%-12s %9.1f %7.2f %14s %10s %7d", [
                     (p["name"], p["ok_per_second"], p["error_percent"], show(p["write_p95_ms"]),
                      show(p["lock_wait_p95_ms"]), p["threads_max"]) for p in r["phases"]])
    report.line("Từng giây sau quá tải, 95%% của BOOK/PAY/IPN (ms, ! là có lỗi): %s" % " ".join(
        show(m["p95_ms"]) + ("!" if m["errors"] else "") for m in r["per_second"]))
    rule = "%d giây liền không lỗi và 95%% không quá %.0f ms" % (RECOVERY_STABLE_SECONDS, r["limit_ms"])
    if not r["base_ok"]:
        report.line("KHÔNG KẾT LUẬN ĐƯỢC: server đã có lỗi ngay ở mức bình thường; giảm --base-clients")
    elif not r["overloaded"]:
        report.line("KHÔNG KẾT LUẬN ĐƯỢC: %d client chưa làm server quá tải; tăng --clients" % clients)
    elif r["recovered_after_s"] is None:
        report.line("Thời gian phục hồi: CHƯA phục hồi sau %d giây (%s)" % (len(r["per_second"]), rule))
    else:
        report.line("Thời gian phục hồi: %d giây (%s) | số giây chậm lại sau đó: %d" % (
            r["recovered_after_s"], rule, r["slow_seconds_later"]))


def print_report(report, r):
    race = r["scenario"] == "race"
    report.heading("%d client, %s, journal_mode=%s" % (
        r["clients"], "tranh một ghế" if race else "tải hỗn hợp %d giây" % r["duration"], r["journal_mode"]),
        note="Phần đầu báo cáo là số liệu của giai đoạn quá tải" if r["scenario"] == "recovery" else None)
    events = r["events"]
    report.line("Vào hệ thống: %d kết nối được | %d nhận 903 | %d bị đóng trước HELLO | %d không kết nối được | %d LOGIN hỏng" % (
        r["clients"] - sum(events.get(k, 0) for k in ("full", "closed_before_hello", "connect_failed")),
        events.get("full", 0), events.get("closed_before_hello", 0), events.get("connect_failed", 0),
        events.get("login_failed", 0)))
    if r["connect"]:
        c = r["connect"]
        report.line("Thời gian kết nối + HELLO (ms): trung vị %.1f | 95%% %.1f | 99%% %.1f | lớn nhất %.1f" % (
            c["p50_ms"], c["p95_ms"], c["p99_ms"], c["max_ms"]))
    if not race:
        report.line("Client còn sống trong lúc đo: %d đến %d | bị ngắt giữa chừng: %d" % (
            r["alive_min"], r["alive_max"], events.get("cut", 0)))
    rows, notes = [], {}
    for name, c in r["commands"].items():
        g = c["groups"]
        rows.append((
            name, c["requests"], "-" if c["ok_per_second"] is None else c["ok_per_second"],
            c["p50_ms"], c["p95_ms"], c["p99_ms"], c["max_ms"], g.get(SERVER_ERROR, 0), g.get(TIMEOUT, 0),
            g.get(CUT, 0), g.get(BUSINESS, 0), g.get(SCRIPT, 0)))
        if g.get(SCRIPT, 0):
            notes[name] = "mã nhận được: %s" % c["codes"]
    report.table("%-8s %8s %8s %9s %9s %9s %9s %9s %7s %6s %7s %7s", (
        "lệnh", "yêu cầu", "đạt/giây", "trung vị", "95%", "99%", "lớn nhất", "900/901", "quá hạn", "ngắt", "220/221", "kịch bản"),
        "%-8s %8d %8s %9.1f %9.1f %9.1f %9.1f %9d %7d %6d %7d %7d", rows, notes)
    if not race:
        report.line("Tổng: %.1f yêu cầu thành công/giây | tỷ lệ lỗi do server %.3f%%" % (r["ok_per_second"], r["error_percent"]))
        s = r["server"]
        report.line("Server: CPU trung bình %.0f%%, cao nhất %.0f%% (100%% = một nhân) | bộ nhớ %.0f MB | %d luồng | %d file | ghi đĩa %.2f MB/giây" % (
            s["cpu_avg"], s["cpu_max"], s["rss_max_mb"], s["threads_max"], s["files_max"], s["disk_avg_mb_s"]))
    if r["lock_wait"]:
        w = r["lock_wait"]
        report.line("Chờ khóa ghi SQLite (ms): trung vị %.1f | 95%% %.1f | 99%% %.1f | lớn nhất %.1f | %d lần xin khóa, %d lần hết hạn chờ" % (
            w["p50_ms"], w["p95_ms"], w["p99_ms"], w["max_ms"], w["count"], w["timeouts"]))
    report.line("TCP cả máy: gửi lại %d gói | tràn hàng đợi listen %d lần" % (r["tcp"]["RetransSegs"], r["tcp"]["ListenOverflows"]))
    if r["generator_cpu_max"] > 80:
        report.line("CẢNH BÁO: một tiến trình client dùng tới %.0f%% CPU, độ trễ có thể do chính công cụ đo; tăng --processes" %
              r["generator_cpu_max"])
    if r.get("recovery"):
        print_recovery(report, r["clients"], r["recovery"])
    report.checks(r["checks"])


# ---------- Chạy ----------

def run_level(args, clients):
    db_path, log_path = os.path.join(WORK, "load.db"), os.path.join(WORK, "server.log")
    if os.path.exists(log_path):
        os.remove(log_path)
    flights, routes, seat, mode = create_database(db_path, clients, args.journal)
    server, port, http_port = start_server(db_path, log_path)
    workers, sampler = [], None
    try:
        shared = {"alive": multiprocessing.Value("i", 0), "start": multiprocessing.Value("d", 0.0),
                  "ready": multiprocessing.Semaphore(0)}
        options = {"clients": clients, "port": port, "http_port": http_port, "duration": args.duration, "warmup": args.warmup,
                   "think": args.think, "timeout": args.timeout, "ramp": args.ramp, "scenario": args.scenario,
                   "seed": args.seed, "base_clients": args.base_clients, "recovery": args.recovery, "flights": flights, "routes": routes, "race_flight": seat[0],
                   "race_seat": seat[1], "ramp_start": time.perf_counter() + 1}
        tcp_before = tcp_counters()
        process_count = min(args.processes, clients)
        pipes, first = [], 0
        for i in range(process_count):
            count = clients // process_count + (i < clients % process_count)
            receiver, sender = multiprocessing.Pipe(duplex=False)
            worker = multiprocessing.Process(target=run_worker, args=(options, first, count, shared, sender))
            worker.start()
            sender.close()
            workers.append(worker)
            pipes.append(receiver)
            first += count
        sampler = Sampler(server.pid, [w.pid for w in workers], shared["alive"])
        sampler.start()

        for _ in workers:
            if not shared["ready"].acquire(timeout=args.ramp + 3 * args.timeout + 30):
                raise RuntimeError("client giả lập không vào xong đúng hạn")
        start = time.perf_counter() + 1
        shared["start"].value = start

        records, connects, events = [], [], collections.Counter()
        for pipe in pipes:
            part = pipe.recv()
            records += part[0]
            connects += part[1]
            events.update(part[2])
        crashed = server.poll() is not None
        sampler.stopping.set()
        sampler.join()
        tcp_after = tcp_counters()
    finally:
        if sampler is not None:
            sampler.stopping.set()
        for worker in workers:
            if worker.is_alive():
                worker.join(5)
                worker.terminate()
        server.terminate()
        server.wait()

    checks = [("server không sập", not crashed, "")] + check_data(db_path, records, args.scenario)
    tcp = {name: tcp_after[name] - tcp_before[name] for name in tcp_after}
    lock_waits = read_lock_waits(log_path)

    def summary(skip, duration):
        return summarize(dict(options, warmup=skip, duration=duration), start, records, connects, events,
                         sampler.samples, tcp, checks, mode, lock_waits)

    if args.scenario != "recovery":
        return summary(args.warmup, args.duration)
    phases = [summary(args.warmup, args.duration), summary(args.warmup + args.duration, args.duration),
              summary(args.warmup + 2 * args.duration, args.recovery)]
    return dict(phases[1], recovery=recovery_summary(options, start, records, phases))


def positive(kind):
    def convert(text):
        value = kind(text)
        if value <= 0:
            raise argparse.ArgumentTypeError("phải lớn hơn 0")
        return value
    return convert


def main():
    parser = argparse.ArgumentParser(description="Kiểm thử chịu tải server đặt vé")
    parser.add_argument("--clients", help="các mức số client, cách nhau bằng dấu phẩy; "
                        "mặc định 64,200,500,1000,2000, riêng recovery là 1000")
    parser.add_argument("--duration", type=positive(float), default=30, help="số giây đo ở mỗi mức")
    parser.add_argument("--warmup", type=float, default=5, help="số giây đầu không tính")
    parser.add_argument("--ramp", type=float, default=10, help="số giây để toàn bộ client lần lượt vào")
    parser.add_argument("--think", type=float, default=1, help="số giây nghỉ trung bình giữa hai lệnh")
    parser.add_argument("--timeout", type=positive(float), default=10, help="số giây chờ phản hồi")
    parser.add_argument("--processes", type=positive(int), default=max(1, min(8, (os.cpu_count() or 2) // 2)),
                        help="số tiến trình tạo tải")
    parser.add_argument("--scenario", choices=["mix", "race", "recovery"], default="mix",
                        help="mix: hỗn hợp; race: cùng đặt một ghế; recovery: đo thời gian phục hồi sau quá tải")
    parser.add_argument("--base-clients", type=positive(int), default=200, help="recovery: số client ở mức bình thường")
    parser.add_argument("--recovery", type=positive(int), default=60, help="recovery: số giây theo dõi sau quá tải")
    parser.add_argument("--journal", choices=["wal", "delete"], help="đổi chế độ database; mặc định theo db/schema.sql")
    parser.add_argument("--repeat", type=positive(int), default=1, help="số lần đo mỗi mức")
    parser.add_argument("--seed", type=int, default=1, help="hạt giống ngẫu nhiên, để chạy lại giống nhau")
    args = parser.parse_args()
    if args.clients is None:
        args.clients = "1000" if args.scenario == "recovery" else "64,200,500,1000,2000"
    try:
        levels = [positive(int)(text) for text in args.clients.split(",")]
    except (ValueError, argparse.ArgumentTypeError):
        parser.error("--clients phải là các số nguyên dương, ví dụ 64,200,500")

    if args.scenario == "recovery":
        if min(levels) <= args.base_clients:
            parser.error("--clients phải lớn hơn --base-clients (%d)" % args.base_clients)
        if args.recovery < RECOVERY_STABLE_SECONDS:
            parser.error("--recovery phải từ %d giây" % RECOVERY_STABLE_SECONDS)

    subprocess.run(["make", "-s", "build/server_load"], cwd=ROOT, check=True)
    os.makedirs(WORK, exist_ok=True)
    hard = resource.getrlimit(resource.RLIMIT_NOFILE)[1]
    resource.setrlimit(resource.RLIMIT_NOFILE, (hard, hard))    # server chạy sau cũng nhận giới hạn này

    stamp = time.strftime("%Y%m%d-%H%M%S")
    report = Report("Kết quả kiểm thử chịu tải " + time.strftime("%d/%m/%Y %H:%M:%S"))
    report.blocks.append(("line", "- Lệnh: `%s`" % shlex.join(["python3", "tests/load_test.py"] + sys.argv[1:])))
    report.blocks.append(("line", "- Độ trễ tính bằng ms; số liệu đầy đủ, kể cả từng giây: `result-%s.json`" % stamp))
    results = []
    for clients in levels:
        for _ in range(args.repeat):
            results.append(run_level(args, clients))
            print_report(report, results[-1])
            sys.stdout.flush()

    if args.scenario == "mix" and len(results) > 1:
        report.heading("So sánh các mức (độ trễ: 95%%, tính bằng ms; trung vị của %d lần đo)" % args.repeat)
        rows = []
        for clients in dict.fromkeys(levels):
            runs = [r for r in results if r["clients"] == clients]

            def median(get):
                return statistics.median(get(r) for r in runs)

            def p95(name):
                values = [r["commands"][name]["p95_ms"] for r in runs if name in r["commands"]]
                return "%.0f" % statistics.median(values) if values else "-"

            lock_p95 = [r["lock_wait"]["p95_ms"] for r in runs if r["lock_wait"]]
            rows.append((
                clients, median(lambda r: r["ok_per_second"]), median(lambda r: r["error_percent"]),
                "/".join("%.1f" % r["error_percent"] for r in runs), p95("PING"), p95("SEARCH"), p95("BOOK"), p95("PAY"),
                "%.0f" % statistics.median(lock_p95) if lock_p95 else "-",
                median(lambda r: r["server"]["cpu_avg"]), median(lambda r: r["server"]["rss_max_mb"])))
        report.table("%7s %10s %8s %16s %8s %8s %8s %8s %8s %8s %8s", (
            "client", "đạt/giây", "lỗi %", "lỗi % từng lần", "PING", "SEARCH", "BOOK", "PAY", "chờ khóa", "CPU %", "nhớ MB"),
            "%7d %10.1f %8.2f %16s %8s %8s %8s %8s %8s %8.0f %8.0f", rows)

    path = os.path.join(WORK, "result-" + stamp)
    with open(path + ".json", "w", encoding="utf-8") as file:
        json.dump(results, file, ensure_ascii=False, indent=1)
    with open(path + ".md", "w", encoding="utf-8") as file:
        file.write(report.markdown())
    print("\nBáo cáo markdown: " + os.path.relpath(path + ".md", ROOT))
    print("Số liệu đầy đủ, kể cả từng giây: " + os.path.relpath(path + ".json", ROOT))
    # Thoát 1 khi dữ liệu sai; chậm hay lỗi do quá tải là kết quả đo, không phải công cụ thất bại
    sys.exit(0 if all(check["ok"] for r in results for check in r["checks"]) else 1)


if __name__ == "__main__":
    main()
