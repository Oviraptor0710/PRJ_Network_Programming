#!/usr/bin/env python3
"""Chạy toàn bộ test đơn vị, đo độ phủ rồi xuất báo cáo. Kế hoạch và bảng biên: docs/unit-test-plan.md.

Chạy từ thư mục gốc của dự án (cần gcc 14 trở lên, có gcov đi kèm; không cần cài thêm gói Python):

  make coverage          hoặc  python3 tests/unit_report.py

Danh sách test và lệnh build lấy từ `make -n test`, nên thêm test vào Makefile là đủ. Mọi thứ được build lại bản riêng
trong build/unit_test/. Mỗi lần chạy lưu hai file cùng tên ở đó: result-<ngày>-<giờ>.md là báo cáo, .json là số liệu đầy đủ.

Cách tính, cho từng hàm trong SCOPE:
- Câu lệnh: số dòng có mã đã chạy.
- Nhánh: mỗi điều kiện đơn có hai nhánh đúng, sai; gcov tách từng vế của && và ||.
- Điều kiện: gcov --conditions (MC/DC): từng điều kiện đơn phải tự nó làm đổi kết quả của cả biểu thức.
- Đường cơ sở: số đường độc lập phải đi là số điều kiện đơn + 1 (độ phức tạp cyclomatic). Số đường đã đi là hạng của
  ma trận có mỗi hàng là số lần chạy từng nhánh trong một test (check_case), nên hai test đi cùng một đường chỉ tính một.
Nhánh không thể xảy ra phải ghi lý do ở UNREACHABLE, đường không thể đi ở IMPOSSIBLE_PATHS; các đường đó không bị tính
là thiếu. Riêng cột câu lệnh, nhánh và điều kiện vẫn tính trên tổng đầy đủ.
"""

import collections
import fractions
import hashlib
import json
import os
import platform
import shlex
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

