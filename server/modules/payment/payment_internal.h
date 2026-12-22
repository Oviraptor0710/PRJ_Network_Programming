// include guard
#ifndef SERVER_MODULES_PAYMENT_PAYMENT_INTERNAL_H
#define SERVER_MODULES_PAYMENT_PAYMENT_INTERNAL_H

// Hàm dùng chung giữa các file .c bên trong module payment. Module khác không được #include file này.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>
#include <openssl/evp.h>
#include "status.h"

#define DATE_TIME_SIZE 15                         // yyyyMMddHHmmss
#define SIGNATURE_HEX_SIZE (2 * EVP_MAX_MD_SIZE + 1)
#define TXN_REF_SIZE 48                           // "<order id>-<giờ Unix>"

// Ghi giờ Unix thành yyyyMMddHHmmss theo giờ Việt Nam (GMT+7)
status_t payment_format_vietnam_time(int64_t unix_time, char out[DATE_TIME_SIZE]);

// HMAC-SHA512 của data bằng khóa secret, viết dạng 128 ký tự hex thường
status_t payment_sign(const char *secret, const char *data, char hex[SIGNATURE_HEX_SIZE]);

// Thêm "name=value&" vào query với value mã hóa phần trăm đúng cách của VNPAY (khoảng trắng thành '+').
// Dùng cả khi dựng link và khi kiểm tra chữ ký IPN/Return, nên hai bên luôn mã hóa giống nhau.
status_t payment_append_parameter(char *query, size_t query_size, size_t *length, const char *name, const char *value);

// Ghi nhận khoản tiền đã vào mà đơn không còn chờ thanh toán (IPN hoặc querydr đến sau khi đơn hết hạn): tạo yêu cầu
// hoàn tiền toàn bộ (refunds.reason = LATE_PAYMENT) cho payment_id. Chạy trong transaction của người gọi.
status_t payment_request_late_refund(sqlite3 *db, int64_t payment_id, int64_t amount, int64_t now);

// Lấy giá trị của "name" trong JSON phẳng một tầng của VNPAY: chuỗi "..." hoặc số. Trả false nếu không có khóa.
// Giá trị dài quá out_size thì bị cắt.
bool payment_json_field(const char *json, const char *name, char *out, size_t out_size);

#endif
