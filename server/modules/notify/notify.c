#include <stdio.h>
#include "notify.h"
#include "db.h"
#include "log.h"

status_t notify_list(int64_t user_id, bool unread_only, notification_info_t rows[], size_t max_rows,
                     size_t *row_count) {
    *row_count = 0;
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "SELECT id, kind, created_at, read_at IS NOT NULL, message FROM notifications "
        "WHERE user_id = ?1 AND (?2 = 0 OR read_at IS NULL) "
        "ORDER BY created_at DESC, id DESC LIMIT ?3", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("notify: prepare list: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, user_id);
    sqlite3_bind_int(stmt, 2, unread_only ? 1 : 0);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)max_rows);

    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        notification_info_t *row = &rows[(*row_count)++];
        row->notification_id = sqlite3_column_int64(stmt, 0);
        snprintf(row->kind, sizeof(row->kind), "%s", (const char *)sqlite3_column_text(stmt, 1));
        row->created_at = sqlite3_column_int64(stmt, 2);
        row->is_read = sqlite3_column_int(stmt, 3) != 0;
        snprintf(row->message, sizeof(row->message), "%s", (const char *)sqlite3_column_text(stmt, 4));
    }
    status_t status = STATUS_OK;
    if (rc != SQLITE_DONE) {
        log_info("notify: step list: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t notify_mark_read(int64_t user_id, int64_t notification_id, int64_t now) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    // Một câu UPDATE duy nhất; COALESCE giữ giờ đọc đầu tiên. changes() = 1 khi tin tồn tại và thuộc user_id,
    // kể cả khi đã đọc từ trước (câu UPDATE vẫn ghi lại cùng giá trị).
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "UPDATE notifications SET read_at = COALESCE(read_at, ?3) WHERE id = ?1 AND user_id = ?2", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("notify: prepare mark_read: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, notification_id);
    sqlite3_bind_int64(stmt, 2, user_id);
    sqlite3_bind_int64(stmt, 3, now);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("notify: step mark_read: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return sqlite3_changes(db) == 1 ? STATUS_OK : STATUS_NOTIFICATION_NOT_FOUND;
}
