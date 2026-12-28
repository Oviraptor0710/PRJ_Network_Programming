# Dữ liệu chuyến bay mẫu

Đề tài không yêu cầu gọi API đặt chỗ thật của hãng (plan mục 1). Dữ liệu mẫu cần **giống thật** để demo thuyết phục, và **còn hạn** vào ngày demo. Tài liệu này ghi dữ liệu lấy từ đâu, phần nào phải tự sinh, và sinh theo công thức gì.

## 1. Nguồn và quy trình

| Dữ liệu | Nguồn | Thật hay tự sinh |
|---|---|---|
| Mã, tọa độ sân bay | [OurAirports](https://ourairports.com/data/), phạm vi công cộng (public domain) | Thật |
| Tên tiếng Việt, thành phố | Ghi tay trong `data/airport_names.csv`, vì tên ở OurAirports không dấu | Thật |
| Hãng nào bay tuyến nào | Bảng điểm đến của 22 trang sân bay trên Wikipedia tiếng Anh (CC BY-SA 4.0), lấy ngày 27/12/2026 | Thật, theo mức chính xác của Wikipedia |
| Giờ bay, số hiệu chuyến | `make_schedule.py` | **Tự sinh**: không có nguồn miễn phí đủ dùng |
| Giá vé | Công thức ở mục 4 | **Tự sinh**, chặn trên bằng giá trần của Nhà nước |
| Ghế | Sơ đồ ở mục 6 | **Tự sinh** |

```
fetch_sources.py → data/raw/ → extract_routes.py → data/airports.csv, routes.csv
                                                 → make_schedule.py → data/schedule.csv
                                                 → build_seed.py → db/seed.sql → make db
```

Các script nằm trong `scripts/sample_data/`, chỉ cần Python 3. `make sample-data` chạy lần lượt cả bốn. Chỉ bước đầu cần mạng, và bỏ qua file đã có trong `data/raw/` (không commit); muốn lấy bản mới thì xóa thư mục đó. File CSV và `db/seed.sql` được commit, nên `make db`, kiểm thử và demo **không cần mạng hay Python**.

`build_seed.py` kiểm tra mã, chiều về, số hiệu trùng, giờ và thời gian bay trước khi ghi; có lỗi thì không ghi `db/seed.sql`.

## 2. Hãng bay

Plan yêu cầu ít nhất 3 hãng.

| Mã | Tên | Số tuyến hai chiều | Chuyến mỗi ngày | Hệ số giá | Ghi chú |
|---|---|---|---|---|---|
| `VN` | Vietnam Airlines | 42 | 90 | 0,85 | Hãng lớn nhất, giá cao nhất |
| `VJ` | Vietjet Air | 45 | 96 | 0,55 | Hãng giá rẻ, nhiều đường bay nhất |
| `VU` | Vietravel Airlines | 6 | 14 | 0,65 | Hãng nhỏ |
| `QH` | Bamboo Airways | 14 | 34 | 0,75 | Wikipedia ghi đang bay thường lệ |
| `9G` | Sun PhuQuoc Airways | 10 | 26 | 0,80 | Hãng mới, tập trung quanh Phú Quốc |

## 3. Sân bay và đường bay

**22 sân bay** Việt Nam mà OurAirports ghi là có chuyến thường lệ, xem [data/airports.csv](../data/airports.csv). **56 tuyến hai chiều**, xem [data/routes.csv](../data/routes.csv).

Wikipedia có chỗ mâu thuẫn: một tuyến có thể chỉ được ghi ở trang của một đầu. Quy tắc:

- Hãng được ghi ở trang của **cả hai đầu**: dùng.
- Chỉ ở một đầu: bỏ (`use = no`), cột `listed_at` cho biết trang nào ghi.
- [data/route_decisions.csv](../data/route_decisions.csv) ghi tay các ngoại lệ kèm lý do, và được ưu tiên hơn hai quy tắc trên.
- Không lấy tuyến quốc tế, chuyến thuê, chuyến theo mùa và tuyến chưa khai thác.

Khoảng cách tính bằng công thức haversine (khoảng cách trên mặt cầu giữa hai tọa độ) với bán kính Trái Đất 6371 km, chỉ dùng để tính thời gian bay và giá trần; database không lưu.

**Thời gian bay** = 20 phút (cất và hạ cánh) + khoảng cách ÷ 10,5 km/phút, làm tròn 5 phút. Chặng dưới 500 km tới Cà Mau, Rạch Giá, Côn Đảo dùng 7,5 km/phút vì thường bay bằng máy bay cánh quạt. Công thức được hiệu chỉnh cho khớp số liệu thật: HAN–SGN khoảng 2h10 và HAN–DAD khoảng 1h15 ([Sondax Travel](https://sondaxtravel.com/vietnam-domestic-flights)).

## 4. Giá vé

### 4.1. Căn cứ: giá trần của Nhà nước

[Thông tư 44/2024/TT-BGTVT](https://thuvienphapluat.vn/chinh-sach-phap-luat-moi/vn/ho-tro-phap-luat/chinh-sach-moi/76333/gia-tran-ve-may-bay-noi-dia-hang-pho-thong-tu-ngay-01-01-2025) quy định giá **tối đa** vé hạng phổ thông nội địa một chiều, hiệu lực từ 1/1/2025 ([Đại biểu Nhân dân](https://daibieunhandan.vn/bo-giao-thong-van-tai-quy-dinh-tran-gia-ve-may-bay-noi-dia-tu-112025-post398367.html)):

| Cự ly | Giá trần (đ/vé/chiều) |
|---|---|
| Dưới 500 km | 1.700.000 (1.600.000 với đường bay phát triển kinh tế–xã hội) |
| 500 đến dưới 850 km | 2.250.000 |
| 850 đến dưới 1.000 km | 2.890.000 |
| 1.000 đến dưới 1.280 km | 3.400.000 |
| Từ 1.280 km | 4.000.000 |

Dữ liệu mẫu không phân biệt đường bay phát triển kinh tế–xã hội, nên mọi tuyến dưới 500 km dùng mức 1.700.000 đ. Giá trần chưa gồm thuế giá trị gia tăng và các khoản thu hộ. Cơ quan quản lý tính cự ly theo đường bay chính thức, có thể hơi khác khoảng cách haversine; với dữ liệu demo, sai lệch này chấp nhận được. Nên đối chiếu văn bản gốc trước khi bảo vệ, vì có thể đã có văn bản sửa đổi sau đầu năm 2026.

### 4.2. Công thức sinh giá

Giá phổ thông của một chuyến:

```
giá = giá trần × hệ số hãng × (1 + dao động)
      rồi làm tròn xuống đến 1.000 đ, không vượt giá trần

dao động = ((số ngày Unix của giờ bay × 7 + (mã chuyến % 2) × 3) % 10) / 40
```

| Thành phần | Giá trị |
|---|---|
| Hệ số hãng | Cột hệ số ở mục 2, do nhóm tự đặt (Vietnam Airlines đắt nhất, Vietjet rẻ nhất) |
| Dao động | Từ 0% đến 22,5%, đổi theo ngày bay và mã chuyến chẵn hay lẻ |

Kết quả so với giá trần: `VN` khoảng 85–100%, `9G` 80–98%, `QH` 75–92%, `VU` 65–80%, `VJ` 55–67%.

**Thương gia:** = giá phổ thông × 2,2, làm tròn xuống đến 1.000 đ. Thông tư 44 chỉ quy định giá trần cho hạng phổ thông nên hạng thương gia không bị chặn.

Công thức **không dùng số ngẫu nhiên**, nên chạy lại trong cùng một ngày cho cùng dữ liệu. Cần thiết khi kiểm thử và khi hai người so kết quả.

## 5. Lịch bay: sinh theo ngày tương đối

**Quyết định: lịch bay sinh theo ngày tương đối với ngày chạy `make db`**, không dùng ngày cố định, để dữ liệu không hết hạn trước buổi demo.

- Sinh chuyến cho **60 ngày** kể từ ngày mai (giờ Việt Nam). Chạy `make db` một lần là đủ nếu demo trong 60 ngày đó và lược đồ không đổi. Đổi số ngày ở `DAYS` trong `build_seed.py`.
- Mỗi hãng 2 chuyến mỗi chiều mỗi ngày trên HAN–SGN, HAN–DAD, SGN–DAD; 1 chuyến trên các tuyến khác.
- Giờ cất cánh **cố định theo từng số hiệu**, lặp lại mỗi ngày. Chuyến về cất cánh 45 phút sau khi chuyến đi hạ cánh.
- Tổng: 260 chuyến/ngày × 60 ngày = 15.600 chuyến.
- Ngày nào trong 60 ngày cũng có chuyến sắp bay, nên luôn demo được quy tắc "không được hủy vé phổ thông khi còn dưới 24 giờ".

**Dùng giờ bay thật cho một số chuyến:** sửa dòng trong `data/schedule.csv` và đổi cột `source` khác `generated` (ví dụ tên trang và ngày xem). `make_schedule.py` giữ nguyên các dòng đó. Phải nhập đủ các chuyến của hãng trên chiều đó, vì script không sinh thêm chuyến nào cho chiều đã nhập tay.

## 6. Sơ đồ ghế

Lấy cảm hứng từ máy bay thân hẹp Airbus A321 mà các hãng nội địa dùng nhiều, nhưng thu nhỏ cho demo:

| Hạng | Hàng | Ghế mỗi hàng | Số ghế |
|---|---|---|---|
| Thương gia | 1–2 | A, C, D, F (2–2) | 8 |
| Phổ thông | 10–15 | A, B, C, D, E, F (3–3) | 36 |

Không có hàng 3–9. 44 ghế/chuyến × 15.600 chuyến = 686.400 dòng trong bảng `seats`; file database khoảng 61 MB, tạo mất khoảng 4 giây.

Mọi hãng dùng chung sơ đồ này cho đơn giản. Thực tế Vietjet không có khoang thương gia riêng mà bán hạng SkyBoss; ghi rõ khi demo.

## 7. Tài khoản để demo

`make db` không tạo sẵn tài khoản nào. Có hai cách có tài khoản.

**Người dùng mẫu:** `make demo-data` thêm khoảng 1.200 người dùng và 75 ngày lịch sử đặt vé vào `build/flight.db`. Đây là dữ liệu **mô phỏng**, do `make_demo_users.py` sinh theo đúng quy tắc, phí và câu thông báo của server, không phải người dùng thật.

- Chỉ thêm, không sửa tài khoản và vé đã có. Script tự sao lưu database trước, và từ chối chạy lần thứ hai.
- Tắt server trước khi chạy. `make db` xóa hết, nên phải chạy `make demo-data` lại sau đó.
- Đăng nhập bằng `ngocanh95`, mật khẩu `Demo@2026` (mọi tài khoản mẫu dùng chung). Tài khoản này có đủ vé đã bay, sắp bay, đã đổi, đã hoàn, đơn thất bại, hết hạn, tự hủy, và một chuyến vừa bị hãng đổi giờ.
- Email có đuôi `.example` (đuôi dành riêng, không tới ai), vì server gửi email cho khách khi hoãn chuyến. Muốn nhận thư của `ngocanh95`: `make demo-data ARGS="--main-email ten@gmail.com"`.
- Giao dịch VNPAY của vé mẫu không có thật, nên hủy vé mẫu thì VNPAY không hoàn được tiền. Demo hoàn tiền bằng vé vừa trả qua sandbox.

**Tự đăng ký:** đăng ký bằng client, ví dụ `demo1`, `demo2` để demo hai client tranh cùng một ghế. Tài khoản quản trị: đăng ký rồi đặt `is_admin = 1` trong database (lệnh ở README).

## 8. Cách script hoạt động

`make db` xóa `build/flight.db` cũ, tạo bảng từ `db/schema.sql`, rồi chạy `db/seed.sql`:

1. Chèn 5 hãng và 22 sân bay.
2. Tạo các bảng tạm: hệ số hãng, lịch bay một ngày, 60 ngày, mốc 00:00 hôm nay theo giờ Việt Nam.
3. Ghép các bảng tạm để chèn chuyến bay, rồi giá phổ thông và giá thương gia.
4. Chèn ghế cho mọi chuyến theo sơ đồ ở mục 6, rồi xóa các bảng tạm.

`db/seed.sql` chỉ dùng SQL, chạy bằng công cụ dòng lệnh `sqlite3`; không cần mạng hay thư viện ngoài.

## 9. Nguồn

- Sân bay: [OurAirports](https://ourairports.com/data/) (public domain).
- Đường bay: Wikipedia tiếng Anh, bảng "Airlines and destinations" của 22 sân bay, ví dụ [Noi Bai International Airport](https://en.wikipedia.org/wiki/Noi_Bai_International_Airport); giấy phép [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/).
- Đường bay của Vietravel Airlines: [VnEconomy](https://vneconomy.vn/vietravel-airlines-mo-rong-mang-duong-bay-noi-dia-va-quoc-te-trong-dip-he-2026.htm), [Nhân Dân](https://nhandan.vn/vietravel-airlines-mo-rong-mang-duong-bay-noi-dia-va-quoc-te-trong-dip-he-2026-post969493.html), [Đại biểu Nhân dân](https://daibieunhandan.vn/vietravel-airlines-dua-vao-khai-thac-tro-lai-duong-bay-noi-dia-ket-noi-ha-noi-va-da-lat-10430756.html), [thông cáo của hãng](https://www.vietravelairlines.com/vn/vi/ve-vietravel-airlines/tin-tuc/vietravel-airlines-dua-vao-khai-thac-02-duong-bay-moi-ket-noi-tp-ho-chi-minh-voi-thanh-hoa-va-hai-phong-688).
- Giá trần: Thông tư 44/2024/TT-BGTVT, qua [Thư viện Pháp luật](https://thuvienphapluat.vn/chinh-sach-phap-luat-moi/vn/ho-tro-phap-luat/chinh-sach-moi/76333/gia-tran-ve-may-bay-noi-dia-hang-pho-thong-tu-ngay-01-01-2025) và [Đại biểu Nhân dân](https://daibieunhandan.vn/bo-giao-thong-van-tai-quy-dinh-tran-gia-ve-may-bay-noi-dia-tu-112025-post398367.html).
- Đã cân nhắc, không dùng: [OpenFlights](https://openflights.org/data) (đường bay dừng ở năm 2014); [AeroDataBox](https://aerodatabox.com/) và [Aviationstack](https://aviationstack.com/) (cần khóa API, gói miễn phí ít lượt gọi).
