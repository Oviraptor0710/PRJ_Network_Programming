#include <stdlib.h>
#include "booking_repo.h"
#include "db.h"

#define VIETNAM_UTC_OFFSET_SECONDS (7 * 3600)

// ---------- Tạo đặt chỗ và đơn ----------

status_t booking_repo_count_pending_orders(sqlite3 *db, int64_t user_id, int *count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT COUNT(*) FROM orders o JOIN bookings b ON b.id = o.booking_id "
        "WHERE b.user_id = ?1 AND o.status IN ('HOLD', 'PENDING_PAYMENT', 'VERIFYING')", &stmt, "booking: count_pending_orders");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, user_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) *count = sqlite3_column_int(stmt, 0);
    else status = db_step_failed(db, rc, "booking: count_pending_orders");
    sqlite3_finalize(stmt);
    return status;
}

// Chạy câu INSERT có cột mã ngẫu nhiên UNIQUE: trùng mã không phải lỗi mà báo qua *is_duplicate.
static status_t finish_unique_insert(sqlite3 *db, sqlite3_stmt *stmt, const char *what, int64_t *row_id,
                                     bool *is_duplicate) {
    *is_duplicate = false;
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) {
        *row_id = sqlite3_last_insert_rowid(db);
        return STATUS_OK;
    }
    if (sqlite3_extended_errcode(db) == SQLITE_CONSTRAINT_UNIQUE) {
        *is_duplicate = true;
        return STATUS_OK;
    }
    return db_step_failed(db, rc, what);
}

status_t booking_repo_insert_booking(sqlite3 *db, int64_t user_id, const char *code, const char *trip_type,
                                     const char *contact_email, const char *contact_phone, int64_t now,
                                     int64_t *booking_id, bool *is_duplicate) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO bookings (code, user_id, trip_type, contact_email, contact_phone, created_at) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6)", &stmt, "booking: insert_booking");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, code, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);
    sqlite3_bind_text(stmt, 3, trip_type, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, contact_email, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, contact_phone, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, now);
    return finish_unique_insert(db, stmt, "booking: insert_booking", booking_id, is_duplicate);
}

status_t booking_repo_insert_passenger(sqlite3 *db, int64_t booking_id, const passenger_input_t *passenger,
                                       int64_t *passenger_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO passengers (booking_id, title, full_name, birth_date, id_number) VALUES (?1, ?2, ?3, ?4, ?5)",
        &stmt, "booking: insert_passenger");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, booking_id);
    sqlite3_bind_text(stmt, 2, passenger->title, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, passenger->full_name, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, passenger->birth_date, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, passenger->identity_number, -1, SQLITE_TRANSIENT);
    status = db_finish(db, stmt, "booking: insert_passenger");
    if (status == STATUS_OK) *passenger_id = sqlite3_last_insert_rowid(db);
    return status;
}

status_t booking_repo_insert_order(sqlite3 *db, int64_t booking_id, const char *kind, const char *order_status,
                                   int64_t amount, int64_t hold_expires_at, int64_t now, int64_t *order_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO orders (booking_id, kind, status, amount, hold_expires_at, created_at, updated_at) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?6)", &stmt, "booking: insert_order");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, booking_id);
    sqlite3_bind_text(stmt, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, order_status, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, amount);
    sqlite3_bind_int64(stmt, 5, hold_expires_at);
    sqlite3_bind_int64(stmt, 6, now);
    status = db_finish(db, stmt, "booking: insert_order");
    if (status == STATUS_OK) *order_id = sqlite3_last_insert_rowid(db);
    return status;
}

status_t booking_repo_insert_order_item(sqlite3 *db, int64_t order_id, int64_t passenger_id, int64_t flight_id,
                                        int64_t seat_id, const char *seat_class, int64_t price, int64_t change_fee,
                                        int64_t replaces_ticket_id, int64_t *order_item_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO order_items (order_id, passenger_id, flight_id, seat_id, seat_class, fare_price, change_fee, "
        "replaces_ticket_id) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)", &stmt, "booking: insert_order_item");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_int64(stmt, 2, passenger_id);
    sqlite3_bind_int64(stmt, 3, flight_id);
    sqlite3_bind_int64(stmt, 4, seat_id);
    sqlite3_bind_text(stmt, 5, seat_class, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, price);
    sqlite3_bind_int64(stmt, 7, change_fee);
    if (replaces_ticket_id == 0) {
        sqlite3_bind_null(stmt, 8);
    }
    else {
        sqlite3_bind_int64(stmt, 8, replaces_ticket_id);
    }
    status = db_finish(db, stmt, "booking: insert_order_item");
    if (status == STATUS_OK && order_item_id != NULL) *order_item_id = sqlite3_last_insert_rowid(db);
    return status;
}

