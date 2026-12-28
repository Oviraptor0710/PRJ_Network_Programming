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
    char booking_code[BOOKING_CODE_SIZE];      // đặt chỗ liên quan của chính người nhận; rỗng nếu không có hoặc có nhiều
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
// flight_id = 0, ticket_id = 0: thông báo không gắn chuyến bay, không gắn vé. Nhờ hai số này mà NOTIFICATIONS tìm ra
// đặt chỗ liên quan; thông báo không gắn gì thì nội dung phải có "mã đặt chỗ <mã>". message dài quá NOTIFICATION_MESSAGE_SIZE - 1 byte thì bị cắt.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t notify_create(sqlite3 *db, int64_t user_id, const char *kind, const char *message, int64_t flight_id,
                       int64_t ticket_id, int64_t now, int64_t *notification_id);

#endif
