# Kịch bản kiểm thử chịu tải

Tài liệu này chốt cách đo và ngưỡng đạt **trước khi đo chính thức**. Công cụ đo là [tests/load_test.py](../tests/load_test.py), chạy bằng `make load`; không cần viết thêm mã.

**Trạng thái:** đã chốt ngày 27/12/2026. Từ đây không đổi ngưỡng, kịch bản hay mô hình tải; nếu buộc phải đổi thì ghi lý do vào báo cáo và đo lại phần bị ảnh hưởng.

Kết quả gốc lưu ở `docs/load-test-results/`, báo cáo tổng hợp ở `docs/load-test-report.md`. Hai mục này được tạo khi đo chính thức.

## 1. Mục tiêu

1. Server phục vụ tốt được bao nhiêu client cùng lúc?
2. Khi quá tải, điểm nghẽn nằm ở đâu?
3. Khi quá tải, dữ liệu có còn đúng không, có bán trùng ghế không?
4. Sau quá tải, bao lâu thì server hoạt động bình thường trở lại?

## 2. Môi trường

Đo trên máy host server. Client giả lập chạy trên cùng máy đó.

| Thành phần | Giá trị |
|---|---|
| CPU | AMD Ryzen 5 6600H, 12 CPU logic |
| Bộ nhớ | 6,6 GiB cấp cho WSL2, thêm 2 GiB swap |
| Hệ điều hành | Ubuntu 26.04.1 LTS trên WSL2, nhân 6.6.87.2 |
| Ổ đĩa vật lý | SSD |
| Hệ thống file chứa dự án | ext4 trong WSL2, không dùng `/mnt/c` hay `/mnt/d` |
| Trình biên dịch | gcc 15.2.0, tối ưu `-O2` |
| Database | SQLite 3.46.1, chế độ WAL (ghi nhật ký trước, đọc và ghi không chặn nhau) |
| Python (công cụ đo) | 3.14.4 |
| Kết nối | `127.0.0.1` |

Dự án phải nằm trên ext4, ví dụ `~/PRJ_Network_Programming`. Ổ Windows gắn vào WSL2 (`/mnt/d`) dùng giao thức 9p: ghi file chậm hơn nhiều, và chế độ WAL cần bộ nhớ dùng chung giữa các kết nối nên không được SQLite bảo đảm trên hệ thống file qua mạng như vậy. Đo ở đó là đo ổ gắn ngoài chứ không phải server.

Dữ liệu ban đầu của mỗi lần đo, tạo mới từ `db/schema.sql` và `db/seed.sql`:

- 2.520 chuyến bay trên 24 chặng
- 110.880 ghế: 90.720 ghế phổ thông, 20.160 ghế thương gia
- Mỗi client một tài khoản; chưa có đơn nào

VNPAY được giả lập: sau mỗi lệnh `PAY`, công cụ tự gửi IPN (thông báo kết quả thanh toán) đã ký tới server. Server không gửi email.

## 3. Mô hình tải

| Tham số | Giá trị |
|---|---|
| Tỷ lệ hành động | 65% `SEARCH`, 15% `SEATMAP`, 10% `PING`, 10% đặt vé (`BOOK`, `PAY`, rồi IPN) |
| Thời gian nghỉ giữa hai lệnh | Ngẫu nhiên 0,5 đến 1,5 giây, trung bình 1 giây |
| Thời gian để toàn bộ client vào | 10 giây |
| Làm nóng, không tính vào kết quả | 5 giây |
| Thời gian đo mỗi mức | 60 giây |
| Thời gian chờ phản hồi tối đa | 10 giây |
| Số lần đo mỗi mức | 3, lấy trung vị |

Mỗi client gửi một lệnh, chờ phản hồi, nghỉ rồi mới gửi lệnh tiếp. Vì vậy số yêu cầu mỗi giây là kết quả đo, không phải giá trị đặt trước.