// ---------- Đơn ----------

status_t booking_repo_get_order(sqlite3 *db, int64_t user_id, int64_t order_id, order_info_t *order) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT o.id, o.kind, o.status, o.amount, o.hold_expires_at, b.code "
        "FROM orders o JOIN bookings b ON b.id = o.booking_id "
        "WHERE o.id = ?1 AND b.user_id = ?2", &stmt, "booking: get_order");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_int64(stmt, 2, user_id);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        order->order_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, order->kind, sizeof(order->kind));
        db_copy_text(stmt, 2, order->status, sizeof(order->status));
        order->amount = sqlite3_column_int64(stmt, 3);
        order->hold_expires_at = sqlite3_column_int64(stmt, 4);
        db_copy_text(stmt, 5, order->booking_code, sizeof(order->booking_code));
    }
    else {
        status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "booking: get_order");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_repo_move_order(sqlite3 *db, int64_t order_id, const char *old_status, const char *new_status,
                                 int64_t verify_deadline, int64_t now, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE orders SET status = ?3, verify_deadline = ?4, updated_at = ?5 WHERE id = ?1 AND status = ?2", &stmt,
        "booking: move_order");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_text(stmt, 2, old_status, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, new_status, -1, SQLITE_TRANSIENT);
    if (verify_deadline == 0) sqlite3_bind_null(stmt, 4);
    else sqlite3_bind_int64(stmt, 4, verify_deadline);
    sqlite3_bind_int64(stmt, 5, now);
    status = db_finish(db, stmt, "booking: move_order");
    if (status == STATUS_OK) *changed = sqlite3_changes(db) == 1;
    return status;
}

status_t booking_repo_settle_order(sqlite3 *db, int64_t order_id, const char *new_status, int64_t now, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE orders SET status = ?3, verify_deadline = NULL, updated_at = ?2 "
        "WHERE id = ?1 AND status IN ('PENDING_PAYMENT', 'VERIFYING')", &stmt, "booking: settle_order");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_int64(stmt, 2, now);
    sqlite3_bind_text(stmt, 3, new_status, -1, SQLITE_TRANSIENT);
    status = db_finish(db, stmt, "booking: settle_order");
    if (status == STATUS_OK) *changed = sqlite3_changes(db) == 1;
    return status;
}

// Đọc cột đầu tiên (số nguyên) của mọi dòng, tối đa max_ids, rồi finalize.
static status_t read_ids(sqlite3 *db, sqlite3_stmt *stmt, const char *what, int64_t ids[], size_t max_ids,
                         size_t *count) {
    status_t status = STATUS_OK;
    *count = 0;
    int rc = SQLITE_ROW;
    while (*count < max_ids && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        ids[(*count)++] = sqlite3_column_int64(stmt, 0);
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) status = db_step_failed(db, rc, what);
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_repo_find_due_orders(sqlite3 *db, int64_t now, due_order_t orders[], size_t max_orders, size_t *count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT id, status FROM orders "
        "WHERE (status IN ('HOLD', 'PENDING_PAYMENT') AND hold_expires_at <= ?1) "
           "OR (status = 'VERIFYING' AND verify_deadline <= ?1) "
        "ORDER BY id LIMIT ?2", &stmt, "booking: find_due_orders");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, now);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)max_orders);

    *count = 0;
    int rc = SQLITE_ROW;
    while (*count < max_orders && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        due_order_t *order = &orders[(*count)++];
        order->order_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, order->status, sizeof(order->status));
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) status = db_step_failed(db, rc, "booking: find_due_orders");
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_repo_list_order_items(sqlite3 *db, int64_t order_id, order_item_t items[], size_t max_items,
                                       size_t *count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT id, seat_id, COALESCE(replaces_ticket_id, 0) FROM order_items WHERE order_id = ?1 ORDER BY id", &stmt,
        "booking: list_order_items");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);

    *count = 0;
    int rc = SQLITE_ROW;
    while (*count < max_items && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        order_item_t *item = &items[(*count)++];
        item->order_item_id = sqlite3_column_int64(stmt, 0);
        item->seat_id = sqlite3_column_int64(stmt, 1);
        item->replaces_ticket_id = sqlite3_column_int64(stmt, 2);
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) status = db_step_failed(db, rc, "booking: list_order_items");
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_repo_list_held_seats(sqlite3 *db, int64_t order_id, int64_t seat_ids[], size_t max_seats,
                                      size_t *count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT s.id FROM order_items oi JOIN seats s ON s.id = oi.seat_id "
        "WHERE oi.order_id = ?1 AND s.status = 'HELD' AND s.hold_order_id = ?1", &stmt, "booking: list_held_seats");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    return read_ids(db, stmt, "booking: list_held_seats", seat_ids, max_seats, count);
}

