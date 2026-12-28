#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "payment.h"
#include "payment_internal.h"
#include "payment_repo.h"
#include "booking.h"
#include "config.h"
#include "db.h"
#include "log.h"
#include "push.h"

// ---------- Việc nền: đối soát đơn VERIFYING bằng querydr (docs/business-rules.md mục 3.4) ----------
//
// Đơn khách tự hủy khi đã có link cũng được hỏi cho tới verify_deadline, để hoàn tiền nếu khách đã lỡ trả.
// Mỗi vòng: (1) đọc danh sách đơn cần hỏi, (2) hỏi VNPAY từng đơn qua HTTPS, KHÔNG giữ transaction hay khóa,
// (3) với mỗi đơn đã có kết luận, mở một transaction ngắn để ghi payments và chốt đơn bằng booking_mark_paid hoặc
// booking_close_unpaid, (4) sau COMMIT mới đẩy PUSH. Việc chậm (mạng) nằm tách hẳn khỏi việc ghi database.

#define MAX_ORDERS_PER_RUN 10   // mỗi lần hỏi tối đa 5 giây; giữ nhỏ để không làm trễ việc nền khác trên cùng luồng
#define QUERY_INTERVAL_SECONDS 60   // không hỏi VNPAY về cùng một giao dịch dày hơn mức này

// Ghi kết quả vào payments. Chỉ ghi khi dòng còn PENDING: lần khác (IPN) đã xử lý rồi thì *changed = false.
static status_t record_result(sqlite3 *db, const verifying_payment_t *payment, const payment_query_result_t *result,
                              const char *new_status, int64_t now, bool *changed) {
    payment_outcome_t outcome = {
        .transaction_no = result->transaction_no,
        .bank_code = result->bank_code,
        .response_code = result->status_code,
        .is_ipn = false
    };
    return payment_repo_record_outcome(db, payment->payment_id, "PENDING", new_status, &outcome, now, changed);
}

// Trong transaction: ghi payments rồi chốt đơn. *applied = false nếu đơn đã được xử lý nơi khác.
static status_t settle_in_transaction(sqlite3 *db, const verifying_payment_t *payment, const payment_query_result_t *result,
                                      int64_t now, settled_order_t *settled, bool *applied) {
    *applied = false;
    bool is_paid = result->outcome == PAYMENT_QUERY_PAID;
    bool changed = false;
    status_t status = record_result(db, payment, result, is_paid ? "SUCCESS" : "FAILED", now, &changed);
    if (status != STATUS_OK || !changed) return status;

    if (is_paid) {
        status = booking_mark_paid(db, payment->order_id, now, settled);
    }
    else {
        // VNPAY không có giao dịch: link đã hết hạn nên khách không thể trả nữa -> EXPIRED; lỗi giao dịch -> FAILED
        const char *final_status = result->outcome == PAYMENT_QUERY_NOT_FOUND ? "EXPIRED" : "FAILED";
        status = booking_close_unpaid(db, payment->order_id, final_status, now, settled);
    }
    if (status == STATUS_OK) *applied = true;
    return status;
}

// VNPAY đã có kết luận nhưng đơn không còn chờ thanh toán (khách đã hủy, hoặc hết hạn giữa lúc hỏi): không cấp vé. Đã thu
// tiền thì ghi nhận và tạo yêu cầu hoàn toàn bộ (quy tắc 5), việc nền hoàn tiền sẽ gửi sang VNPAY; chưa thu thì chỉ
// đóng giao dịch để không hỏi lại.
static void record_after_close(sqlite3 *db, const verifying_payment_t *payment, const payment_query_result_t *result,
                               int64_t now) {
    bool is_paid = result->outcome == PAYMENT_QUERY_PAID;
    bool changed = false;
    if (db_begin_write(db) != STATUS_OK) return;
    status_t status = record_result(db, payment, result, is_paid ? "SUCCESS" : "FAILED", now, &changed);
    if (status == STATUS_OK && changed && is_paid) {
        status = payment_repo_insert_late_refund(db, payment->payment_id, payment->amount, now);
    }
    status = db_end_write(db, status);
    if (status != STATUS_OK || !changed || !is_paid) return;   // lỗi thì lần sau thử lại; !changed: IPN đã ghi nhận khoản tiền này
    log_info("payment: đơn %lld đã trả tiền (giao dịch %s) nhưng không còn chờ thanh toán: đã tạo yêu cầu hoàn tiền",
             (long long)payment->order_id, payment->txn_ref);
}

static void push_settled(const settled_order_t *settled, const char *final_status) {
    if (strcmp(final_status, "PAID") == 0) {
        push_ticket(settled->user_id, settled->booking_code, settled->order_id, settled->ticket_count,
                    settled->notification_id);
    }
    push_order(settled->user_id, settled->order_id, final_status, settled->notification_id, settled->message);
}

void payment_reconcile_orders(void) {
    if (config_vnpay_tmn_code() == NULL || config_vnpay_hash_secret() == NULL) return;   // chưa cấu hình thì không hỏi được
    sqlite3 *db = db_get();
    if (db == NULL) return;

    verifying_payment_t payments[MAX_ORDERS_PER_RUN];
    size_t count = 0;
    int64_t started_at = (int64_t)time(NULL);
    if (payment_repo_list_verifying(db, started_at, started_at - QUERY_INTERVAL_SECONDS, payments, MAX_ORDERS_PER_RUN, &count) != STATUS_OK) return;

    for (size_t i = 0; i < count; i++) {
        payment_query_result_t result;
        status_t status = payment_query(payments[i].txn_ref, payments[i].created_at, payments[i].amount, &result);
        payment_repo_mark_queried(db, payments[i].payment_id, (int64_t)time(NULL));   // ghi lỗi thì chỉ hỏi lại sớm hơn
        if (status != STATUS_OK) continue;                          // lỗi mạng, sai chữ ký...: lần sau hỏi lại
        if (result.outcome == PAYMENT_QUERY_PENDING) continue;      // VNPAY chưa kết luận: giữ ghế, hỏi lại sau

        int64_t now = (int64_t)time(NULL);
        // Link chưa hết hạn thì khách vẫn trả được: "không có giao dịch" lúc này chưa phải kết luận
        if (result.outcome == PAYMENT_QUERY_NOT_FOUND && now < payments[i].hold_expires_at) continue;

        settled_order_t settled;
        bool applied = false;
        status = db_begin_write(db);
        if (status != STATUS_OK) return;                            // database bận: lần sau thử lại
        status = settle_in_transaction(db, &payments[i], &result, now, &settled, &applied);
        status = db_end_write(db, status);

        if (status == STATUS_ORDER_STATE_INVALID) {
            record_after_close(db, &payments[i], &result, now);
            continue;
        }
        if (status != STATUS_OK) {
            log_info("payment: không chốt được đơn %lld (mã %d), thử lại ở lần sau", (long long)payments[i].order_id,
                     (int)status);
            continue;
        }
        if (!applied) continue;                                     // nơi khác đã xử lý giao dịch này

        const char *final_status = result.outcome == PAYMENT_QUERY_PAID ? "PAID"
                                 : result.outcome == PAYMENT_QUERY_NOT_FOUND ? "EXPIRED" : "FAILED";
        log_info("payment: đối soát đơn %lld -> %s", (long long)payments[i].order_id, final_status);
        push_settled(&settled, final_status);
    }
}
