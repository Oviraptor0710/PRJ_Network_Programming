// include guard
#ifndef SERVER_MODULES_MAILER_MAILER_H
#define SERVER_MODULES_MAILER_MAILER_H

#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>
#include "status.h"

// Gửi email qua SMTP tự cài trên socket và OpenSSL (docs/project-plan.md mục 3, docs/decisions.md ADR-011).
// Cổng 465: TLS ngay từ đầu; cổng khác: STARTTLS; SMTP_TLS=0: không mã hóa (chỉ để kiểm thử với máy chủ giả).
// Cấu hình ở config.h (SMTP_HOST, SMTP_PORT, SMTP_USERNAME, SMTP_APP_PASSWORD, SMTP_FROM).

// Gửi một email ngay, chặn luồng gọi tới hết timeout: không gọi khi đang giữ khóa hoặc transaction database.
// Tiêu đề và nội dung là UTF-8; hàm tự mã hóa base64 nên không lo dòng dài hay ký tự đặc biệt.
// Lỗi: STATUS_INVALID_VALUE (địa chỉ có ký tự điều khiển, '<' hoặc '>'), STATUS_GATEWAY_UNAVAILABLE (chưa cấu hình,
// không kết nối được, TLS lỗi, máy chủ từ chối), STATUS_TRUNCATED (thư quá lớn), STATUS_INTERNAL_ERROR.
status_t mailer_send(const char *to, const char *subject, const char *body);

// Xếp một email vào email_outbox để luồng nền gửi (docs/database.md), dùng chung transaction của người gọi.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t mailer_queue_email(sqlite3 *db, const char *to_email, const char *subject, const char *body, int64_t now);

// Việc nền, đăng ký với scheduler: gửi các email PENDING đến hạn trong email_outbox. Gửi được thì SENT; lỗi thì tăng
// attempts và dời next_try_at (1, 2, 4, 8 phút), đủ 5 lần lỗi thì FAILED (vé vẫn còn trong ứng dụng).
// Chưa cấu hình SMTP thì không làm gì: thư ở lại hàng đợi. Mỗi lần chạy gửi tối đa 5 thư.
void mailer_send_pending(void);

// Mã hóa base64 (RFC 4648, có '=' đệm) src[0..length) vào out. Trả số ký tự ghi (không tính '\0'), hoặc 0 nếu out nhỏ.
// Công khai để kiểm thử.
size_t mailer_base64(const unsigned char *src, size_t length, char *out, size_t out_size);

#endif
