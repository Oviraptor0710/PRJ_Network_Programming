# Tích hợp VNPAY Sandbox

Cách cấu hình và trạng thái thử nghiệm với môi trường thử của VNPAY. Lý do và thiết kế: ADR-017 của [decisions.md](decisions.md).

## Cấu hình

1. Điền `VNPAY_TMN_CODE` và `VNPAY_HASH_SECRET` do VNPAY cấp vào `.env`. Không đưa vào Git.
2. `VNPAY_RETURN_URL` là nơi trình duyệt quay về. Trình duyệt chạy cùng máy với server thì dùng được `http://localhost:8080/vnpay/return`.
3. Chạy `bash scripts/check-vnpay-config.sh` (không in khóa bí mật), rồi `make run`.

## IPN

VNPAY gọi IPN từ Internet, nên cần một địa chỉ HTTPS công khai trỏ về cổng `HTTP_PORT` và phải đăng ký địa chỉ đó với VNPAY cho đúng mã kết nối. Với ngrok:

```bash
ngrok http 8080
```

Địa chỉ cần đăng ký là `https://<tên miền ngrok>/vnpay/ipn`. Lệnh này mở cổng 8080 của máy ra Internet; server chỉ trả lời `/vnpay/ipn` và `/vnpay/return`, và từ chối mọi tham số sai chữ ký. Tắt ngrok khi không thử nữa.

Trang Return URL hiện trạng thái đơn trong database và tự tải lại mỗi 5 giây khi đơn còn chờ; nó không cấp vé.

Không có IPN, server chỉ biết kết quả qua `querydr`. Nếu cả hai đều không được thì đơn dừng ở `VERIFYING` rồi `EXPIRED`, không cấp vé.

## Trạng thái thử với sandbox

- [x] Đường HTTPS công khai qua ngrok nhận được lời gọi GET từ bên ngoài (30/11/2026, xem [spikes/ipn_ping](../spikes/ipn_ping/README.md)).
- [x] Nhận mã kết nối và khóa bí mật (25/12/2026).
- [x] Link do server tạo mở được trang thanh toán; link sai chữ ký bị báo mã 70 (25/12/2026).
- [x] Trả tiền bằng thẻ thử NCB tới bước cuối và quay về Return URL, đơn sang `VERIFYING` (25/12/2026).
- [ ] Đăng ký địa chỉ IPN và nhận IPN thật. IPN mới chỉ được thử bằng tin tự ký (`tests/integration.sh`).
- [x] API của VNPAY trả 403 nếu request HTTPS thiếu `User-Agent`; server đã gửi dòng này (25/12/2026).
- [ ] `querydr`: ngày 25/12/2026 luôn trả `{"vnp_ResponseCode":"99","vnp_Message":"Unexpected error"}` không có chữ ký, cả với giao dịch đã trả tiền, yêu cầu sai chữ ký và mã kết nối không có thật. Lỗi ở phía VNPAY, nên hiện chỉ IPN mới chốt được đơn.
- [ ] Hoàn tiền thật qua API `refund`. Mới chỉ thử với máy chủ giả (`tests/test_refund.c`).

## Nguồn chính thức

- [Thanh toán PAY, IPN và Return URL](https://sandbox.vnpayment.vn/apis/docs/thanh-toan-pay/pay.html)
- [API querydr và refund](https://sandbox.vnpayment.vn/apis/docs/truy-van-hoan-tien/querydr%26refund.html)
- [Demo và thẻ test](https://sandbox.vnpayment.vn/apis/vnpay-demo/)