status_t booking_repo_get_order_owner(sqlite3 *db, int64_t order_id, order_owner_t *owner) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT b.user_id, b.code, b.contact_email, "
               "(SELECT ' ' || a1.city || ' → ' || a2.city || ', bay ' || strftime('%d/%m/%Y', f.depart_at + ?2, 'unixepoch') "
                       "|| CASE WHEN (SELECT COUNT(DISTINCT flight_id) FROM order_items WHERE order_id = o.id) > 1 "
                               "THEN ', khứ hồi' ELSE '' END "
                "FROM order_items oi JOIN flights f ON f.id = oi.flight_id "
                "JOIN airports a1 ON a1.code = f.origin JOIN airports a2 ON a2.code = f.destination "
                "WHERE oi.order_id = o.id ORDER BY f.depart_at LIMIT 1), o.kind = 'CHANGE' "
        "FROM orders o JOIN bookings b ON b.id = o.booking_id "
        "WHERE o.id = ?1", &stmt, "booking: get_order_owner");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_int(stmt, 2, VIETNAM_UTC_OFFSET_SECONDS);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        owner->user_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, owner->booking_code, sizeof(owner->booking_code));
        db_copy_text(stmt, 2, owner->contact_email, sizeof(owner->contact_email));
        db_copy_text(stmt, 3, owner->trip, sizeof(owner->trip));
        owner->is_change = sqlite3_column_int(stmt, 4) != 0;
    }
    else {
        status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "booking: get_order_owner");
    }
    sqlite3_finalize(stmt);
    return status;
}

// ---------- Xem đặt chỗ và vé ----------

