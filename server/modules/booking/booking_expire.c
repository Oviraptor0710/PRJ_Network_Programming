#include <stdio.h>
#include <string.h>
#include <time.h>
#include "booking.h"
#include "booking_internal.h"
#include "config.h"
#include "db.h"
#include "flight.h"
#include "log.h"
#include "notify.h"
#include "push.h"

// ---------- Việc nền: hết hạn đơn và nhả ghế (docs/business-rules.md mục 3.4) ----------
//
// HOLD quá hạn            -> EXPIRED: chưa có link thanh toán nên không thể có tiền, nhả ghế ngay.
// PENDING_PAYMENT quá hạn -> VERIFYING: có thể khách đã trả mà thông báo chưa tới, vẫn giữ ghế.
// VERIFYING quá verify_deadline -> EXPIRED, nhả ghế.
//
// Việc này không hỏi VNPAY. Việc hỏi querydr cho đơn VERIFYING nằm ở payment_reconcile_orders (module payment, mỗi
// phút một lần, chốt đơn PAID hoặc EXPIRED trước khi đến verify_deadline). Đơn nào chưa được chốt đến verify_deadline
// thì ở đây thành EXPIRED; IPN hoặc querydr đến sau đó vẫn được hoàn tiền theo quy tắc 5.

#define MAX_ORDERS_PER_TICK 50
#define MAX_SEATS_PER_ORDER (2 * MAX_PASSENGERS)
#define MESSAGE_SIZE 160

typedef struct {
    int64_t order_id;
    char status[ORDER_STATUS_SIZE];
} due_order_t;

// Đơn đã chuyển sang EXPIRED trong transaction: dùng để đẩy PUSH sau khi COMMIT
typedef struct {
    int64_t user_id;
    int64_t order_id;
    int64_t notification_id;
    char message[MESSAGE_SIZE];
} expired_order_t;

