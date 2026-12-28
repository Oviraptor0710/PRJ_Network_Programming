# Kế hoạch kiểm thử đơn vị

Tài liệu này mô tả cách chọn test, các giá trị biên và cách đo độ phủ. Kiểm thử chịu tải nằm ở [load-test-plan.md](load-test-plan.md).

## 1. Cách chạy

```bash
make test        # chạy mọi test đơn vị
make coverage    # chạy mọi test, đo độ phủ và xuất báo cáo (cần gcc 14 trở lên)
```

Cả hai lệnh đều chạy hết mọi chương trình test, không dừng khi có test sai, rồi tổng kết ở cuối. `make test` lưu những gì từng chương trình in ra vào `build/test_logs/<tên>.log`.

`make coverage` build bản riêng trong `build/unit_test/`. Mỗi lần chạy lưu hai file cùng tên ở đó:

- `result-<ngày>-<giờ>.md`: báo cáo gồm tổng hợp, từng chương trình test, độ phủ từng hàm, chỗ chưa phủ kèm lý do và danh sách mọi test.
- `result-<ngày>-<giờ>.json`: cùng số liệu, để vẽ biểu đồ hoặc xử lý tiếp.

`make clean` xóa cả `build/`. Kết quả dùng cho báo cáo phải đo trên mã đã commit, rồi chép vào `docs/unit-test-results/`.

## 2. Cách chọn test

1. **Giá trị biên.** Với mỗi giới hạn, thử giá trị ngay dưới, đúng tại và ngay trên biên.
2. **Mỗi test chỉ sai một chỗ.** Test bắt đầu từ một yêu cầu hợp lệ rồi đổi đúng một trường, nên biết chắc lỗi do trường đó.
3. **Bổ sung theo độ phủ.** Nhánh hoặc đường nào chưa đi thì thêm test cho nó, hoặc ghi lý do nó không thể xảy ra.

Hàm `static` được gọi qua hàm công khai, ví dụ `is_valid_passenger` qua `booking_create`. Giờ hệ thống được thay bằng giờ cố định, nên thử được đúng từng giây. Lỗi database được tạo bằng cách cho đúng một câu SQL thất bại.

## 3. Các biên được thử

| File test | Mã | Giới hạn | Không hợp lệ | Hợp lệ |
|---|---|---|---|---|
| `test_booking.c` | BK | Số khách | 0, 10 | 1, 2, 8, 9 |
| | | Họ tên (byte) | 0, 151 | 1, 150 |
| | | Số giấy tờ (ký tự) | 0, 21 | 1, 20 |
| | | Điện thoại liên hệ (chữ số) | 0, 7, 21 | 8, 20 |
| | | Ngày sinh | 31/12/1899, ngày mai | 01/01/1900, hôm nay |
| | | Đơn đang chờ thanh toán | 2 | 0, 1 |
| | | Chuyến về cất cánh so với lúc chuyến đi hạ cánh | cùng lúc | sau 1 giây |
| | | Ghế trống cho 9 khách | 8 | 9 |
| `test_flight.c` | FL | Tháng | 00, 13 | 01, 12 |
| | | Ngày trong tháng | 00, 32, 31/04, 30/02 | 01, 31, 30/04 |
| | | Ngày 29/02 | 1900, 2023 | 2000, 2024 |
| | | Thời gian còn lại để đặt vé | 3 giờ thiếu 1 giây | 3 giờ, 3 giờ 1 giây |
| `test_cancel.c` | CN | Hạn hủy vé phổ thông | 24 giờ thiếu 1 giây | 24 giờ |
| | | Hạn hủy vé thương gia | 3 giờ thiếu 1 giây | 3 giờ |
| | | Chuyến trễ được hủy miễn phí | trễ 3 giờ thiếu 1 giây | trễ 3 giờ |
| `test_auth.c` | AU | Tên đăng nhập (ký tự) | 0, 3, 33 | 4, 32 |
| | | Mật khẩu (ký tự) | 0, 7, 129 | 8, 128 |
| | | Byte trong mật khẩu | 0x20, 0x7F | 0x21, 0x7E |
| | | Email (byte) | 2, 255 | 5, 254 |
| | | Điện thoại tài khoản (ký tự) | 21, chỉ có `+` | 0, 1, 19, 20 |
| `test_framer.c` | FR | Độ dài dòng, không tính LF (byte) | 4096 | 0, 4094, 4095 |
| | | Bộ đệm nhận (byte) | 8193 | 0, 1, 8191, 8192 |
| `test_codec.c` | CD | Số trường | 65 | 1, 63, 64 |
| | | Byte mã hóa `%XX` | `%00` | `%01`, `%FF` |
| | | Dòng gửi đi, tính cả LF (byte) | 4097 | 4096 |

