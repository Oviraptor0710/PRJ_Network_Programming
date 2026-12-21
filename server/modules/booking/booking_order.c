#include <stdio.h>
#include <string.h>
#include "booking.h"
#include "booking_internal.h"
#include "db.h"
#include "log.h"

// ---------- ORDER và chuẩn bị thanh toán: đọc và đổi trạng thái bảng orders ----------

static void copy_text(sqlite3_stmt *stmt, int column, char *out, size_t out_size) {
    const unsigned char *text = sqlite3_column_text(stmt, column);
    snprintf(out, out_size, "%s", text == NULL ? "" : (const char *)text);
}

// Đọc đơn của user_id. Đơn của người khác và đơn không tồn tại cùng trả STATUS_ORDER_NOT_FOUND.
static status_t load_order(sqlite3 *db, int64_t user_id, int64_t order_id, order_info_t *order) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "SELECT o.id, o.kind, o.status, o.amount, o.hold_expires_at, b.code "
        "FROM orders o JOIN bookings b ON b.id = o.booking_id "
        "WHERE o.id = ?1 AND b.user_id = ?2", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_int64(stmt, 2, user_id);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        order->order_id = sqlite3_column_int64(stmt, 0);
        copy_text(stmt, 1, order->kind, sizeof(order->kind));
        copy_text(stmt, 2, order->status, sizeof(order->status));
        order->amount = sqlite3_column_int64(stmt, 3);
        order->hold_expires_at = sqlite3_column_int64(stmt, 4);
        copy_text(stmt, 5, order->booking_code, sizeof(order->booking_code));
    }
    else if (rc == SQLITE_DONE) {
        status = STATUS_ORDER_NOT_FOUND;
    }
    else {
        log_info("booking: step load_order: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_get_order(int64_t user_id, int64_t order_id, order_info_t *order) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    return load_order(db, user_id, order_id, order);
}

status_t booking_begin_payment(sqlite3 *db, int64_t user_id, int64_t order_id, int64_t now, order_info_t *order,
                               bool *became_pending) {
    status_t status = load_order(db, user_id, order_id, order);
    if (status != STATUS_OK) return status;

    bool is_hold = strcmp(order->status, "HOLD") == 0;
    bool is_pending = strcmp(order->status, "PENDING_PAYMENT") == 0;
    if (strcmp(order->status, "EXPIRED") == 0) return STATUS_ORDER_EXPIRED;
    if (!is_hold && !is_pending) return STATUS_ORDER_STATE_INVALID;
    if (now >= order->hold_expires_at) return STATUS_ORDER_EXPIRED;
    if (order->amount <= 0) return STATUS_ORDER_STATE_INVALID;

    *became_pending = is_hold;
    if (!is_hold) return STATUS_OK;

    sqlite3_stmt *stmt = NULL;
    status = booking_prepare(db,
        "UPDATE orders SET status = 'PENDING_PAYMENT', updated_at = ?2 WHERE id = ?1 AND status = 'HOLD'", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_int64(stmt, 2, now);
    status = booking_finish(db, stmt);
    if (status != STATUS_OK) return status;
    snprintf(order->status, sizeof(order->status), "PENDING_PAYMENT");
    return STATUS_OK;
}
