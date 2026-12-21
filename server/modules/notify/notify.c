#include <string.h>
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

status_t notify_create(sqlite3 *db, int64_t user_id, const char *kind, const char *message, int64_t flight_id,
                       int64_t now, int64_t *notification_id) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "INSERT INTO notifications (user_id, kind, message, flight_id, created_at) VALUES (?1, ?2, ?3, ?4, ?5)",
        -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("notify: prepare create: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    // Cắt ở NOTIFICATION_MESSAGE_SIZE - 1 byte để khớp notification_info_t.message; có thể cắt giữa một chữ UTF-8,
    // nên lùi về ranh giới ký tự
    size_t length = strlen(message);
    if (length > NOTIFICATION_MESSAGE_SIZE - 1) {
        length = NOTIFICATION_MESSAGE_SIZE - 1;
        while (length > 0 && ((unsigned char)message[length] & 0xC0) == 0x80) length--;
    }
    sqlite3_bind_int64(stmt, 1, user_id);
    sqlite3_bind_text(stmt, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, message, (int)length, SQLITE_TRANSIENT);
    if (flight_id == 0) sqlite3_bind_null(stmt, 4);
    else sqlite3_bind_int64(stmt, 4, flight_id);
    sqlite3_bind_int64(stmt, 5, now);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("notify: step create: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    *notification_id = sqlite3_last_insert_rowid(db);
    return STATUS_OK;
}

status_t notify_queue_email(sqlite3 *db, const char *to_email, const char *subject, const char *body, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "INSERT INTO email_outbox (to_email, subject, body, next_try_at, created_at) VALUES (?1, ?2, ?3, ?4, ?4)",
        -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("notify: prepare queue_email: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_text(stmt, 1, to_email, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, subject, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, body, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, now);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("notify: step queue_email: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}