static status_t begin_write(sqlite3 *db) {
    int rc = sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        log_info("booking: BEGIN IMMEDIATE (hết hạn đơn): %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}

static status_t end_write(sqlite3 *db, status_t status) {
    if (status == STATUS_OK) {
        int rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
        if (rc != SQLITE_OK) {
            log_info("booking: COMMIT (hết hạn đơn): %s", sqlite3_errmsg(db));
            status = db_status_from_sqlite(rc);
        }
    }
    if (status != STATUS_OK) {
        sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    }
    return status;
}

// Lấy tối đa MAX_ORDERS_PER_TICK đơn đã đến hạn xử lý. Chỉ đọc; trạng thái được kiểm tra lại trong transaction.
static status_t find_due_orders(sqlite3 *db, int64_t now, due_order_t due[], size_t *count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "SELECT id, status FROM orders "
        "WHERE (status IN ('HOLD', 'PENDING_PAYMENT') AND hold_expires_at <= ?1) "
        "   OR (status = 'VERIFYING' AND verify_deadline IS NOT NULL AND verify_deadline <= ?1) "
        "ORDER BY id LIMIT ?2", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, now);
    sqlite3_bind_int(stmt, 2, MAX_ORDERS_PER_TICK);

    *count = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        due[*count].order_id = sqlite3_column_int64(stmt, 0);
        const unsigned char *text = sqlite3_column_text(stmt, 1);
        snprintf(due[*count].status, sizeof(due[*count].status), "%s", text == NULL ? "" : (const char *)text);
        (*count)++;
    }
    if (rc != SQLITE_DONE) {
        log_info("booking: step find_due_orders: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// Đổi trạng thái đơn từ from_status sang to_status. *changed = false nếu đơn đã bị luồng khác đổi (ví dụ IPN vừa tới).
static status_t update_order_status(sqlite3 *db, int64_t order_id, const char *from_status, const char *to_status,
                                    int64_t verify_deadline, int64_t now, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "UPDATE orders SET status = ?3, verify_deadline = ?4, updated_at = ?5 WHERE id = ?1 AND status = ?2", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_text(stmt, 2, from_status, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, to_status, -1, SQLITE_STATIC);
    if (verify_deadline > 0) sqlite3_bind_int64(stmt, 4, verify_deadline);
    else sqlite3_bind_null(stmt, 4);
    sqlite3_bind_int64(stmt, 5, now);
    status = booking_finish(db, stmt);
    if (status != STATUS_OK) return status;
    *changed = sqlite3_changes(db) == 1;
    return STATUS_OK;
}

// Nhả mọi ghế đơn đang giữ (HELD với hold_order_id = đơn này). Ghế đã SOLD hay của đơn khác không bị đụng.
status_t booking_release_order_seats(sqlite3 *db, int64_t order_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "SELECT s.id FROM order_items oi JOIN seats s ON s.id = oi.seat_id "
        "WHERE oi.order_id = ?1 AND s.status = 'HELD' AND s.hold_order_id = ?1", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);

    int64_t seat_ids[MAX_SEATS_PER_ORDER];
    size_t seat_count = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW && seat_count < MAX_SEATS_PER_ORDER) {
        seat_ids[seat_count++] = sqlite3_column_int64(stmt, 0);
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        log_info("booking: step release_order_seats: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);

    for (size_t i = 0; status == STATUS_OK && i < seat_count; i++) {
        status = flight_release_seat(db, seat_ids[i]);
    }
    return status;
}

// Đọc chủ đơn và mã đặt chỗ để soạn thông báo.
status_t booking_load_owner(sqlite3 *db, int64_t order_id, int64_t *user_id, char code[BOOKING_CODE_SIZE]) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "SELECT b.user_id, b.code FROM orders o JOIN bookings b ON b.id = o.booking_id WHERE o.id = ?1", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *user_id = sqlite3_column_int64(stmt, 0);
        const unsigned char *text = sqlite3_column_text(stmt, 1);
        snprintf(code, BOOKING_CODE_SIZE, "%s", text == NULL ? "" : (const char *)text);
    }
    else {
        log_info("booking: step load_owner: %s", sqlite3_errmsg(db));
        status = rc == SQLITE_DONE ? STATUS_INTERNAL_ERROR : db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// Xử lý một đơn đến hạn trong một transaction. *expired được điền khi đơn thành EXPIRED (để đẩy PUSH sau COMMIT).
static status_t expire_one(sqlite3 *db, const due_order_t *due, int64_t now, bool *became_expired,
                           expired_order_t *expired) {
    *became_expired = false;
    bool changed = false;
    status_t status;

    if (strcmp(due->status, "PENDING_PAYMENT") == 0) {
        // Chưa kết luận được: giữ ghế, chờ xác minh thêm một khoảng bằng thời gian giữ ghế (ADR-004)
        return update_order_status(db, due->order_id, "PENDING_PAYMENT", "VERIFYING",
                                   now + config_hold_seconds(), now, &changed);
    }

    status = update_order_status(db, due->order_id, due->status, "EXPIRED", 0, now, &changed);
    if (status != STATUS_OK || !changed) return status;   // !changed: luồng khác đã xử lý đơn này

    status = booking_release_order_seats(db, due->order_id);
    if (status != STATUS_OK) return status;

    char code[BOOKING_CODE_SIZE];
    status = booking_load_owner(db, due->order_id, &expired->user_id, code);
    if (status != STATUS_OK) return status;
    expired->order_id = due->order_id;
    snprintf(expired->message, sizeof(expired->message), "Đơn %lld (mã đặt chỗ %s) đã hết hạn thanh toán, ghế đã được nhả",
             (long long)due->order_id, code);
    status = notify_create(db, expired->user_id, "ORDER", expired->message, 0, now, &expired->notification_id);
    if (status != STATUS_OK) return status;

    *became_expired = true;
    return STATUS_OK;
}

void booking_expire_orders(void) {
    sqlite3 *db = db_get();
    if (db == NULL) return;
    int64_t now = (int64_t)time(NULL);

    due_order_t due[MAX_ORDERS_PER_TICK];
    size_t due_count = 0;
    if (find_due_orders(db, now, due, &due_count) != STATUS_OK) return;

    for (size_t i = 0; i < due_count; i++) {
        expired_order_t expired;
        bool became_expired = false;

        status_t status = begin_write(db);
        if (status != STATUS_OK) return;   // database bận: tick sau thử lại
        status = expire_one(db, &due[i], now, &became_expired, &expired);
        status = end_write(db, status);
        if (status != STATUS_OK) {
            log_info("booking: không xử lý được đơn %lld hết hạn (mã %d), thử lại ở lần quét sau",
                     (long long)due[i].order_id, (int)status);
            continue;
        }
        if (became_expired) {
            log_info("booking: đơn %lld hết hạn, đã nhả ghế", (long long)expired.order_id);
            push_order(expired.user_id, expired.order_id, "EXPIRED", expired.notification_id, expired.message);
        }
    }
}