## 4. Chỉ số

p95 là mức mà 95% số yêu cầu có độ trễ không vượt quá.

| Nhóm | Chỉ số |
|---|---|
| Người dùng cảm nhận | 1. Độ trễ theo từng lệnh: trung vị, p95, p99, lớn nhất |
| | 2. Thời gian kết nối |
| | 3. Số yêu cầu thành công mỗi giây |
| | 4. Tỷ lệ lỗi do server |
| Tính đúng đắn | 5. Không bán trùng ghế |
| | 6. Số vé, ghế, đơn và lần trả tiền khớp nhau |
| Tài nguyên server | 7. CPU |
| | 8. Bộ nhớ |
| | 9. Số luồng |
| | 10. Số file đang mở |
| | 11. Tốc độ ghi đĩa |
| Điểm nghẽn | 12. Thời gian chờ khóa ghi SQLite và số lần hết hạn chờ |
| | 13. Số lần tràn hàng đợi `listen` (tính cho cả máy) |
| | 14. Số gói TCP gửi lại (tính cho cả máy) |
| Độ tin cậy của phép đo | 15. CPU của tiến trình giả lập client |
| Ổn định | 16. Thời gian phục hồi sau quá tải |

Cách phân loại phản hồi (mã ở [protocol.md](protocol.md) mục 6.3):

- **Lỗi do server:** 900, 901, 903, quá thời gian chờ, bị ngắt kết nối.
- **Không phải lỗi:** 220 (ghế đã có người), 221 (hết ghế).
- **Lỗi kịch bản:** các mã lỗi khác. Nếu xuất hiện thì phải tìm nguyên nhân trước khi dùng kết quả.

## 5. Ngưỡng đạt

| Mã | Tiêu chí | Ngưỡng |
|---|---|---|
| N1 | p95 của từng lệnh `PING`, `SEARCH`, `SEATMAP` | ≤ 200 ms |
| N2 | p95 của từng lệnh `BOOK`, `PAY`, IPN | ≤ 1.000 ms |
| N3 | Tỷ lệ lỗi do server | < 1% |
| N4 | Số lỗi dữ liệu, gồm cả bán trùng ghế | 0, trong **mọi** lần đo |
| N5 | Thời gian phục hồi | ≤ 10 giây |

**Công suất của hệ thống** là mức client cao nhất mà mức đó và mọi mức thấp hơn đều đạt N1 đến N4.

**Điểm gãy** là khoảng giữa hai mức liền nhau mà số yêu cầu thành công mỗi giây ngừng tăng theo số client, trong khi độ trễ hoặc lỗi tăng vọt.

## 6. Các kịch bản

### KB1. Tải nhẹ

- **Mục đích:** lấy số liệu chuẩn khi server còn rảnh.
- **Tải:** 64 client.
- **Đạt khi:** N1, N2, N3, N4.

```bash
make load ARGS="--clients 64 --duration 60 --repeat 3"
```

### KB2. Tăng tải dần

- **Mục đích:** tìm công suất, điểm gãy và nguyên nhân nghẽn.
- **Tải:** 200, 500, 600, 700, 800, 900, 1.000 client.
- **Đánh giá:** xét N1 đến N4 ở từng mức. Có mức không đạt là bình thường, vì mục đích là tìm giới hạn; riêng N4 phải đạt ở mọi mức.
- **Tìm nguyên nhân:** so p95 của `BOOK` với p95 của thời gian chờ khóa ghi, và xem CPU đã hết chưa.

```bash
make load ARGS="--clients 200,500,600,700,800,900,1000 --duration 60 --repeat 3"
```

### KB3. Chạm và vượt giới hạn kết nối

