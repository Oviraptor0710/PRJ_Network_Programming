// include guard
#ifndef SERVER_MODULES_PAYMENT_PAYMENT_INTERNAL_H
#define SERVER_MODULES_PAYMENT_PAYMENT_INTERNAL_H

// Hàm dùng chung giữa các file .c bên trong module payment. Module khác không được #include file này.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <openssl/evp.h>
#include "status.h"

#define DATE_TIME_SIZE 15                         // yyyyMMddHHmmss
#define SIGNATURE_HEX_SIZE (2 * EVP_MAX_MD_SIZE + 1)
#define VNPAY_AMOUNT_FACTOR 100                   // vnp_Amount = số tiền VND × 100 (business-rules.md mục 1)
#define TXN_REF_SIZE 48                           // "<order id>-<giờ Unix>"

// Ghi giờ Unix thành yyyyMMddHHmmss theo giờ Việt Nam (GMT+7)
status_t payment_format_vietnam_time(int64_t unix_time, char out[DATE_TIME_SIZE]);

// HMAC-SHA512 của data bằng khóa secret, viết dạng 128 ký tự hex thường
status_t payment_sign(const char *secret, const char *data, char hex[SIGNATURE_HEX_SIZE]);

// Thêm "name=value&" vào query với value mã hóa phần trăm đúng cách của VNPAY (khoảng trắng thành '+').
// Dùng cả khi dựng link và khi kiểm tra chữ ký IPN/Return, nên hai bên luôn mã hóa giống nhau.
status_t payment_append_parameter(char *query, size_t query_size, size_t *length, const char *name, const char *value);

// Lấy giá trị của "name" trong JSON phẳng một tầng của VNPAY: chuỗi "..." hoặc số. Trả false nếu không có khóa.
// Giá trị dài quá out_size thì bị cắt.
bool payment_json_field(const char *json, const char *name, char *out, size_t out_size);

// Phản hồi JSON của API querydr/refund có đúng chữ ký không: vnp_SecureHash phải khớp HMAC-SHA512 của các trường
// fields nối bằng "|" theo đúng thứ tự (trường không có được coi là chuỗi rỗng).
bool payment_response_is_signed(const char *hash_secret, const char *json, const char *const fields[], size_t field_count);

// Chuỗi khác rỗng chỉ gồm chữ, số, '-', '_': ghép thẳng vào JSON được, khỏi cần thoát ký tự.
bool payment_is_safe_token(const char *text);

#endif
