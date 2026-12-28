// include guard
#ifndef SERVER_MODULES_NOTIFY_NOTIFY_REPO_H
#define SERVER_MODULES_NOTIFY_NOTIFY_REPO_H

// Tầng dữ liệu của module notify: mọi câu SQL của module nằm ở notify_repo.c, không chứa luật nghiệp vụ.
// Chỉ các file .c của module này được #include. Mọi hàm có thể trả thêm STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.

#include <sqlite3.h>
#include "notify.h"

// Thông báo của user_id, mới nhất trước.
status_t notify_repo_list(sqlite3 *db, int64_t user_id, bool unread_only, notification_info_t rows[],
                          size_t max_rows, size_t *row_count);

// Ghi giờ đọc nếu chưa có. Lỗi: STATUS_NOT_FOUND nếu tin không tồn tại hoặc không thuộc user_id.
status_t notify_repo_mark_read(sqlite3 *db, int64_t user_id, int64_t notification_id, int64_t now);

// Lưu message_length byte đầu của message. flight_id, ticket_id = 0 thì lưu NULL.
status_t notify_repo_insert(sqlite3 *db, int64_t user_id, const char *kind, const char *message,
                            size_t message_length, int64_t flight_id, int64_t ticket_id, int64_t now,
                            int64_t *notification_id);

#endif
