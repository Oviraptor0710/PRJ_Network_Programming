// include guard
#ifndef SERVER_MODULES_NOTIFY_NOTIFY_H
#define SERVER_MODULES_NOTIFY_NOTIFY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>
#include "size_limits.h"
#include "status.h"

// Một dòng của NOTIFICATIONS (docs/protocol.md mục 7.5)
typedef struct {
    int64_t notification_id;
    char kind[NOTIFICATION_KIND_SIZE];         // ORDER, TICKET, FLIGHT, REFUND hoặc ACCOUNT
    int64_t created_at;
    bool is_read;
    char message[NOTIFICATION_MESSAGE_SIZE];   // dài hơn thì bị cắt
} notification_info_t;

// Thông báo của user_id, mới nhất trước, tối đa max_rows dòng. unread_only = true thì chỉ lấy tin chưa đọc.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t notify_list(int64_t user_id, bool unread_only, notification_info_t rows[], size_t max_rows,
                     size_t *row_count);

// Đánh dấu một thông báo của user_id là đã đọc. Gọi lại với tin đã đọc vẫn thành công và giữ nguyên giờ đọc đầu tiên.
// Thông báo của người khác cũng trả STATUS_NOTIFICATION_NOT_FOUND.
// Lỗi: STATUS_NOTIFICATION_NOT_FOUND, STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t notify_mark_read(int64_t user_id, int64_t notification_id, int64_t now);

// Lưu một thông báo cho user_id, dùng chung transaction của người gọi (db). kind: ORDER, TICKET, FLIGHT, REFUND, ACCOUNT.
// flight_id = 0: thông báo không gắn chuyến bay. message dài quá NOTIFICATION_MESSAGE_SIZE - 1 byte thì bị cắt.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t notify_create(sqlite3 *db, int64_t user_id, const char *kind, const char *message, int64_t flight_id,
                       int64_t now, int64_t *notification_id);

// Xếp một email vào email_outbox để luồng nền gửi (docs/database.md), dùng chung transaction của người gọi.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t notify_queue_email(sqlite3 *db, const char *to_email, const char *subject, const char *body, int64_t now);

#endif