status_t booking_repo_list_bookings(sqlite3 *db, int64_t user_id, int64_t now, booking_summary_t rows[],
                                    size_t max_rows, size_t *row_count) {
    // Chặng đầu là chuyến có giờ đi sớm nhất trong đơn đặt mới (đơn đổi vé không tính).
    // Trạng thái đơn gần nhất là đơn có id lớn nhất của đặt chỗ. Đơn EXPIRED trước hạn giữ ghế chỉ có thể do khách tự hủy.
    // Đơn chờ trả tiền tính riêng: một đặt chỗ có thể có hai đơn đổi vé cùng chờ, trả đơn này xong vẫn còn đơn kia.
    // Số vé gom một lần cho mọi đặt chỗ của người dùng, không đếm lại ở từng dòng.
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT b.code, b.trip_type, b.created_at, f.origin, f.destination, f.depart_at, "
               "(SELECT CASE WHEN o2.status = 'EXPIRED' AND o2.updated_at < o2.hold_expires_at THEN 'CANCELLED' ELSE o2.status END "
                "FROM orders o2 WHERE o2.booking_id = b.id ORDER BY o2.id DESC LIMIT 1), "
               "h.id, h.amount, h.hold_expires_at, b.contact_email, b.contact_phone, "
               "v.ticket_count, v.cancelled_count "
        "FROM bookings b "
        "LEFT JOIN orders h ON h.id = (SELECT o3.id FROM orders o3 "
                                      "WHERE o3.booking_id = b.id AND o3.status IN ('HOLD', 'PENDING_PAYMENT') "
                                      "AND o3.hold_expires_at > ?3 "
                                      "ORDER BY o3.hold_expires_at, o3.id LIMIT 1) "
        "LEFT JOIN flights f ON f.id = (SELECT oi.flight_id FROM order_items oi "
                                       "JOIN orders o ON o.id = oi.order_id "
                                       "JOIN flights f2 ON f2.id = oi.flight_id "
                                       "WHERE o.booking_id = b.id AND o.kind = 'BOOKING' "
                                       "ORDER BY f2.depart_at LIMIT 1) "
        "LEFT JOIN (SELECT o4.booking_id AS booking_id, COUNT(*) AS ticket_count, SUM(t.status <> 'ISSUED') AS cancelled_count "
                   "FROM bookings b2 JOIN orders o4 ON o4.booking_id = b2.id "
                   "JOIN order_items oi2 ON oi2.order_id = o4.id JOIN tickets t ON t.order_item_id = oi2.id "
                   "WHERE b2.user_id = ?1 AND t.status <> 'EXCHANGED' GROUP BY o4.booking_id) v ON v.booking_id = b.id "
        "WHERE b.user_id = ?1 ORDER BY b.created_at DESC, b.id DESC LIMIT ?2", &stmt,
        "booking: list_bookings");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, user_id);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)max_rows);
    sqlite3_bind_int64(stmt, 3, now);

    size_t count = 0;
    int rc = SQLITE_ROW;
    while (count < max_rows && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        booking_summary_t *row = &rows[count];
        db_copy_text(stmt, 0, row->code, sizeof(row->code));
        db_copy_text(stmt, 1, row->trip_type, sizeof(row->trip_type));
        row->created_at = sqlite3_column_int64(stmt, 2);
        db_copy_text(stmt, 3, row->origin, sizeof(row->origin));
        db_copy_text(stmt, 4, row->destination, sizeof(row->destination));
        row->depart_at = sqlite3_column_int64(stmt, 5);
        db_copy_text(stmt, 6, row->latest_order_status, sizeof(row->latest_order_status));
        row->payable_order_id = sqlite3_column_int64(stmt, 7);   // cột NULL đọc ra 0
        row->payable_amount = sqlite3_column_int64(stmt, 8);
        row->payable_expires_at = sqlite3_column_int64(stmt, 9);
        db_copy_text(stmt, 10, row->contact_email, sizeof(row->contact_email));
        db_copy_text(stmt, 11, row->contact_phone, sizeof(row->contact_phone));
        row->ticket_count = sqlite3_column_int64(stmt, 12);      // chưa có vé thì NULL, đọc ra 0
        row->cancelled_ticket_count = sqlite3_column_int64(stmt, 13);
        count++;
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) status = db_step_failed(db, rc, "booking: list_bookings");
    sqlite3_finalize(stmt);
    if (status == STATUS_OK) *row_count = count;
    return status;
}

// Phần FROM chung của mọi truy vấn lấy thông tin vé; cột SELECT và thứ tự cột xem read_ticket_row.
#define TICKET_SELECT_SQL \
    "SELECT t.ticket_no, b.code, p.full_name, p.id_number, a.name, f.flight_no, f.origin, f.destination, " \
           "f.depart_at, f.arrive_at, s.seat_no, oi.seat_class, oi.fare_price, t.status, t.issued_at " \
    "FROM tickets t " \
    "JOIN order_items oi ON oi.id = t.order_item_id " \
    "JOIN orders o ON o.id = oi.order_id " \
    "JOIN bookings b ON b.id = o.booking_id " \
    "JOIN passengers p ON p.id = oi.passenger_id " \
    "JOIN flights f ON f.id = oi.flight_id " \
    "JOIN airlines a ON a.code = f.airline_code " \
    "JOIN seats s ON s.id = t.seat_id "

