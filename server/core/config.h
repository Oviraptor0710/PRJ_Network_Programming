// include guard
#ifndef SERVER_CORE_CONFIG_H
#define SERVER_CORE_CONFIG_H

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

#endif
