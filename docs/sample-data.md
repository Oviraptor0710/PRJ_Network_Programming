# Dữ liệu chuyến bay mẫu

Đề tài không yêu cầu gọi API đặt chỗ thật của hãng (plan mục 1). Dữ liệu mẫu cần **giống thật** để demo thuyết phục, và **luôn còn hạn** vào ngày demo. Tài liệu này ghi dữ liệu lấy từ đâu, phần nào phải tự sinh, và sinh theo công thức gì. Toàn bộ dữ liệu do [db/seed.sql](../db/seed.sql) sinh ra khi chạy `make db`.

## 1. Có nguồn nào không?

| Loại dữ liệu | Có nguồn công khai? | Nguồn chọn | Giấy phép |
|---|---|---|---|
| Sân bay (tên, thành phố, mã IATA, tọa độ) | **Có**, nhưng chỉ cần 10 dòng | Tự ghi tay mã, tên, thành phố; đối chiếu được với [OurAirports](https://github.com/davidmegginson/ourairports-data) | Phạm vi công cộng (public domain), dùng tự do |
| Hãng bay (tên, mã IATA) | Có, nhưng chỉ cần 3 dòng | Tự ghi tay; đây là sự kiện công khai, không cần nguồn có giấy phép | — |
| Đường bay | Có nhưng **cũ** | [OpenFlights](https://openflights.org/data) có `routes.dat`, nhưng là ảnh chụp khoảng năm 2014 và không còn được duy trì | Open Database License (ODbL): phải ghi nguồn |
| **Lịch bay** (giờ cất cánh từng ngày) | **Không có nguồn miễn phí dùng được** | — | Các API như Aviationstack, Aviation Edge, Cirium, OAG chủ yếu thu phí cho lịch tương lai, hoặc giới hạn mục đích dùng |
| **Giá vé** | **Không có** (giá thay đổi theo từng lúc, các hãng không công bố dữ liệu) | Tự sinh, nhưng **chặn trên bằng giá trần của Nhà nước** (mục 4) | — |

Kết luận: dùng **sân bay thật** (ghi sẵn trong `db/seed.sql`), chọn **đường bay thật đang phổ biến**, còn **lịch bay và giá** sinh bằng script theo công thức có căn cứ. Đây cũng là cách các đồ án và hệ thống demo thường làm.

Không dùng API lịch bay trả phí vì: cần đăng ký, có giới hạn số lần gọi, có thể không cho dùng ngoài mục đích thử nghiệm, và demo sẽ phụ thuộc vào mạng. Dữ liệu sinh ra thì chạy được offline và lặp lại được.

## 2. Hãng bay

Plan yêu cầu ít nhất 3 hãng.

| Mã | Tên | Ghi chú |
|---|---|---|
| `VN` | Vietnam Airlines | Hãng lớn nhất, giá cao nhất |
| `VJ` | Vietjet Air | Hãng giá rẻ, nhiều đường bay nhất |
| `VU` | Vietravel Airlines | Hãng nhỏ, chỉ khai thác một số tuyến |

Không chọn Bamboo Airways vì các nguồn tìm được mâu thuẫn về việc hãng còn bán vé thường lệ hay không ([Vietnam Tourism](https://www.vietnamtourism.com/en/domestic-flights-in-vietnam-vietjet-vs-bamboo-vs-vietnam-airlines-honestly-compared)). Vietnam Airlines và Vietjet chở khoảng 90% hành khách nội địa nên hai hãng này là bắt buộc.

## 3. Sân bay và đường bay

**10 sân bay:** `HAN` Nội Bài, `SGN` Tân Sơn Nhất, `DAD` Đà Nẵng, `CXR` Cam Ranh (Nha Trang), `PQC` Phú Quốc, `HPH` Cát Bi (Hải Phòng), `VII` Vinh, `HUI` Phú Bài (Huế), `DLI` Liên Khương (Đà Lạt), `VCA` Cần Thơ.

**12 tuyến, mỗi tuyến bay cả hai chiều**, chọn quanh các điểm trục Hà Nội, TP.HCM, Đà Nẵng, Nha Trang, Phú Quốc mà các nguồn nhắc tới ([Sondax Travel](https://sondaxtravel.com/vietnam-domestic-flights), [Authentik Travel](https://authentiktravel.com/domestic-flights-vietnam)).

Khoảng cách tính bằng công thức haversine (khoảng cách trên mặt cầu giữa hai tọa độ) với bán kính Trái Đất 6371 km. Khoảng cách chỉ dùng để tính ra thời gian bay và giá trần trong bảng; database không lưu tọa độ hay khoảng cách.

| Tuyến | Khoảng cách (km) | Thời gian bay | Giá trần phổ thông (đ) |
|---|---|---|---|
| HAN–SGN | 1.160 | 2h10 | 3.400.000 |
| HAN–DAD | 628 | 1h20 | 2.250.000 |
| SGN–DAD | 605 | 1h20 | 2.250.000 |
| HAN–CXR | 1.088 | 2h05 | 3.400.000 |
| SGN–CXR | 309 | 0h50 | 1.700.000 |
| HAN–PQC | 1.244 | 2h20 | 3.400.000 |
| SGN–PQC | 300 | 0h50 | 1.700.000 |
| HAN–DLI | 1.088 | 2h05 | 3.400.000 |
| SGN–HPH | 1.112 | 2h05 | 3.400.000 |
| SGN–VII | 887 | 1h45 | 2.890.000 |
| SGN–HUI | 631 | 1h20 | 2.250.000 |
| HAN–VCA | 1.238 | 2h20 | 3.400.000 |

**Thời gian bay** = 20 phút (cất và hạ cánh) + khoảng cách ÷ 10,5 km/phút, làm tròn 5 phút. Công thức được hiệu chỉnh cho khớp số liệu thật: HAN–SGN khoảng 2h10 và HAN–DAD khoảng 1h15 ([Sondax Travel](https://sondaxtravel.com/vietnam-domestic-flights)).

`VN` và `VJ` bay cả 12 tuyến; `VU` bay 6 tuyến: HAN–SGN, HAN–DAD, SGN–DAD, HAN–PQC, SGN–PQC, SGN–HPH.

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

Giá trần chưa gồm thuế giá trị gia tăng và các khoản thu hộ. Cơ quan quản lý tính cự ly theo đường bay chính thức, có thể hơi khác khoảng cách haversine; với dữ liệu demo, sai lệch này chấp nhận được. Nên đối chiếu văn bản gốc trước khi bảo vệ, vì có thể đã có văn bản sửa đổi sau đầu năm 2026.

### 4.2. Công thức sinh giá

Giá phổ thông của một chuyến:

```
giá = giá trần × hệ số hãng × (1 + dao động)
      rồi làm tròn xuống đến 1.000 đ, không vượt giá trần

dao động = ((số ngày Unix của giờ bay × 7 + (mã chuyến % 2) × 3) % 10) / 40
```

| Thành phần | Giá trị |
|---|---|
| Hệ số hãng | `VN` 0,85; `VU` 0,65; `VJ` 0,55 (giữ đúng thứ tự giá thật: Vietnam Airlines đắt nhất) |
| Dao động | Từ 0% đến 22,5%, đổi theo ngày bay và mã chuyến chẵn hay lẻ |

Kết quả so với giá trần: `VN` khoảng 85–100%, `VU` khoảng 65–80%, `VJ` khoảng 55–67%.

**Thương gia:** = giá phổ thông × 2,2, làm tròn xuống đến 1.000 đ. Thông tư 44 chỉ quy định giá trần cho hạng phổ thông nên hạng thương gia không bị chặn.

Công thức **không dùng số ngẫu nhiên**, nên chạy lại trong cùng một ngày cho cùng dữ liệu. Cần thiết khi kiểm thử và khi hai người so kết quả.

## 5. Lịch bay: sinh theo ngày tương đối

**Quyết định: lịch bay sinh theo ngày tương đối với ngày chạy script**, không dùng ngày cố định.

Lý do: dữ liệu với ngày cố định sẽ hết hạn. Hôm nay là 10/12/2026, nếu cố định chuyến trong tuần này thì đến buổi bảo vệ mọi chuyến đã bay, không tìm kiếm hay đặt được.

- Sinh chuyến cho **21 ngày** kể từ ngày mai (giờ Việt Nam) so với lúc chạy `make db`. Trước buổi demo chạy lại `make db` là có dữ liệu mới.
- Mỗi tuyến, mỗi chiều: `VN` 2 chuyến/ngày, `VJ` 2 chuyến/ngày, `VU` 2 chuyến/ngày trên các tuyến của mình.
- Giờ cất cánh **cố định theo từng số hiệu**, lặp lại mỗi ngày như lịch bay thật (ví dụ `VN102` luôn cất cánh 07:00): `VN` 07:00 và 17:00, `VJ` 07:30 và 17:30, `VU` 08:00 và 18:00.
- Số hiệu: mã hãng + 3 chữ số (102 đến 149), mỗi tuyến, chiều và khung giờ một số riêng.
- Tổng: 120 chuyến/ngày × 21 ngày = 2.520 chuyến.
- Quy tắc "không được hủy vé phổ thông khi còn dưới 24 giờ": chạy `make db` sau 08:00 sáng thì các chuyến sáng hôm sau đều còn dưới 24 giờ, đặt vé trên các chuyến đó để demo.

## 6. Sơ đồ ghế

Lấy cảm hứng từ máy bay thân hẹp Airbus A321 mà các hãng nội địa dùng nhiều, nhưng thu nhỏ cho demo:

| Hạng | Hàng | Ghế mỗi hàng | Số ghế |
|---|---|---|---|
| Thương gia | 1–2 | A, C, D, F (2–2) | 8 |
| Phổ thông | 10–15 | A, B, C, D, E, F (3–3) | 36 |

Không có hàng 3–9. 44 ghế/chuyến × 2.520 chuyến = 110.880 dòng trong bảng `seats`; file database khoảng 10 MB.

Mọi hãng dùng chung sơ đồ này cho đơn giản. Thực tế Vietjet không có khoang thương gia riêng mà bán hạng SkyBoss; ghi rõ khi demo.

## 7. Tài khoản để demo

`make db` không tạo sẵn tài khoản nào. Đăng ký bằng client, ví dụ `demo1`, `demo2` để demo hai client tranh cùng một ghế. Tài khoản quản trị: đăng ký rồi đặt `is_admin = 1` trong database (lệnh ở README).

## 8. Cách script hoạt động

`make db` xóa `build/flight.db` cũ, tạo bảng từ `db/schema.sql`, rồi chạy `db/seed.sql`:

1. Chèn 3 hãng và 10 sân bay.
2. Tạo các bảng tạm: tuyến (nhân đôi theo chiều ngược lại), hệ số hãng, khung giờ, 21 ngày, mốc 00:00 hôm nay theo giờ Việt Nam.
3. Ghép các bảng tạm để chèn chuyến bay, rồi giá phổ thông và giá thương gia.
4. Chèn ghế cho mọi chuyến theo sơ đồ ở mục 6, rồi xóa các bảng tạm.

Script chỉ dùng SQL, chạy bằng công cụ dòng lệnh `sqlite3`; không cần mạng hay thư viện ngoài.

## 9. Nguồn

- OurAirports: [github.com/davidmegginson/ourairports-data](https://github.com/davidmegginson/ourairports-data) (public domain; để đối chiếu mã và tên sân bay).
- OpenFlights: [openflights.org/data](https://openflights.org/data) (ODbL; dữ liệu đường bay cũ, chỉ để tham khảo).
- Giá trần: Thông tư 44/2024/TT-BGTVT, qua [Thư viện Pháp luật](https://thuvienphapluat.vn/chinh-sach-phap-luat-moi/vn/ho-tro-phap-luat/chinh-sach-moi/76333/gia-tran-ve-may-bay-noi-dia-hang-pho-thong-tu-ngay-01-01-2025) và [Đại biểu Nhân dân](https://daibieunhandan.vn/bo-giao-thong-van-tai-quy-dinh-tran-gia-ve-may-bay-noi-dia-tu-112025-post398367.html).
- Hãng và đường bay nội địa: [Vietnam Tourism](https://www.vietnamtourism.com/en/domestic-flights-in-vietnam-vietjet-vs-bamboo-vs-vietnam-airlines-honestly-compared), [Sondax Travel](https://sondaxtravel.com/vietnam-domestic-flights), [Authentik Travel](https://authentiktravel.com/domestic-flights-vietnam).
- API lịch bay (đã cân nhắc, không dùng): [Aviationstack](https://www.aviationstack.com/), [Geekflare — so sánh API dữ liệu chuyến bay 2026](https://geekflare.com/guides/flight-data-api/).