from load_test import Report

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(ROOT, "build", "unit_test")
COVERAGE_FLAGS = ["--coverage", "-fcondition-coverage"]
TEST_TIMEOUT = 120      # giây, cho một chương trình test
WORKERS = max(1, (os.cpu_count() or 2) // 2)

# Các hàm được thiết kế test để phủ hết
SCOPE = {
    "server/modules/booking/booking_create.c": [
        "is_valid_seat_class", "is_valid_birth_date", "is_valid_contact_phone", "is_valid_passenger", "is_valid_request",
        "make_booking_code", "insert_booking", "load_legs", "hold_leg_seats", "create_in_transaction", "booking_create"],
    "server/modules/booking/booking_manage.c": ["compute_cancel"],
    "server/modules/flight/flight.c": ["flight_parse_date", "flight_get_bookable"],
    "server/modules/auth/auth.c": [
        "is_valid_username", "is_printable_password", "check_new_password", "auth_is_valid_email", "auth_is_valid_phone"],
    "common/framer.c": ["framer_feed", "framer_next_line", "discard_through_newline"],
    "common/codec.c": ["is_special_byte", "decode_field", "codec_split", "codec_escape", "codec_join"],
}

# (hàm, đoạn mã nằm trên dòng có nhánh không chạy được): lý do
UNREACHABLE = {
    ("flight_parse_date", "sscanf(text"): "Không thể xảy ra: vòng lặp phía trên đã bảo đảm đủ 3 số nên sscanf luôn đọc được",
    ("flight_parse_date", "utc == (time_t)-1"): "Không thể xảy ra: -1 là 23:59:59 ngày 31/12/1969, còn hàm chỉ đổi mốc 00:00:00",
    ("framer_next_line", "assert("): "Chỉ sai khi lập trình viên truyền bộ đệm quá nhỏ, và khi đó chương trình dừng luôn",
}

# hàm: (số đường không đi được dù mọi nhánh đều chạy được, lý do)
IMPOSSIBLE_PATHS = {
    "make_booking_code": (1, "vòng lặp luôn chạy đúng 6 lần, không có đường nào khác số lần đó"),
    "load_legs": (1, "is_reverse_route đã được quyết định bởi hai phép so sánh ngay phía trên"),
    "flight_get_bookable": (1, "is_open đã được quyết định bởi hai phép so sánh ngay phía trên"),
    "compute_cancel": (1, "hạng vé được xét hai lần nên hai lần phải cho cùng kết quả"),
}


# ---------- Build và chạy ----------

def run(command, **options):
    return subprocess.run(command, cwd=ROOT, capture_output=True, text=True, **options)


def test_commands():
    """{tên test: lệnh gcc đã tách} theo đúng thứ tự trong Makefile."""
    output = run(["make", "-n", "-B", "test", "CC=gcc"], check=True).stdout
    commands = {}
    for line in output.splitlines():
        if line.startswith("gcc "):
            words = shlex.split(line)
            target = words[words.index("-o") + 1]
            name = os.path.basename(target)
            words = [w for w in words[1:] if w not in ("-o", target)]
            commands[name] = {
                "sources": [w for w in words if w.endswith(".c")],
                "libraries": [w for w in words if w.startswith("-l")],
                "flags": [w for w in words if not w.endswith(".c") and not w.startswith("-l")]}
    return commands


def build(commands):
    """Mỗi file nguồn chỉ dịch một lần cho mỗi bộ cờ; mọi test dùng chung nên số đếm của gcov tự cộng dồn."""
    objects = {}
    for command in commands.values():
        for source in command["sources"]:
            digest = hashlib.sha1(" ".join(command["flags"]).encode()).hexdigest()[:6]
            name = "%s-%s.o" % (source[:-2].replace("/", "_"), digest)
            objects[source, tuple(command["flags"])] = os.path.join(WORK, "obj", name)

    def compile_one(item):
        (source, flags), target = item
        extra = ["-DUNIT_COVERAGE"] if source.startswith("tests/") else COVERAGE_FLAGS
        return source, run(["gcc", *flags, *extra, "-c", source, "-o", target])

    def link_one(item):
        name, command = item
        files = [objects[source, tuple(command["flags"])] for source in command["sources"]]
        return name, run(["gcc", "-pthread", "--coverage", *files, "-o", os.path.join(WORK, "bin", name), *command["libraries"]])

    with ThreadPoolExecutor(WORKERS) as pool:
        for step, items in ((compile_one, objects), (link_one, commands)):
            for name, result in pool.map(step, items.items()):
                if result.returncode != 0:
                    sys.exit("Không build được %s:\n%s" % (name, result.stderr))


def run_tests(commands):
    """Chạy lần lượt, vì vài test đo thời gian chờ thật. Trả về kết quả từng chương trình và từng test có mã."""
    programs, cases = [], []
    case_file = os.path.join(WORK, "cases.tsv")
    environment = dict(os.environ, UNIT_CASE_FILE=case_file, UNIT_COVERAGE_DIR=os.path.join(WORK, "cases"))
    for name in commands:
        if os.path.exists(case_file):
            os.remove(case_file)
        begin = time.perf_counter()
        try:
            result = run([os.path.join(WORK, "bin", name)], env=environment, timeout=TEST_TIMEOUT)
            code, output = result.returncode, result.stdout + result.stderr
        except subprocess.TimeoutExpired:
            code, output = -1, "FAIL quá %d giây" % TEST_TIMEOUT
        milliseconds = round((time.perf_counter() - begin) * 1000)
        own = []
        if os.path.exists(case_file):
            with open(case_file, encoding="utf-8") as file:
                for line in file:
                    case_id, function, description, expected_text, expected, actual = line.rstrip("\n").split("\t")
                    own.append({"id": case_id, "program": name, "function": function, "description": description,
                                "expected": expected_text, "expected_value": int(expected), "actual_value": int(actual),
                                "ok": expected == actual})
        cases += own
        failures = [line for line in output.splitlines() if line.startswith("FAIL")]
        if code != 0 and not failures:
            failures = ["dừng giữa chừng, mã thoát %d" % code]
        programs.append({"name": name, "ok": code == 0, "exit_code": code, "milliseconds": milliseconds,
                         "cases": len(own), "failed_cases": sum(not c["ok"] for c in own),
                         "failures": failures})
    return programs, cases


# ---------- Đọc số liệu gcov ----------

class Function:
    """Số đếm của một hàm, cộng dồn được từ nhiều lần chạy."""

    def __init__(self):
        self.lines = collections.Counter()
        self.branches = collections.Counter()   # (dòng, khối nguồn, khối đích): số lần chạy
        self.conditions = {}                    # (dòng, thứ tự): [tổng, tập điều kiện chưa phủ]
        self.calls = 0

    def add(self, line):
        number = line["line_number"]
        self.lines[number] += line["count"]
        for b in line["branches"]:
            self.branches[number, b["source_block_id"], b["destination_block_id"]] += b["count"]
        for i, c in enumerate(line.get("conditions", [])):
            missing = {(True, k) for k in c["not_covered_true"]} | {(False, k) for k in c["not_covered_false"]}
            if (number, i) in self.conditions:
                missing &= self.conditions[number, i][1]
            self.conditions[number, i] = [c["count"], missing]


def read_gcov(directory):
    """{(file, hàm): Function} của mọi file .gcda trong thư mục."""
    functions = collections.defaultdict(Function)
    names = sorted(n for n in os.listdir(directory) if n.endswith(".gcda"))
    if not names:
        return functions
    for name in names:
        # gcov cần file .gcno (cấu trúc hàm) nằm cạnh file .gcda
        notes = os.path.join(directory, name[:-5] + ".gcno")
        if not os.path.exists(notes):
            os.symlink(os.path.join(WORK, "obj", name[:-5] + ".gcno"), notes)
    result = run(["gcov", "-b", "-g", "-t", "--json-format", *(os.path.join(directory, n) for n in names)], check=True)
    for text in result.stdout.splitlines():
        if not text.startswith("{"):
            continue
        for file in json.loads(text)["files"]:
            if file["file"].startswith("/"):
                continue
            for f in file["functions"]:
                functions[file["file"], f["name"]].calls += f["execution_count"]
            for line in file["lines"]:
                if "function_name" in line:
                    functions[file["file"], line["function_name"]].add(line)
    return functions


def merge(total, part):
    for key, function in part.items():
        target = total[key]
        target.calls += function.calls
        target.lines.update(function.lines)
        target.branches.update(function.branches)
        for name, (count, missing) in function.conditions.items():
            if name in target.conditions:
                missing = missing & target.conditions[name][1]
            target.conditions[name] = [count, missing]


def matrix_rank(rows):
    rows, rank = [[fractions.Fraction(v) for v in row] for row in set(rows)], 0
    for column in range(len(rows[0]) if rows else 0):
        pivot = next((i for i in range(rank, len(rows)) if rows[i][column] != 0), None)
        if pivot is None:
            continue
        rows[rank], rows[pivot] = rows[pivot], rows[rank]
        for i in range(rank + 1, len(rows)):
            factor = rows[i][column] / rows[rank][column]
            if factor:
                rows[i] = [a - factor * b for a, b in zip(rows[i], rows[rank])]
        rank += 1
    return rank


def read_source(path):
    with open(os.path.join(ROOT, path), encoding="utf-8") as file:
        return file.read().splitlines()


def analyse(path, name, function, per_case):
    """Độ phủ của một hàm, kèm các chỗ chưa phủ."""
    source = read_source(path)

    def reason(number):
        return next((why for (owner, code), why in UNREACHABLE.items() if owner == name and code in source[number - 1]), None)

    gaps = {}
    for number, count in function.lines.items():
        if count == 0:
            gaps.setdefault(number, []).append("câu lệnh")
    for (number, _, _), count in sorted(function.branches.items()):
        if count == 0:
            gaps.setdefault(number, []).append("nhánh")
    for (number, _), (_, missing) in function.conditions.items():
        if missing:
            gaps.setdefault(number, []).append("điều kiện")

    # Đường cần đi: bỏ các nhánh có lý do không thể xảy ra
    nodes = collections.defaultdict(list)
    for (number, block, _), count in function.branches.items():
        nodes[number, block].append(count > 0 or reason(number) is None)
    needed = 1 + sum(max(0, sum(outcomes) - 1) for outcomes in nodes.values()) - IMPOSSIBLE_PATHS.get(name, (0, ""))[0]
    keys = sorted(function.branches)
    vectors = [(f.calls, *(f.branches[k] for k in keys)) for f in per_case if f.calls]
    return {
        "file": path, "function": name, "cases": len(vectors),
        "lines": [sum(c > 0 for c in function.lines.values()), len(function.lines)],
        "branches": [sum(c > 0 for c in function.branches.values()), len(function.branches)],
        "conditions": [sum(n - len(m) for n, m in function.conditions.values()), sum(n for n, _ in function.conditions.values())],
        "complexity": 1 + len(nodes), "paths": [matrix_rank(vectors), needed],
        "gaps": [{"line": number, "code": source[number - 1].strip(), "kinds": sorted(set(kinds)), "reason": reason(number)}
                 for number, kinds in sorted(gaps.items())]}


def collect(cases):
    total = read_gcov(os.path.join(WORK, "obj"))
    directories = [os.path.join(WORK, "cases", c["id"]) for c in cases]
    with ThreadPoolExecutor(WORKERS) as pool:
        parts = list(pool.map(read_gcov, directories))
    for part in parts:
        merge(total, part)
    functions = []
    for path, names in SCOPE.items():
        for name in names:
            if (path, name) not in total:
                sys.exit("Không thấy hàm %s trong %s; sửa SCOPE trong tests/unit_report.py" % (name, path))
            functions.append(analyse(path, name, total[path, name], [p[path, name] for p in parts if (path, name) in p]))
    files = {}
    for (path, _), function in total.items():
        entry = files.setdefault(path, {"file": path, "lines": [0, 0], "branches": [0, 0]})
        for kind, counts in (("lines", function.lines), ("branches", function.branches)):
            entry[kind][0] += sum(c > 0 for c in counts.values())
            entry[kind][1] += len(counts)
    return functions, [files[path] for path in sorted(files)]


# ---------- Báo cáo ----------

def ratio(pair):
    return "-" if pair[1] == 0 else "%d/%d (%.1f%%)" % (pair[0], pair[1], 100 * pair[0] / pair[1])


def add_up(entries, kind):
    return [sum(e[kind][0] for e in entries), sum(e[kind][1] for e in entries)]


def environment():
    commit = run(["git", "rev-parse", "--short", "HEAD"]).stdout.strip() or "không rõ"
    if run(["git", "status", "--porcelain"]).stdout.strip():
        commit += " (kèm thay đổi chưa commit)"
    return {"time": time.strftime("%d/%m/%Y %H:%M:%S"), "commit": commit,
            "compiler": run(["gcc", "--version"]).stdout.splitlines()[0], "system": platform.platform()}


def print_report(report, data):
    programs, cases, functions, files = (data[k] for k in ("programs", "cases", "functions", "files"))
    report.heading("Tổng hợp")
    report.line("Chương trình test: %d/%d passed" % (sum(p["ok"] for p in programs), len(programs)))
    report.line("Test thiết kế theo biên và đường đi: %d/%d passed" % (sum(c["ok"] for c in cases), len(cases)))
    report.line("Các hàm trong phạm vi: câu lệnh %s | nhánh %s | điều kiện %s | đường cơ sở %s" % tuple(
        ratio(add_up(functions, k)) for k in ("lines", "branches", "conditions", "paths")))
    report.line("Mọi file được liên kết vào test: câu lệnh %s | nhánh %s" % tuple(
        ratio(add_up(files, k)) for k in ("lines", "branches")))

    report.heading("Từng chương trình test")
    report.table("%-18s %9s %6s %5s %8s", ("chương trình", "test có mã", "failed", "ms", "kết quả"),
                 "%-18s %9s %6d %5d %8s", [
                     (p["name"], p["cases"] or "-", p["failed_cases"] if p["cases"] else len(p["failures"]), p["milliseconds"],
                      "passed" if p["ok"] else "failed") for p in programs])
    for p in programs:
        for failure in p["failures"]:
            report.line("%s: %s" % (p["name"], failure))

    report.heading("Độ phủ từng hàm trong phạm vi")
    report.table("%-26s %8s %16s %16s %16s %16s", ("hàm", "số test", "câu lệnh", "nhánh", "điều kiện", "đường cơ sở"),
                 "%-26s %8d %16s %16s %16s %16s", [
                     (f["function"], f["cases"], *(ratio(f[k]) for k in ("lines", "branches", "conditions", "paths")))
                     for f in functions])

    gaps = [(f, g) for f in functions for g in f["gaps"]]
    report.heading("Nhánh chưa phủ (%d) và đường không thể đi" % len(gaps))
    for f, g in gaps:
        report.line("%s, %s:%d, thiếu %s: `%s`. %s" % (f["function"], f["file"], g["line"], ", ".join(g["kinds"]), g["code"],
                                                     g["reason"] or "CHƯA CÓ LÝ DO"))

    for name, (count, why) in IMPOSSIBLE_PATHS.items():
        report.line("%s, bỏ %d đường: %s" % (name, count, why))

    report.heading("Độ phủ từng file")
    report.table("%-46s %20s %20s", ("file", "câu lệnh", "nhánh"), "%-46s %20s %20s", [
        (f["file"], ratio(f["lines"]), ratio(f["branches"])) for f in files])

    # Bảng này dài nên chỉ ghi vào file markdown
    lines = ["| mã | hàm | trường hợp | mong đợi | nhận được | kết quả |", "|---|---|---|---:|---:|---|"]
    for c in cases:
        actual = c["expected"] if c["ok"] else c["actual_value"]
        lines.append("| %s | `%s` | %s | %s | %s | %s |" % (
            c["id"], c["function"], c["description"].replace("|", "\\|"), c["expected"].replace("|", "\\|"),
            str(actual).replace("|", "\\|"), "passed" if c["ok"] else "**failed**"))
    report.blocks += [("heading", "## Danh sách test"), ("table", "\n".join(lines))]


def main():
    if run(["gcc", "-fcondition-coverage", "-E", "-x", "c", "/dev/null"]).returncode != 0:
        sys.exit("Cần gcc 14 trở lên để đo phủ điều kiện (-fcondition-coverage)")
    # Số đếm cũ của gcov phải bị xóa, nếu không sẽ cộng dồn vào lần này
    for name in ("obj", "bin", "cases"):
        shutil.rmtree(os.path.join(WORK, name), ignore_errors=True)
        os.makedirs(os.path.join(WORK, name))

    commands = test_commands()
    print("Đang build %d chương trình test..." % len(commands), flush=True)
    build(commands)
    print("Đang chạy test...", flush=True)
    programs, cases = run_tests(commands)
    functions, files = collect(cases)

    data = {"environment": environment(), "programs": programs, "functions": functions, "files": files, "cases": cases}
    stamp = time.strftime("%Y%m%d-%H%M%S")
    report = Report("Kết quả kiểm thử đơn vị " + data["environment"]["time"])
    report.blocks.append(("line", "- Lệnh: `make coverage` | commit: %s" % data["environment"]["commit"]))
    report.blocks.append(("line", "- %s | %s" % (data["environment"]["compiler"], data["environment"]["system"])))
    report.blocks.append(("line", "- Cách tính từng loại phủ: đầu file `tests/unit_report.py`; số liệu đầy đủ: `result-%s.json`" % stamp))
    print_report(report, data)

    path = os.path.join(WORK, "result-" + stamp)
    with open(path + ".json", "w", encoding="utf-8") as file:
        json.dump(data, file, ensure_ascii=False, indent=1)
    with open(path + ".md", "w", encoding="utf-8") as file:
        file.write(report.markdown())
    print("\nBáo cáo markdown: " + os.path.relpath(path + ".md", ROOT))
    print("Số liệu đầy đủ: " + os.path.relpath(path + ".json", ROOT))
    explained = all(g["reason"] for f in functions for g in f["gaps"])
    sys.exit(0 if all(p["ok"] for p in programs) and explained else 1)


if __name__ == "__main__":
    main()
