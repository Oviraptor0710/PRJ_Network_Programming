# Kết quả đo tải ngày 29/12/2026

File gốc do `make load` tạo, không sửa nội dung. Cách đo và ngưỡng đạt: [load-test-plan.md](../load-test-plan.md).

| File | Bài đo |
|---|---|
| `result-20261229-000748` | Tăng tải 64, 200, 500, 700, 1.000, 2.000 và 2.100 client |
| `result-20261229-002717` | 64 và 500 client tranh một ghế |
| `result-20261229-002913` | Phục hồi: 200 lên 1.000 rồi về 200 client |

**Mã nguồn được đo:** commit `5b02e21` cộng bản sửa kiểm tra số điện thoại. Phần xác thực email và đổi tên module `flight_operations` được gộp vào sau, nên chưa có trong lần đo này.

**Khác với kế hoạch:**

- Mỗi lần đo 30 giây thay vì 60 giây, và bài phục hồi theo dõi 40 giây thay vì 60 giây, để cả ba bài xong trong khoảng 30 phút. Mỗi mức vẫn đo 3 lần và lấy trung vị.
- Không đo các mức 600, 800 và 900 client.
- Database ban đầu có 15.600 chuyến bay và 686.400 ghế, do dữ liệu mẫu đã được mở rộng sau khi viết kế hoạch.