static void read_ticket_row(sqlite3_stmt *stmt, ticket_info_t *ticket) {
    db_copy_text(stmt, 0, ticket->ticket_no, sizeof(ticket->ticket_no));
    db_copy_text(stmt, 1, ticket->booking_code, sizeof(ticket->booking_code));
    db_copy_text(stmt, 2, ticket->full_name, sizeof(ticket->full_name));
    db_copy_text(stmt, 3, ticket->identity_number, sizeof(ticket->identity_number));
    db_copy_text(stmt, 4, ticket->airline_name, sizeof(ticket->airline_name));
    db_copy_text(stmt, 5, ticket->flight_number, sizeof(ticket->flight_number));
    db_copy_text(stmt, 6, ticket->origin, sizeof(ticket->origin));
    db_copy_text(stmt, 7, ticket->destination, sizeof(ticket->destination));
    ticket->depart_at = sqlite3_column_int64(stmt, 8);
    ticket->arrive_at = sqlite3_column_int64(stmt, 9);
    db_copy_text(stmt, 10, ticket->seat_no, sizeof(ticket->seat_no));
    db_copy_text(stmt, 11, ticket->seat_class, sizeof(ticket->seat_class));
    ticket->price = sqlite3_column_int64(stmt, 12);
    db_copy_text(stmt, 13, ticket->status, sizeof(ticket->status));
    ticket->issued_at = sqlite3_column_int64(stmt, 14);
}

// Đọc mọi vé của câu lệnh đã bind, tối đa max_rows, rồi finalize.
static status_t read_tickets(sqlite3 *db, sqlite3_stmt *stmt, const char *what, ticket_info_t rows[], size_t max_rows,
                             size_t *row_count) {
    status_t status = STATUS_OK;
    size_t count = 0;
    int rc = SQLITE_ROW;
    while (count < max_rows && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        read_ticket_row(stmt, &rows[count]);
        count++;
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) status = db_step_failed(db, rc, what);
    sqlite3_finalize(stmt);
    if (status == STATUS_OK) *row_count = count;
    return status;
}

status_t booking_repo_check_booking_owner(sqlite3 *db, int64_t user_id, const char *booking_code) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, "SELECT 1 FROM bookings WHERE code = ?1 AND user_id = ?2", &stmt,
                                 "booking: check_booking_owner");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, booking_code, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) status = STATUS_NOT_FOUND;
    else if (rc != SQLITE_ROW) status = db_step_failed(db, rc, "booking: check_booking_owner");
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_repo_update_contact(sqlite3 *db, int64_t user_id, const char *booking_code,
                                     const char *contact_email, const char *contact_phone, bool *updated) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE bookings SET contact_email = ?3, contact_phone = ?4 WHERE code = ?1 AND user_id = ?2",
        &stmt, "booking: update_contact");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, booking_code, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);
    sqlite3_bind_text(stmt, 3, contact_email, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, contact_phone, -1, SQLITE_TRANSIENT);
    status = db_finish(db, stmt, "booking: update_contact");
    if (status == STATUS_OK) *updated = sqlite3_changes(db) == 1;
    return status;
}

status_t booking_repo_list_tickets(sqlite3 *db, int64_t user_id, const char *booking_code, ticket_info_t rows[],
                                   size_t max_rows, size_t *row_count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, TICKET_SELECT_SQL "WHERE b.code = ?1 AND b.user_id = ?2 "
                                     "ORDER BY p.id, f.depart_at, t.id LIMIT ?3", &stmt, "booking: list_tickets");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, booking_code, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)max_rows);
    return read_tickets(db, stmt, "booking: list_tickets", rows, max_rows, row_count);
}

status_t booking_repo_list_order_tickets(sqlite3 *db, int64_t order_id, ticket_info_t rows[], size_t max_rows,
                                         size_t *row_count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, TICKET_SELECT_SQL "WHERE oi.order_id = ?1 ORDER BY t.id LIMIT ?2", &stmt,
                                 "booking: list_order_tickets");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)max_rows);
    return read_tickets(db, stmt, "booking: list_order_tickets", rows, max_rows, row_count);
}

status_t booking_repo_get_ticket(sqlite3 *db, int64_t user_id, const char *ticket_no, ticket_info_t *ticket) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, TICKET_SELECT_SQL "WHERE t.ticket_no = ?1 AND b.user_id = ?2", &stmt,
                                 "booking: get_ticket");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, ticket_no, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) read_ticket_row(stmt, ticket);
    else status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "booking: get_ticket");
    sqlite3_finalize(stmt);
    return status;
}