Phí hủy vé không có giá trị "không hợp lệ" mà đổi số tiền hoàn. Giá vé kém phí 1 đồng hoặc bằng phí thì hoàn 0, hơn phí 1 đồng thì hoàn 1 đồng.

## 4. Các loại phủ

| Loại | Ý nghĩa | Cách đo |
|---|---|---|
| Câu lệnh | Dòng mã đã chạy | `gcov` |
| Nhánh | Mỗi điều kiện đơn có lúc đúng, có lúc sai. `gcov` tách từng vế của `&&` và `\|\|` | `gcov -b` |
| Điều kiện | MC/DC: từng điều kiện đơn tự nó làm đổi kết quả của cả biểu thức. Chặt hơn phủ điều kiện thông thường | `gcov -g` |
| Đường cơ sở | Các đường độc lập đi từ đầu đến cuối hàm | `tests/unit_report.py` |

**Đường cơ sở.** Số đường cần đi của một hàm là số điều kiện đơn cộng 1 (độ phức tạp cyclomatic), trừ các đường không thể xảy ra. Công cụ ghi số lần chạy từng nhánh trong mỗi test thành một hàng của ma trận; hạng của ma trận là số đường độc lập đã đi. Hai test đi cùng một đường chỉ được tính một lần.

**Không thể phủ.** Lý do được ghi trong `UNREACHABLE` và `IMPOSSIBLE_PATHS` ở `tests/unit_report.py` và in ra báo cáo. Nhánh loại này vẫn nằm trong mẫu số của phủ nhánh và phủ điều kiện, nên hai cột đó có thể dưới 100%.

## 5. Phạm vi

Mục tiêu phủ hết chỉ áp dụng cho 27 hàm trong `SCOPE` của `tests/unit_report.py`: kiểm tra dữ liệu và tạo đặt chỗ, đọc ngày và hạn đặt vé, hạn và phí hủy vé, kiểm tra tài khoản, tách dòng và mã hóa trường.

Không nằm trong phạm vi:

- Tầng xử lý lệnh (`*_handler.c`, `dispatch.c`): kiểm bằng `make integration`.
- Giao diện GTK, luồng và socket.
- Quy tắc đổi vé: đã có test chức năng ở `test_tickets.c`, chưa thiết kế theo biên.

## 6. Kết quả trước và sau

Đo bằng cùng một công cụ, ngày 28/12/2026.

| | Trước | Sau |
|---|---:|---:|
| Chương trình test | 18 | 23 |
| Test thiết kế theo biên và đường đi | 0 | 237 |
| 27 hàm trong phạm vi: câu lệnh | 129/275 (46,9%) | 275/275 (100%) |
| 27 hàm trong phạm vi: nhánh | 91/302 (30,1%) | 301/304 (99,0%) |
| 27 hàm trong phạm vi: điều kiện | 90/302 (29,8%) | 301/304 (99,0%) |
| 27 hàm trong phạm vi: đường cơ sở | không đo được | 172/172 (100%) |
| Mọi file được liên kết vào test: câu lệnh | 3283/3971 (82,7%) | 3470/3971 (87,4%) |
| Mọi file được liên kết vào test: nhánh | 1648/2809 (58,7%) | 1884/2811 (67,0%) |

- Đường cơ sở chỉ đo được với test dùng `check_case`, nên các test cũ không có số này.
- Mẫu số của phủ nhánh tăng 2 vì bản sửa lỗi dưới đây thêm một điều kiện.
- Hai dòng "mọi file" có thể lệch vài đơn vị giữa các lần chạy, vì một số test dùng luồng và socket thật. Số liệu của 27 hàm không đổi.
- 3 nhánh còn thiếu đều không thể xảy ra khi chạy bình thường.

**Lỗi tìm được.** `auth_is_valid_phone` chấp nhận số điện thoại chỉ có dấu `+` khi đăng ký và sửa hồ sơ. Test AU-44 phát hiện lỗi này và nay đã đạt.
