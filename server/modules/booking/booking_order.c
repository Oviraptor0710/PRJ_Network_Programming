#include <stdio.h>
#include <string.h>
#include <time.h>
#include "booking.h"
#include "booking_internal.h"
#include "booking_repo.h"
#include "config.h"
#include "db.h"

// ---------- ORDER và chuẩn bị thanh toán ----------

static status_t load_order(sqlite3 *db, int64_t user_id, int64_t order_id, order_info_t *order) {
    status_t status = booking_repo_get_order(db, user_id, order_id, order);
    return status == STATUS_NOT_FOUND ? STATUS_ORDER_NOT_FOUND : status;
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
    bool changed = false;
    status = booking_repo_move_order(db, order_id, "HOLD", "PENDING_PAYMENT", 0, now, &changed);
    if (status != STATUS_OK) return status;
    snprintf(order->status, sizeof(order->status), "PENDING_PAYMENT");
    return STATUS_OK;
}

status_t booking_begin_verifying(sqlite3 *db, int64_t order_id, int64_t now) {
    bool changed = false;
    return booking_repo_move_order(db, order_id, "PENDING_PAYMENT", "VERIFYING", now + config_hold_seconds(), now, &changed);
}

// ---------- CANCEL_ORDER ----------

static status_t cancel_order_in_transaction(sqlite3 *db, int64_t user_id, int64_t order_id, int64_t now) {
    order_info_t order;
    status_t status = load_order(db, user_id, order_id, &order);
    if (status != STATUS_OK) return status;
    bool has_link = strcmp(order.status, "PENDING_PAYMENT") == 0;
    if (strcmp(order.status, "EXPIRED") == 0) return STATUS_ORDER_EXPIRED;
    if (!has_link && strcmp(order.status, "HOLD") != 0) return STATUS_ORDER_STATE_INVALID;
    if (now >= order.hold_expires_at) return STATUS_ORDER_EXPIRED;   // luồng nền xử lý; nhờ vậy hủy luôn xảy ra trước hạn

    // Link VNPAY còn dùng được đến hold_expires_at và không thu hồi được, nên còn phải hỏi VNPAY sau mốc đó
    int64_t verify_deadline = has_link ? order.hold_expires_at + config_hold_seconds() : 0;
    bool changed = false;
    status = booking_repo_move_order(db, order_id, order.status, "EXPIRED", verify_deadline, now, &changed);
    if (status != STATUS_OK) return status;
    if (!changed) return STATUS_ORDER_STATE_INVALID;
    return booking_release_order_seats(db, order_id);
}

status_t booking_cancel_order(int64_t user_id, int64_t order_id) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    status_t status = db_begin_write(db);
    if (status != STATUS_OK) return status;
    return db_end_write(db, cancel_order_in_transaction(db, user_id, order_id, (int64_t)time(NULL)));
}