// ---------- Cấp, hủy và đổi vé ----------

status_t booking_repo_get_ticket_record(sqlite3 *db, int64_t user_id, const char *ticket_no, ticket_record_t *ticket) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT t.id, t.order_item_id, t.seat_id, oi.passenger_id, b.id, oi.flight_id, t.status, oi.seat_class, "
               "oi.fare_price, f.depart_at, f.origin, f.destination, o.created_at "
        "FROM tickets t "
        "JOIN order_items oi ON oi.id = t.order_item_id "
        "JOIN orders o ON o.id = oi.order_id "
        "JOIN bookings b ON b.id = o.booking_id "
        "JOIN flights f ON f.id = oi.flight_id "
        "WHERE t.ticket_no = ?1 AND b.user_id = ?2", &stmt, "booking: get_ticket_record");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, ticket_no, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        ticket->ticket_id = sqlite3_column_int64(stmt, 0);
        ticket->order_item_id = sqlite3_column_int64(stmt, 1);
        ticket->seat_id = sqlite3_column_int64(stmt, 2);
        ticket->passenger_id = sqlite3_column_int64(stmt, 3);
        ticket->booking_id = sqlite3_column_int64(stmt, 4);
        ticket->flight_id = sqlite3_column_int64(stmt, 5);
        db_copy_text(stmt, 6, ticket->ticket_status, sizeof(ticket->ticket_status));
        db_copy_text(stmt, 7, ticket->seat_class, sizeof(ticket->seat_class));
        ticket->price = sqlite3_column_int64(stmt, 8);
        ticket->depart_at = sqlite3_column_int64(stmt, 9);
        db_copy_text(stmt, 10, ticket->origin, sizeof(ticket->origin));
        db_copy_text(stmt, 11, ticket->destination, sizeof(ticket->destination));
        ticket->ordered_at = sqlite3_column_int64(stmt, 12);
    }
    else {
        status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "booking: get_ticket_record");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_repo_insert_ticket(sqlite3 *db, const char *ticket_no, int64_t order_item_id, int64_t seat_id,
                                    int64_t now, int64_t *ticket_id, bool *is_duplicate) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO tickets (ticket_no, order_item_id, seat_id, status, issued_at, updated_at) "
        "VALUES (?1, ?2, ?3, 'ISSUED', ?4, ?4)", &stmt, "booking: insert_ticket");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, ticket_no, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, order_item_id);
    sqlite3_bind_int64(stmt, 3, seat_id);
    sqlite3_bind_int64(stmt, 4, now);
    return finish_unique_insert(db, stmt, "booking: insert_ticket", ticket_id, is_duplicate);
}

status_t booking_repo_close_ticket(sqlite3 *db, int64_t ticket_id, const char *new_status, int64_t exchanged_to,
                                   int64_t now, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE tickets SET status = ?1, exchanged_to = ?2, updated_at = ?3 WHERE id = ?4 AND status = 'ISSUED'", &stmt,
        "booking: close_ticket");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, new_status, -1, SQLITE_TRANSIENT);
    if (exchanged_to == 0) sqlite3_bind_null(stmt, 2);
    else sqlite3_bind_int64(stmt, 2, exchanged_to);
    sqlite3_bind_int64(stmt, 3, now);
    sqlite3_bind_int64(stmt, 4, ticket_id);
    status = db_finish(db, stmt, "booking: close_ticket");
    if (status == STATUS_OK) *changed = sqlite3_changes(db) == 1;
    return status;
}

status_t booking_repo_move_ticket(sqlite3 *db, int64_t ticket_id, const char *old_status, const char *new_status,
                                  int64_t now, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, "UPDATE tickets SET status = ?3, updated_at = ?4 WHERE id = ?1 AND status = ?2",
                                 &stmt, "booking: move_ticket");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, ticket_id);
    sqlite3_bind_text(stmt, 2, old_status, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, new_status, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, now);
    status = db_finish(db, stmt, "booking: move_ticket");
    if (status == STATUS_OK) *changed = sqlite3_changes(db) == 1;
    return status;
}

