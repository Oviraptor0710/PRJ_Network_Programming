// include guard
#ifndef SERVER_CORE_CONFIG_H
#define SERVER_CORE_CONFIG_H

#include <stdbool.h>

// Số giây giữ ghế, đọc từ biến môi trường HOLD_SECONDS (docs/decisions.md ADR-004).
// Mặc định 900 nếu biến không có, không phải số nguyên dương, hoặc có ký tự thừa.
int config_hold_seconds(void);

// Đường dẫn file log, đọc từ biến môi trường LOG_FILE. Mặc định "server.log" nếu biến không có hoặc rỗng.
const char *config_log_path(void);

// Đường dẫn file SQLite, đọc từ biến môi trường DB_PATH. Mặc định "build/flight.db".
const char *config_db_path(void);

// Cấu hình VNPAY đọc từ biến môi trường (docs/vnpay-readiness.md). Mã merchant và khóa bí mật không có mặc định:
// trả NULL nếu biến không có hoặc rỗng, và người gọi phải coi là chưa cấu hình thanh toán.
const char *config_vnpay_tmn_code(void);      // VNPAY_TMN_CODE
const char *config_vnpay_hash_secret(void);   // VNPAY_HASH_SECRET
const char *config_vnpay_return_url(void);    // VNPAY_RETURN_URL

// Địa chỉ trang thanh toán của VNPAY, đọc từ VNPAY_PAY_URL. Mặc định là trang sandbox.
const char *config_vnpay_pay_url(void);

// Địa chỉ API querydr của VNPAY, đọc từ VNPAY_QUERY_URL. Mặc định là API sandbox. Kiểm thử trỏ biến này về máy chủ giả.
const char *config_vnpay_query_url(void);

// Địa chỉ API hoàn tiền của VNPAY, đọc từ VNPAY_REFUND_URL. Mặc định trùng API sandbox của querydr (cùng một địa chỉ,
// khác vnp_Command). Kiểm thử trỏ biến này về máy chủ giả.
const char *config_vnpay_refund_url(void);

// Cổng HTTP nhận IPN và Return URL của VNPAY, đọc từ HTTP_PORT. Mặc định 8080. Trả 0 nếu HTTP_PORT=0: tắt luồng HTTP.
int config_http_port(void);

// Cổng UDP trả lời tin tìm server, đọc từ DISCOVERY_PORT. Mặc định 5501. Trả 0 nếu DISCOVERY_PORT=0: tắt.
int config_discovery_port(void);

// Cấu hình gửi email (docs/decisions.md ADR-011). Máy chủ, tài khoản và mật khẩu ứng dụng không có mặc định:
// trả NULL nếu thiếu, và người gọi coi là chưa cấu hình email (thư ở lại hàng đợi).
const char *config_smtp_host(void);        // SMTP_HOST
const char *config_smtp_username(void);    // SMTP_USERNAME
const char *config_smtp_password(void);    // SMTP_APP_PASSWORD
// Địa chỉ người gửi, đọc từ SMTP_FROM; thiếu thì dùng SMTP_USERNAME.
const char *config_smtp_from(void);
// Cổng SMTP, đọc từ SMTP_PORT. Mặc định 465 (TLS ngay từ đầu).
int config_smtp_port(void);
// SMTP_TLS=0 để nói chuyện không mã hóa với máy chủ giả khi kiểm thử. Mặc định true.
bool config_smtp_use_tls(void);

#endif
