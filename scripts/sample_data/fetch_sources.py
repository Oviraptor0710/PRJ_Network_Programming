#!/usr/bin/env python3
"""Tải dữ liệu nguồn về data/raw/ (không commit). Trang đã tải thì bỏ qua, nên chạy lại chỉ tải phần còn thiếu.

    python3 scripts/sample_data/fetch_sources.py
"""

import csv
import json
import pathlib
import time
import urllib.error
import urllib.parse
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[2]
RAW = ROOT / "data" / "raw"
AIRPORTS_URL = "https://davidmegginson.github.io/ourairports-data/airports.csv"
WIKIPEDIA_URL = "https://en.wikipedia.org/w/api.php?"
PAUSE_SECONDS = 5          # Wikipedia trả lỗi 429 khi gọi dày hơn
MAX_ATTEMPTS = 5


def download(url):
    request = urllib.request.Request(url, headers={"User-Agent": "sample-flight-data/1.0"})
    for attempt in range(MAX_ATTEMPTS):
        try:
            with urllib.request.urlopen(request, timeout=60) as response:
                return response.read()
        except urllib.error.HTTPError as error:
            if error.code != 429 or attempt == MAX_ATTEMPTS - 1:
                raise
            retry_after = error.headers.get("Retry-After", "")
            wait = int(retry_after) if retry_after.isdigit() else 30 * (attempt + 1)
            print(f"  bị giới hạn lượt gọi, chờ {wait} giây")
            time.sleep(wait)


def main():
    RAW.mkdir(parents=True, exist_ok=True)
    airports = RAW / "ourairports.csv"
    if not airports.exists():
        print("OurAirports")
        airports.write_bytes(download(AIRPORTS_URL))

    with open(ROOT / "data" / "airport_names.csv", encoding="utf-8", newline="") as file:
        rows = list(csv.DictReader(file))
    for row in rows:
        target = RAW / f"wikipedia-{row['code']}.json"
        if target.exists():
            continue
        print(f"Wikipedia: {row['wikipedia_page']}")
        query = urllib.parse.urlencode({
            "action": "parse", "page": row["wikipedia_page"], "prop": "wikitext|revid",
            "format": "json", "formatversion": 2, "redirects": 1,
        })
        content = download(WIKIPEDIA_URL + query)
        if "parse" not in json.loads(content):
            raise SystemExit(f"không có trang {row['wikipedia_page']}: {content[:200]!r}")
        target.write_bytes(content)
        time.sleep(PAUSE_SECONDS)
    print("Đủ dữ liệu nguồn trong data/raw/")


if __name__ == "__main__":
    main()