status_t booking_repo_get_issued_seat(sqlite3 *db, int64_t ticket_id, int64_t *seat_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, "SELECT seat_id FROM tickets WHERE id = ?1 AND status = 'ISSUED'", &stmt,
                                 "booking: get_issued_seat");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, ticket_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) *seat_id = sqlite3_column_int64(stmt, 0);
    else status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "booking: get_issued_seat");
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_repo_has_open_change(sqlite3 *db, int64_t ticket_id, bool *result) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT 1 FROM order_items oi JOIN orders o ON o.id = oi.order_id "
        "WHERE oi.replaces_ticket_id = ?1 AND o.status IN ('HOLD', 'PENDING_PAYMENT', 'VERIFYING') LIMIT 1", &stmt, "booking: has_open_change");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, ticket_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW || rc == SQLITE_DONE) *result = rc == SQLITE_ROW;
    else status = db_step_failed(db, rc, "booking: has_open_change");
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_repo_get_item_payment(sqlite3 *db, int64_t order_item_id, int64_t *payment_id,
                                       int64_t *previous_item_id) {
    *payment_id = 0;
    *previous_item_id = 0;
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT (SELECT p.id FROM payments p WHERE p.order_id = oi.order_id AND p.status = 'SUCCESS' "
                "ORDER BY p.id LIMIT 1), "
               "(SELECT t2.order_item_id FROM tickets t2 WHERE t2.id = oi.replaces_ticket_id) "
        "FROM order_items oi WHERE oi.id = ?1", &stmt, "booking: get_item_payment");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_item_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *payment_id = sqlite3_column_int64(stmt, 0);         // cột NULL đọc ra 0
        *previous_item_id = sqlite3_column_int64(stmt, 1);
    }
    else if (rc != SQLITE_DONE) {
        status = db_step_failed(db, rc, "booking: get_item_payment");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_repo_insert_refund(sqlite3 *db, int64_t payment_id, int64_t ticket_id, const cancel_quote_t *quote,
                                    const char *reason, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO refunds (payment_id, ticket_id, amount, fee, reason, status, created_at, updated_at) "
        "VALUES (?1, ?2, ?3, ?4, ?5, 'REQUESTED', ?6, ?6)", &stmt, "booking: insert_refund");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, payment_id);
    sqlite3_bind_int64(stmt, 2, ticket_id);
    sqlite3_bind_int64(stmt, 3, quote->refund);
    sqlite3_bind_int64(stmt, 4, quote->fee);
    sqlite3_bind_text(stmt, 5, reason, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, now);
    return db_finish(db, stmt, "booking: insert_refund");
}

status_t booking_repo_list_affected_users(sqlite3 *db, int64_t flight_id, booking_affected_user_t **users,
                                          size_t *user_count, int *ticket_count) {
    *users = NULL;
    *user_count = 0;
    *ticket_count = 0;
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT b.user_id, b.contact_email, COUNT(t.id) FROM tickets t "
        "JOIN order_items oi ON oi.id = t.order_item_id "
        "JOIN orders o ON o.id = oi.order_id "
        "JOIN bookings b ON b.id = o.booking_id "
        "WHERE oi.flight_id = ?1 AND t.status = 'ISSUED' "
        "GROUP BY b.user_id, b.contact_email COLLATE NOCASE ORDER BY b.user_id, MIN(b.id)", &stmt,
        "booking: list_affected_users");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, flight_id);

    size_t capacity = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (*user_count == capacity) {
            capacity = capacity == 0 ? 16 : capacity * 2;
            booking_affected_user_t *grown = realloc(*users, capacity * sizeof(**users));
            if (grown == NULL) {
                sqlite3_finalize(stmt);
                free(*users);
                *users = NULL;
                return STATUS_INTERNAL_ERROR;
            }
            *users = grown;
        }
        booking_affected_user_t *user = &(*users)[(*user_count)++];
        user->user_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, user->email, sizeof(user->email));
        user->notification_id = 0;
        *ticket_count += sqlite3_column_int(stmt, 2);
    }
    if (rc != SQLITE_DONE) {
        status = db_step_failed(db, rc, "booking: list_affected_users");
        free(*users);
        *users = NULL;
    }
    sqlite3_finalize(stmt);
    return status;
}
