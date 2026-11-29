# Spike: đường callback HTTPS công khai

Chứng minh một GET từ Internet đi qua ngrok đến được chương trình C trong WSL. Đây không phải IPN handler: chương trình không xác minh chữ ký và không trả `RspCode` cho VNPAY.

## Cách chạy

Terminal 1, trong Ubuntu/WSL:

```sh
cd /mnt/d/PRJ_Network_Programming
mkdir -p build
gcc -std=c11 -Wall -Wextra -Werror spikes/ipn_ping/ipn_ping.c -o build/ipn_ping
./build/ipn_ping 8080
```

Terminal 2, trên Windows (ngrok đã đăng nhập authtoken):

```powershell
ngrok http 8080
```

Gọi thử từ một máy hoặc mạng khác, thay `<domain>` bằng địa chỉ ngrok in ra:

```sh
curl -i https://<domain>/vnpay/ipn
```

Kết quả mong đợi: `200` với `{"status":"spike-ok"}`. Đường dẫn khác trả `404`, phương thức khác GET trả `405`.

## Kết quả ngày 30/11/2026

- GET qua địa chỉ ngrok công khai từ máy phát triển và từ một dịch vụ bên ngoài đều nhận `200`.
- Server chỉ lắng nghe trên `127.0.0.1`; ngrok trên Windows chuyển tiếp được vào WSL2.
- Log không ghi query string, nên dữ liệu giao dịch và chữ ký không bị lưu.

## Còn phải kiểm chứng

- Địa chỉ ngrok có giữ nguyên sau khi khởi động lại hay không, trước khi khai báo IPN URL với VNPAY.
- VNPAY gọi được IPN thật: cần merchant sandbox và một giao dịch thử.
- Server này xử lý lần lượt từng kết nối, chỉ đủ cho spike.
