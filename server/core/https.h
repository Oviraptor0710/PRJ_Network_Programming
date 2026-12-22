// include guard
#ifndef SERVER_CORE_HTTPS_H
#define SERVER_CORE_HTTPS_H

#include <stddef.h>
#include "status.h"

// Máy khách HTTP/HTTPS tối giản, tự cài trên socket và OpenSSL (docs/project-plan.md mục 3): getaddrinfo, connect,
// SSL_connect, SSL_write, SSL_read. Dùng để server gọi API của VNPAY (querydr). Mỗi lần gọi mở một kết nối mới,
// gửi một request rồi đóng (Connection: close), nên không giữ trạng thái giữa các lần gọi và dùng được từ nhiều luồng.

// Gửi POST tới url (http://host[:cổng]/đường-dẫn) và ghi phần thân phản hồi (đã bỏ header) vào response, kết thúc
// bằng '\0'. https:// chưa được hỗ trợ.
// timeout_seconds áp cho mỗi lần connect, send và recv (không phải tổng thời gian).
// Lỗi: STATUS_INVALID_VALUE (url sai), STATUS_GATEWAY_UNAVAILABLE (không kết nối được, quá hạn, phản hồi không phải
// HTTP, mã HTTP khác 2xx), STATUS_TRUNCATED (thân phản hồi không vừa response_size).
// Hàm chặn luồng gọi đến hết timeout: không gọi khi đang giữ khóa hoặc transaction database.
status_t https_post(const char *url, const char *content_type, const char *body, int timeout_seconds,
                    char *response, size_t response_size);

#endif
