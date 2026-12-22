#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sqlite3.h>
#include "payment.h"
#include "payment_internal.h"
#include "booking.h"
#include "db.h"
#include "log.h"
#include "push.h"

// ---------- Việc nền: đối soát đơn VERIFYING bằng querydr (docs/business-rules.md mục 3.4) ----------
//
// Mỗi vòng: (1) đọc danh sách đơn cần hỏi, (2) hỏi VNPAY từng đơn qua HTTPS, KHÔNG giữ transaction hay khóa,
// (3) với mỗi đơn đã có kết luận, mở một transaction ngắn để ghi payments và chốt đơn bằng booking_mark_paid hoặc
// booking_close_unpaid, (4) sau COMMIT mới đẩy PUSH. Việc chậm (mạng) nằm tách hẳn khỏi việc ghi database.

#define MAX_ORDERS_PER_RUN 10   // mỗi lần hỏi tối đa 5 giây; giữ nhỏ để không làm trễ việc nền khác trên cùng luồng

typedef struct {
    int64_t order_id;
    int64_t payment_id;
    char txn_ref[TXN_REF_SIZE];
    int64_t created_at;
    int64_t amount;
} verifying_order_t;

static status_t begin_write(sqlite3 *db) {
    int rc = sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        log_info("payment: BEGIN IMMEDIATE (đối soát): %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}

static status_t end_write(sqlite3 *db, status_t status) {
    if (status == STATUS_OK) {
        int rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
        if (rc != SQLITE_OK) {
            log_info("payment: COMMIT (đối soát): %s", sqlite3_errmsg(db));
            status = db_status_from_sqlite(rc);
        }
    }
    if (status != STATUS_OK) sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    return status;
}

static status_t find_verifying_orders(sqlite3 *db, verifying_order_t orders[], size_t *count) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "SELECT o.id, p.id, p.txn_ref, p.created_at, p.amount FROM orders o JOIN payments p ON p.order_id = o.id "
        "WHERE o.status = 'VERIFYING' AND p.status = 'PENDING' ORDER BY o.id LIMIT ?1", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("payment: prepare find_verifying_orders: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    sqlite3_bind_int(stmt, 1, MAX_ORDERS_PER_RUN);

    *count = 0;
    status_t status = STATUS_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        verifying_order_t *order = &orders[(*count)++];
        order->order_id = sqlite3_column_int64(stmt, 0);
        order->payment_id = sqlite3_column_int64(stmt, 1);
        const unsigned char *text = sqlite3_column_text(stmt, 2);
        snprintf(order->txn_ref, sizeof(order->txn_ref), "%s", text == NULL ? "" : (const char *)text);
        order->created_at = sqlite3_column_int64(stmt, 3);
        order->amount = sqlite3_column_int64(stmt, 4);
    }
    if (rc != SQLITE_DONE) {
        log_info("payment: step find_verifying_orders: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// Ghi kết quả vào payments. Chỉ ghi khi dòng còn PENDING: lần khác (IPN) đã xử lý rồi thì *changed = false.
static status_t update_payment(sqlite3 *db, const verifying_order_t *order, const payment_query_result_t *result,
                               const char *new_status, int64_t now, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "UPDATE payments SET status = ?2, vnp_transaction_no = NULLIF(?3, ''), bank_code = NULLIF(?4, ''), "
        "response_code = NULLIF(?5, ''), paid_at = ?6 WHERE id = ?1 AND status = 'PENDING'", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("payment: prepare update_payment: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    sqlite3_bind_int64(stmt, 1, order->payment_id);
    sqlite3_bind_text(stmt, 2, new_status, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, result->transaction_no, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 4, result->bank_code, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 5, result->status_code, -1, SQLITE_STATIC);
    if (strcmp(new_status, "SUCCESS") == 0) sqlite3_bind_int64(stmt, 6, now);
    else sqlite3_bind_null(stmt, 6);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("payment: step update_payment: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    *changed = sqlite3_changes(db) == 1;
    return STATUS_OK;
}

// Trong transaction: ghi payments rồi chốt đơn. *applied = false nếu đơn đã được xử lý nơi khác.
static status_t settle_in_transaction(sqlite3 *db, const verifying_order_t *order, const payment_query_result_t *result,
                                      int64_t now, settled_order_t *settled, bool *applied) {
    *applied = false;
    bool is_paid = result->outcome == PAYMENT_QUERY_PAID;
    bool changed = false;
    status_t status = update_payment(db, order, result, is_paid ? "SUCCESS" : "FAILED", now, &changed);
    if (status != STATUS_OK || !changed) return status;

    if (is_paid) {
        status = booking_mark_paid(db, order->order_id, now, settled);
    }
    else {
        // VNPAY không có giao dịch: link đã hết hạn nên khách không thể trả nữa -> EXPIRED; lỗi giao dịch -> FAILED
        const char *final_status = result->outcome == PAYMENT_QUERY_NOT_FOUND ? "EXPIRED" : "FAILED";
        status = booking_close_unpaid(db, order->order_id, final_status, now, settled);
    }
    if (status == STATUS_OK) *applied = true;
    return status;
}

// Tiền đã vào nhưng đơn không còn chờ thanh toán (hết hạn giữa lúc hỏi): không cấp vé. Ghi nhận khoản tiền và tạo
// yêu cầu hoàn tiền toàn bộ (quy tắc 5); việc nền hoàn tiền sẽ gửi sang VNPAY.
static void record_late_payment(sqlite3 *db, const verifying_order_t *order, const payment_query_result_t *result,
                                int64_t now) {
    bool changed = false;
    if (begin_write(db) != STATUS_OK) return;
    status_t status = update_payment(db, order, result, "SUCCESS", now, &changed);
    if (status == STATUS_OK && changed) status = payment_request_late_refund(db, order->payment_id, order->amount, now);
    end_write(db, status);
    log_info("payment: đơn %lld đã trả tiền (giao dịch %s) nhưng không còn chờ thanh toán: đã tạo yêu cầu hoàn tiền",
             (long long)order->order_id, order->txn_ref);
}

static void push_settled(const settled_order_t *settled, const char *final_status) {
    if (strcmp(final_status, "PAID") == 0) {
        push_ticket(settled->user_id, settled->booking_code, settled->order_id, settled->ticket_count,
                    settled->notification_id);
    }
    push_order(settled->user_id, settled->order_id, final_status, settled->notification_id, settled->message);
}

void payment_reconcile_orders(void) {
    sqlite3 *db = db_get();
    if (db == NULL) return;

    verifying_order_t orders[MAX_ORDERS_PER_RUN];
    size_t order_count = 0;
    if (find_verifying_orders(db, orders, &order_count) != STATUS_OK) return;

    for (size_t i = 0; i < order_count; i++) {
        payment_query_result_t result;
        status_t status = payment_query(orders[i].txn_ref, orders[i].created_at, orders[i].amount, &result);
        if (status != STATUS_OK) continue;                          // lỗi mạng, sai chữ ký...: lần sau hỏi lại
        if (result.outcome == PAYMENT_QUERY_PENDING) continue;      // VNPAY chưa kết luận: giữ ghế, hỏi lại sau

        int64_t now = (int64_t)time(NULL);
        settled_order_t settled;
        bool applied = false;
        status = begin_write(db);
        if (status != STATUS_OK) return;                            // database bận: lần sau thử lại
        status = settle_in_transaction(db, &orders[i], &result, now, &settled, &applied);
        status = end_write(db, status);

        if (status == STATUS_ORDER_STATE_INVALID && result.outcome == PAYMENT_QUERY_PAID) {
            record_late_payment(db, &orders[i], &result, now);
            continue;
        }
        if (status != STATUS_OK) {
            log_info("payment: không chốt được đơn %lld (mã %d), thử lại ở lần sau", (long long)orders[i].order_id,
                     (int)status);
            continue;
        }
        if (!applied) continue;                                     // nơi khác đã xử lý giao dịch này

        const char *final_status = result.outcome == PAYMENT_QUERY_PAID ? "PAID"
                                 : result.outcome == PAYMENT_QUERY_NOT_FOUND ? "EXPIRED" : "FAILED";
        log_info("payment: đối soát đơn %lld -> %s", (long long)orders[i].order_id, final_status);
        push_settled(&settled, final_status);
    }
}
