#include <stdio.h>
#include <string.h>
#include <time.h>
#include "booking.h"
#include "booking_internal.h"
#include "booking_repo.h"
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
// Việc này không hỏi VNPAY: payment_reconcile_orders (module payment) hỏi querydr và chốt đơn VERIFYING trước khi đến
// verify_deadline. Đơn chưa được chốt đến lúc đó thì ở đây thành EXPIRED; IPN đến sau vẫn được hoàn tiền (quy tắc 5).

#define MAX_ORDERS_PER_TICK 50
#define MAX_SEATS_PER_ORDER (2 * MAX_PASSENGERS)
#define MESSAGE_SIZE 160

// Đơn đã chuyển sang EXPIRED trong transaction: dùng để đẩy PUSH sau khi COMMIT
typedef struct {
    int64_t user_id;
    int64_t order_id;
    int64_t notification_id;
    char message[MESSAGE_SIZE];
} expired_order_t;

status_t booking_release_order_seats(sqlite3 *db, int64_t order_id) {
    int64_t seat_ids[MAX_SEATS_PER_ORDER];
    size_t seat_count = 0;
    status_t status = booking_repo_list_held_seats(db, order_id, seat_ids, MAX_SEATS_PER_ORDER, &seat_count);
    for (size_t i = 0; status == STATUS_OK && i < seat_count; i++) {
        status = flight_release_seat(db, seat_ids[i]);
    }
    return status;
}

// Xử lý một đơn đến hạn trong một transaction. *expired được điền khi đơn thành EXPIRED (để đẩy PUSH sau COMMIT).
static status_t expire_one(sqlite3 *db, const due_order_t *due, int64_t now, bool *became_expired, expired_order_t *expired) {
    *became_expired = false;
    bool changed = false;
    int64_t order_id = due->order_id;
    if (strcmp(due->status, "PENDING_PAYMENT") == 0) {
        // Chưa kết luận được: giữ ghế, chờ xác minh thêm một khoảng bằng thời gian giữ ghế (ADR-004)
        return booking_begin_verifying(db, order_id, now);
    }
    status_t status = booking_repo_move_order(db, order_id, due->status, "EXPIRED", 0, now, &changed);
    if (status != STATUS_OK || !changed) return status;   // !changed: luồng khác đã xử lý đơn này

    status = booking_release_order_seats(db, order_id);
    if (status != STATUS_OK) return status;

    order_owner_t owner;
    status = booking_repo_get_order_owner(db, order_id, &owner);
    if (status != STATUS_OK) return status;
    expired->user_id = owner.user_id;
    expired->order_id = order_id;
    snprintf(expired->message, sizeof(expired->message), "Đơn %lld (mã đặt chỗ %s) đã hết hạn thanh toán, ghế đã được nhả",
             (long long)order_id, owner.booking_code);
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
    // Chỉ đọc; trạng thái được kiểm tra lại trong transaction của từng đơn
    if (booking_repo_find_due_orders(db, now, due, MAX_ORDERS_PER_TICK, &due_count) != STATUS_OK) return;

    for (size_t i = 0; i < due_count; i++) {
        expired_order_t expired;
        bool became_expired = false;

        status_t status = db_begin_write(db);
        if (status != STATUS_OK) return;   // database bận: tick sau thử lại
        status = expire_one(db, &due[i], now, &became_expired, &expired);
        status = db_end_write(db, status);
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
