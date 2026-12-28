#!/usr/bin/env python3
"""Đọc data/raw/ rồi ghi data/airports.csv và data/routes.csv.

    python3 scripts/sample_data/extract_routes.py

Wikipedia có chỗ mâu thuẫn: một tuyến có thể chỉ được ghi ở trang của một đầu. Tuyến được ghi ở cả hai đầu thì dùng;
tuyến chỉ có ở một đầu thì bỏ. data/route_decisions.csv (ghi tay, có lý do) được ưu tiên hơn và thêm được tuyến mới.
"""

import csv
import json
import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parents[2]
DATA = ROOT / "data"
RAW = DATA / "raw"

AIRLINES = {      # tên trên Wikipedia -> mã IATA
    "Vietnam Airlines": "VN", "VietJet Air": "VJ", "Vietjet Air": "VJ", "Vietravel Airlines": "VU",
    "Bamboo Airways": "QH", "Sun PhuQuoc Airways": "9G",
}
CITIES = {        # tên điểm đến trên Wikipedia -> mã sân bay
    "Hanoi": "HAN", "Ho Chi Minh City": "SGN", "Tan Son Nhat": "SGN", "Da Nang": "DAD", "Nha Trang": "CXR", "Phu Quoc": "PQC",
    "Hai Phong": "HPH", "Haiphong": "HPH", "Vinh": "VII", "Hue": "HUI", "Huế": "HUI", "Da Lat": "DLI", "Dalat": "DLI",
    "Can Tho": "VCA", "Quy Nhon": "UIH", "Qui Nhon": "UIH", "Buon Ma Thuot": "BMV", "Pleiku": "PXU",
    "Thanh Hoa": "THD", "Ha Long": "VDO", "Quang Ninh": "VDO", "Van Don": "VDO", "Dong Hoi": "VDH",
    "Dien Bien Phu": "DIN", "Dien Bien": "DIN", "Chu Lai": "VCL", "Tam Ky": "VCL", "Tuy Hoa": "TBB", "Ca Mau": "CAH",
    "Con Dao": "VCS", "Rach Gia": "VKG",
}
CITY_PATTERN = re.compile(r"\b(" + "|".join(sorted(map(re.escape, CITIES), key=len, reverse=True)) + r")\b([^,]*)")
FUTURE = re.compile(r"\((begins|resumes|ends|suspended)", re.IGNORECASE)


def read_csv(path):
    with open(path, encoding="utf-8", newline="") as file:
        return list(csv.DictReader(file))


def write_csv(path, fields, rows):
    with open(path, "w", encoding="utf-8", newline="") as file:
        writer = csv.DictWriter(file, fields, lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def plain_text(wikitext):
    text = re.sub(r"<!--.*?-->", "", wikitext, flags=re.S)
    text = re.sub(r"<ref[^>]*/>|<ref.*?</ref>", "", text, flags=re.S)
    text = re.sub(r"\[\[(?:[^|\]]*\|)?([^\]]*)\]\]", r"\1", text)
    text = re.sub(r"\{\{(?:nowrap|date)\|([^{}]*)\}\}", r"\1", text, flags=re.IGNORECASE)
    return re.sub(r"\{\{(?:cn|citation needed|efn|refn|sfn)\b[^{}]*\}\}", "", text, flags=re.IGNORECASE)


def destinations(wikitext):
    """Tập (hãng, mã sân bay đến) của các chuyến chở khách thường lệ."""
    text = plain_text(wikitext)
    template = re.search(r"\{\{airport(?: destination |-dest-)list", text, flags=re.IGNORECASE)
    if template is None:
        return None
    start = template.start()
    # Bảng đầu tiên là chở khách; bảng hàng hóa nằm sau dấu đóng đầu tiên
    table = text[start:text.find("}}", start)]
    found = set()
    names = "|".join(map(re.escape, AIRLINES))
    for airline, cell in re.findall(r"(?:\||\n)\s*(" + names + r")\s*\|([^|]*)", table):
        regular = re.split(r"'''[^']*(?:charter|seasonal)[^']*'''", cell, flags=re.IGNORECASE)[0]
        for city, note in CITY_PATTERN.findall(regular):
            if not FUTURE.search(note):
                found.add((AIRLINES[airline], CITIES[city]))
    return found


def main():
    names = read_csv(DATA / "airport_names.csv")
    source = {row["iata_code"]: row for row in read_csv(RAW / "ourairports.csv") if row["iata_code"]}
    airports = []
    for row in names:
        position = source[row["code"]]
        if position["iso_country"] != "VN" or position["scheduled_service"] != "yes":
            raise SystemExit(f"{row['code']}: OurAirports không ghi là sân bay Việt Nam có chuyến thường lệ")
        airports.append({"code": row["code"], "name": row["name"], "city": row["city"],
                         "latitude": f"{float(position['latitude_deg']):.4f}",
                         "longitude": f"{float(position['longitude_deg']):.4f}"})
    write_csv(DATA / "airports.csv", ["code", "name", "city", "latitude", "longitude"], airports)

    order = {row["code"]: i for i, row in enumerate(names)}
    listed = {}       # (hãng, a, b) -> tập trang có ghi
    for code in order:
        page = json.loads((RAW / f"wikipedia-{code}.json").read_text(encoding="utf-8"))["parse"]
        found = destinations(page["wikitext"])
        if found is None:
            raise SystemExit(f"{code}: không tìm thấy bảng điểm đến trong trang {page['title']}")
        print(f"{code}: {len(found)} đường bay nội địa (phiên bản trang {page['revid']})")
        for airline, other in found:
            if other != code:
                a, b = sorted((code, other), key=order.get)
                listed.setdefault((airline, a, b), set()).add(code)

    decisions = {}
    if (DATA / "route_decisions.csv").exists():
        for row in read_csv(DATA / "route_decisions.csv"):
            decisions[row["airline"], row["origin"], row["destination"]] = row
    for key in decisions:
        listed.setdefault(key, set())      # tuyến Wikipedia chưa ghi nhưng có nguồn khác

    airline_order = list(dict.fromkeys(AIRLINES.values()))
    rows = []
    for key in sorted(listed, key=lambda k: (airline_order.index(k[0]), order[k[1]], order[k[2]])):
        use = "yes" if len(listed[key]) == 2 else "no"
        if key in decisions:
            use = decisions[key]["use"]
        rows.append({"airline": key[0], "origin": key[1], "destination": key[2],
                     "listed_at": "+".join(sorted(listed[key], key=order.get)), "use": use,
                     "note": decisions[key]["reason"] if key in decisions else ""})
    write_csv(DATA / "routes.csv", ["airline", "origin", "destination", "listed_at", "use", "note"], rows)
    print(f"{len(rows)} tuyến theo hãng, dùng {sum(row['use'] == 'yes' for row in rows)}")


if __name__ == "__main__":
    main()