- **Mục đích:** kiểm tra server khi đạt và vượt giới hạn 2.000 client (`MAX_CLIENTS`).
- **Tải:** 2.000 và 2.100 client.
- **Đạt khi:**
  - Server không sập và đạt N4.
  - Ở mức 2.000: không client nào bị từ chối vì đủ chỗ.
  - Ở mức 2.100: đúng 100 client bị từ chối. Đếm tổng của "nhận 903" và "bị đóng trước HELLO", vì server đóng kết nối ngay sau khi gửi 903 nên client có thể không đọc được mã này.
- Ghi lại độ trễ và tỷ lệ lỗi, nhưng không xét N1 đến N3.

```bash
make load ARGS="--clients 2000,2100 --duration 60 --repeat 3"
```

### KB4. Tranh một ghế

- **Mục đích:** kiểm tra server không bán một ghế cho hai người.
- **Tải:** 64 và 500 client cùng gửi `BOOK` cho một ghế, mỗi client một lần.
- **Đạt khi:** đúng một đơn giữ được ghế và đạt N4, trong cả 3 lần đo. Các client còn lại nhận 220; nếu có 900/901 thì ghi số lượng vào báo cáo.

```bash
make load ARGS="--scenario race --clients 64,500 --repeat 3"
```

### KB5. Phục hồi sau quá tải

- **Mục đích:** đo xem server có tự trở lại bình thường không và mất bao lâu.
- **Tải:** 200 client trong 60 giây, tăng lên 1.000 client trong 60 giây, rồi giảm về 200 client và theo dõi 60 giây.
- **Cách tính:** từ lúc giảm tải đến giây đầu tiên mà từ đó 5 giây liền `BOOK`, `PAY` và IPN không lỗi và p95 không vượt ngưỡng. Ngưỡng này là 100 ms hoặc gấp đôi p95 lúc bình thường, lấy số lớn hơn.
- **Đạt khi:** N4 và N5. Nếu server chậm lại sau khi đã phục hồi thì ghi số giây chậm vào báo cáo.

```bash
make load ARGS="--scenario recovery --clients 1000 --duration 60 --repeat 3"
```

## 7. Cách tiến hành

1. Commit mã nguồn và ghi lại mã commit. Không sửa server cho đến khi đo xong.
2. Trên máy host, kiểm tra `df -T .` ở thư mục dự án hiện `ext4`, và tắt server thật để nó không dùng chung CPU, ổ đĩa.
3. Cắm sạc, đóng các chương trình nặng. Không chạy hai phép đo cùng lúc vì chúng dùng chung database.
4. Chạy lần lượt KB1 đến KB5, tổng cộng khoảng một giờ.
5. Sau mỗi kịch bản, chép file `build/load_test/result-*.json` mới nhất vào `docs/load-test-results/`, đặt tên theo kịch bản (`kb1.json` đến `kb5.json`). Không sửa nội dung.
6. Viết báo cáo từ các file đó.

Đo lại một lần đo nếu:

- Công cụ cảnh báo tiến trình giả lập client dùng quá 80% CPU.
- Có mã lỗi thuộc nhóm lỗi kịch bản.
- KB5 báo "KHÔNG KẾT LUẬN ĐƯỢC", hoặc p95 của `BOOK`, `PAY`, IPN ở giai đoạn bình thường vượt 100 ms. Khi đó mức so sánh đã sai nên thời gian phục hồi không đáng tin.

Ghi mọi lần đo lại và lý do vào báo cáo; không bỏ một lần đo chỉ vì kết quả xấu.

## 8. Giới hạn của phép đo

- Client và server chạy chung một máy, nên kết quả không gồm độ trễ và mất gói của mạng thật; client giả lập cũng dùng chung CPU với server.
- VNPAY được giả lập, nên không đo thời gian phản hồi của VNPAY.
- Database gần như trống lúc bắt đầu, chưa phản ánh hệ thống đã có nhiều đơn.
- Đăng ký, đổi vé, hủy vé và điều hành bay không nằm trong tải. Đơn hết hạn giữ ghế cũng không được kiểm tra, vì thời gian giữ là 15 phút.
