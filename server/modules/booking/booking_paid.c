#include <stdio.h>
#include <string.h>
#include "booking.h"
#include "booking_internal.h"
#include "db.h"
#include "flight.h"
#include "log.h"
#include "notify.h"

// ---------- Chốt đơn sau khi biết kết quả thanh toán (docs/business-rules.md mục 3.4 và 3.5) ----------
//
// Cả hai hàm chạy trong transaction của người gọi (payment): đổi trạng thái đơn, ghế và vé cùng một lần COMMIT,
// nên không bao giờ có đơn PAID mà thiếu vé hoặc ghế còn HELD.

#define MAX_ITEMS_PER_ORDER (2 * MAX_PASSENGERS)

typedef struct {
    int64_t order_item_id;
    int64_t seat_id;
    int64_t replaces_ticket_id;   // 0: không thay vé nào (đơn BOOKING)
} paid_item_t;

// Đổi trạng thái đơn nếu đang PENDING_PAYMENT hoặc VERIFYING. Trả STATUS_ORDER_STATE_INVALID nếu đơn ở trạng thái khác.
static status_t move_order_to(sqlite3 *db, int64_t order_id, const char *new_status, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "UPDATE orders SET status = ?2, verify_deadline = NULL, updated_at = ?3 "
        "WHERE id = ?1 AND status IN ('PENDING_PAYMENT', 'VERIFYING')", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_text(stmt, 2, new_status, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 3, now);
    status = booking_finish(db, stmt);
    if (status != STATUS_OK) return status;
    return sqlite3_changes(db) == 1 ? STATUS_OK : STATUS_ORDER_STATE_INVALID;
}

static status_t load_items(sqlite3 *db, int64_t order_id, paid_item_t items[], size_t *count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "SELECT id, seat_id, COALESCE(replaces_ticket_id, 0) FROM order_items WHERE order_id = ?1 ORDER BY id", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);

    *count = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW && *count < MAX_ITEMS_PER_ORDER) {
        items[*count].order_item_id = sqlite3_column_int64(stmt, 0);
        items[*count].seat_id = sqlite3_column_int64(stmt, 1);
        items[*count].replaces_ticket_id = sqlite3_column_int64(stmt, 2);
        (*count)++;
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        log_info("booking: step load_items: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// Đơn CHANGE: vé cũ thành EXCHANGED (trỏ tới vé mới) và nhả ghế cũ. Vé cũ không còn ISSUED (ví dụ vừa bị hủy) thì
// bỏ qua: khách đã trả tiền nên không được làm hỏng việc cấp vé mới.
static status_t exchange_old_ticket(sqlite3 *db, int64_t old_ticket_id, int64_t new_ticket_id, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db, "SELECT seat_id FROM tickets WHERE id = ?1 AND status = 'ISSUED'", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, old_ticket_id);
    int rc = sqlite3_step(stmt);
    int64_t old_seat_id = rc == SQLITE_ROW ? sqlite3_column_int64(stmt, 0) : 0;
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) {
        log_info("booking: vé cũ %lld của đơn đổi vé không còn ISSUED, bỏ qua bước đổi", (long long)old_ticket_id);
        return STATUS_OK;
    }
    if (rc != SQLITE_ROW) return db_status_from_sqlite(rc);

    status = booking_prepare(db,
        "UPDATE tickets SET status = 'EXCHANGED', exchanged_to = ?2, updated_at = ?3 WHERE id = ?1", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, old_ticket_id);
    sqlite3_bind_int64(stmt, 2, new_ticket_id);
    sqlite3_bind_int64(stmt, 3, now);
    status = booking_finish(db, stmt);
    if (status != STATUS_OK) return status;
    return flight_release_seat(db, old_seat_id);
}

status_t booking_mark_paid(sqlite3 *db, int64_t order_id, int64_t now, settled_order_t *settled) {
    status_t status = move_order_to(db, order_id, "PAID", now);
    if (status != STATUS_OK) return status;

    paid_item_t items[MAX_ITEMS_PER_ORDER];
    size_t item_count = 0;
    status = load_items(db, order_id, items, &item_count);
    if (status != STATUS_OK) return status;

    for (size_t i = 0; i < item_count; i++) {
        char ticket_no[TICKET_NUMBER_SIZE];
        int64_t ticket_id = 0;
        status = flight_sell_seat(db, items[i].seat_id);
        if (status != STATUS_OK) return status;
        status = booking_issue_ticket(db, items[i].order_item_id, items[i].seat_id, now, ticket_no, &ticket_id);
        if (status != STATUS_OK) return status;
        if (items[i].replaces_ticket_id != 0) {
            status = exchange_old_ticket(db, items[i].replaces_ticket_id, ticket_id, now);
            if (status != STATUS_OK) return status;
        }
    }

    settled->order_id = order_id;
    settled->ticket_count = (int)item_count;
    status = booking_load_owner(db, order_id, &settled->user_id, settled->booking_code);
    if (status != STATUS_OK) return status;
    snprintf(settled->message, sizeof(settled->message), "Đơn %lld (mã đặt chỗ %s) đã thanh toán, đã cấp %d vé",
             (long long)order_id, settled->booking_code, settled->ticket_count);
    return notify_create(db, settled->user_id, "TICKET", settled->message, 0, now, &settled->notification_id);
}

status_t booking_close_unpaid(sqlite3 *db, int64_t order_id, const char *final_status, int64_t now,
                              settled_order_t *settled) {
    if (strcmp(final_status, "FAILED") != 0 && strcmp(final_status, "EXPIRED") != 0) return STATUS_INVALID_VALUE;

    status_t status = move_order_to(db, order_id, final_status, now);
    if (status != STATUS_OK) return status;
    status = booking_release_order_seats(db, order_id);
    if (status != STATUS_OK) return status;

    settled->order_id = order_id;
    settled->ticket_count = 0;
    status = booking_load_owner(db, order_id, &settled->user_id, settled->booking_code);
    if (status != STATUS_OK) return status;
    if (strcmp(final_status, "FAILED") == 0) {
        snprintf(settled->message, sizeof(settled->message),
                 "Đơn %lld (mã đặt chỗ %s) thanh toán không thành công, ghế đã được nhả",
                 (long long)order_id, settled->booking_code);
    }
    else {
        snprintf(settled->message, sizeof(settled->message),
                 "Đơn %lld (mã đặt chỗ %s) đã hết hạn thanh toán, ghế đã được nhả",
                 (long long)order_id, settled->booking_code);
    }
    return notify_create(db, settled->user_id, "ORDER", settled->message, 0, now, &settled->notification_id);
}
