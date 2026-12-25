// include guard
#ifndef SERVER_MODULES_MAILER_MAILER_REPO_H
#define SERVER_MODULES_MAILER_MAILER_REPO_H

// Tầng dữ liệu của module mailer: mọi câu SQL của module nằm ở mailer_repo.c, không chứa luật nghiệp vụ.
// Chỉ các file .c của module này được #include. Mọi hàm có thể trả thêm STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.

#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>
#include "size_limits.h"
#include "status.h"

typedef struct {
    int64_t id;
    int attempts;
    char to[EMAIL_SIZE];
    char subject[256];
    char *body;   // malloc, người gọi giải phóng
} outbox_email_t;

// Xếp một email PENDING, gửi được ngay từ now.
status_t mailer_repo_insert(sqlite3 *db, const char *to_email, const char *subject, const char *body, int64_t now);

// Tối đa max_emails email PENDING đã đến hạn, cũ nhất trước. Lỗi database chỉ ghi log và trả số email đã đọc được.
size_t mailer_repo_load_due(sqlite3 *db, int64_t now, outbox_email_t emails[], size_t max_emails);

// error = NULL thì lưu NULL.
status_t mailer_repo_update(sqlite3 *db, int64_t email_id, const char *new_status, int attempts, int64_t next_try_at,
                            const char *error);

#endif
