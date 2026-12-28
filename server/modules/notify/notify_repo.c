#include "notify_repo.h"
#include "db.h"

status_t notify_repo_list(sqlite3 *db, int64_t user_id, bool unread_only, notification_info_t rows[],
                          size_t max_rows, size_t *row_count) {
    *row_count = 0;
    // Đặt chỗ liên quan: theo vé, theo chuyến (chỉ khi người này có đúng một đặt chỗ trên chuyến đó), hoặc theo mã
    // ghi trong nội dung. Chỉ nhận đặt chỗ của chính người dùng.
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT n.id, n.kind, n.created_at, n.read_at IS NOT NULL, n.message, "
               "COALESCE(by_ticket.code, by_flight.code, by_text.code) "
        "FROM notifications n "
        "LEFT JOIN tickets t ON t.id = n.ticket_id "
        "LEFT JOIN order_items oi ON oi.id = t.order_item_id "
        "LEFT JOIN orders o ON o.id = oi.order_id "
        "LEFT JOIN bookings by_ticket ON by_ticket.id = o.booking_id AND by_ticket.user_id = n.user_id "
        "LEFT JOIN (SELECT oi2.flight_id AS flight_id, MIN(b2.code) AS code "
                   "FROM bookings b2 JOIN orders o2 ON o2.booking_id = b2.id "
                   "JOIN order_items oi2 ON oi2.order_id = o2.id JOIN tickets t2 ON t2.order_item_id = oi2.id "
                   "WHERE b2.user_id = ?1 GROUP BY oi2.flight_id HAVING COUNT(DISTINCT b2.id) = 1) by_flight "
               "ON by_flight.flight_id = n.flight_id "
        "LEFT JOIN bookings by_text ON instr(n.message, ?4) > 0 AND by_text.user_id = n.user_id "
               "AND by_text.code = substr(n.message, instr(n.message, ?4) + length(?4), 6) "
        "WHERE n.user_id = ?1 AND (?2 = 0 OR n.read_at IS NULL) "
        "ORDER BY n.created_at DESC, n.id DESC LIMIT ?3", &stmt, "notify: list");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, user_id);
    sqlite3_bind_int(stmt, 2, unread_only ? 1 : 0);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)max_rows);
    sqlite3_bind_text(stmt, 4, "mã đặt chỗ ", -1, SQLITE_STATIC);

    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        notification_info_t *row = &rows[(*row_count)++];
        row->notification_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, row->kind, sizeof(row->kind));
        row->created_at = sqlite3_column_int64(stmt, 2);
        row->is_read = sqlite3_column_int(stmt, 3) != 0;
        db_copy_text(stmt, 4, row->message, sizeof(row->message));
        db_copy_text(stmt, 5, row->booking_code, sizeof(row->booking_code));
    }
    if (rc != SQLITE_DONE) status = db_step_failed(db, rc, "notify: list");
    sqlite3_finalize(stmt);
    return status;
}

status_t notify_repo_mark_read(sqlite3 *db, int64_t user_id, int64_t notification_id, int64_t now) {
    // Một câu UPDATE duy nhất; COALESCE giữ giờ đọc đầu tiên. changes() = 1 khi tin tồn tại và thuộc user_id,
    // kể cả khi đã đọc từ trước (câu UPDATE vẫn ghi lại cùng giá trị).
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE notifications SET read_at = COALESCE(read_at, ?3) WHERE id = ?1 AND user_id = ?2",
        &stmt, "notify: mark_read");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, notification_id);
    sqlite3_bind_int64(stmt, 2, user_id);
    sqlite3_bind_int64(stmt, 3, now);
    status = db_finish(db, stmt, "notify: mark_read");
    if (status != STATUS_OK) return status;
    return sqlite3_changes(db) == 1 ? STATUS_OK : STATUS_NOT_FOUND;
}

status_t notify_repo_insert(sqlite3 *db, int64_t user_id, const char *kind, const char *message,
                            size_t message_length, int64_t flight_id, int64_t ticket_id, int64_t now,
                            int64_t *notification_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO notifications (user_id, kind, message, flight_id, ticket_id, created_at) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6)",
        &stmt, "notify: insert");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, user_id);
    sqlite3_bind_text(stmt, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, message, (int)message_length, SQLITE_TRANSIENT);
    if (flight_id == 0) sqlite3_bind_null(stmt, 4);
    else sqlite3_bind_int64(stmt, 4, flight_id);
    if (ticket_id == 0) sqlite3_bind_null(stmt, 5);
    else sqlite3_bind_int64(stmt, 5, ticket_id);
    sqlite3_bind_int64(stmt, 6, now);
    status = db_finish(db, stmt, "notify: insert");
    if (status == STATUS_OK) *notification_id = sqlite3_last_insert_rowid(db);
    return status;
}
