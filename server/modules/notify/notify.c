#include <string.h>
#include "notify.h"
#include "notify_repo.h"
#include "db.h"

status_t notify_list(int64_t user_id, bool unread_only, notification_info_t rows[], size_t max_rows,
                     size_t *row_count) {
    *row_count = 0;
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    return notify_repo_list(db, user_id, unread_only, rows, max_rows, row_count);
}

status_t notify_mark_read(int64_t user_id, int64_t notification_id, int64_t now) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    status_t status = notify_repo_mark_read(db, user_id, notification_id, now);
    return status == STATUS_NOT_FOUND ? STATUS_NOTIFICATION_NOT_FOUND : status;
}

status_t notify_create(sqlite3 *db, int64_t user_id, const char *kind, const char *message, int64_t flight_id,
                       int64_t ticket_id, int64_t now, int64_t *notification_id) {
    // Cắt ở NOTIFICATION_MESSAGE_SIZE - 1 byte để khớp notification_info_t.message; có thể cắt giữa một chữ UTF-8,
    // nên lùi về ranh giới ký tự
    size_t length = strlen(message);
    if (length > NOTIFICATION_MESSAGE_SIZE - 1) {
        length = NOTIFICATION_MESSAGE_SIZE - 1;
        while (length > 0 && ((unsigned char)message[length] & 0xC0) == 0x80) length--;
    }
    return notify_repo_insert(db, user_id, kind, message, length, flight_id, ticket_id, now, notification_id);
}
