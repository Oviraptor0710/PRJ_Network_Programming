#include <stdio.h>
#include <string.h>
#include <time.h>
#include "booking.h"
#include "booking_internal.h"
#include "booking_repo.h"
#include "flight.h"
#include "log.h"
#include "mailer.h"
#include "notify.h"

// ---------- Chốt đơn khi đã biết kết quả thanh toán (docs/business-rules.md mục 3.4 và 3.5) ----------
//
// booking_mark_paid và booking_close_unpaid chạy trong transaction của người gọi (payment): đổi trạng thái đơn, ghế và vé cùng một lần COMMIT,
// nên không bao giờ có đơn PAID mà thiếu vé hoặc ghế còn HELD.

#define MAX_ITEMS_PER_ORDER (2 * MAX_PASSENGERS)

// Đơn CHANGE: vé cũ thành EXCHANGED (trỏ tới vé mới) và nhả ghế cũ. Vé cũ không còn ISSUED (ví dụ vừa bị hủy) thì
// bỏ qua: khách đã trả tiền nên không được làm hỏng việc cấp vé mới.
static status_t exchange_old_ticket(sqlite3 *db, int64_t old_ticket_id, int64_t new_ticket_id, int64_t now) {
    int64_t old_seat_id;
    status_t status = booking_repo_get_issued_seat(db, old_ticket_id, &old_seat_id);
    if (status == STATUS_NOT_FOUND) {
        log_info("booking: vé cũ %lld của đơn đổi vé không còn ISSUED, bỏ qua bước đổi", (long long)old_ticket_id);
        return STATUS_OK;
    }
    if (status != STATUS_OK) return status;

    bool changed = false;
    status = booking_repo_close_ticket(db, old_ticket_id, "EXCHANGED", new_ticket_id, now, &changed);
    if (status != STATUS_OK) return status;
    return flight_release_seat(db, old_seat_id);
}

// ---------- Email vé điện tử ----------

#define TICKET_EMAIL_SIZE 4096
#define VIETNAM_UTC_OFFSET_SECONDS (7 * 3600)

// Thư quá dài thì cắt bớt, vé vẫn có trong ứng dụng.
static void build_ticket_email(const char *booking_code, const ticket_info_t tickets[], size_t ticket_count,
                               char *body, size_t body_size) {
    size_t used = (size_t)snprintf(body, body_size, "Cảm ơn bạn đã đặt vé. Mã đặt chỗ: %s\n\n", booking_code);
    for (size_t i = 0; i < ticket_count; i++) {
        const ticket_info_t *ticket = &tickets[i];
        time_t depart = (time_t)(ticket->depart_at + VIETNAM_UTC_OFFSET_SECONDS);
        struct tm parts;
        char depart_text[32] = "";
        if (gmtime_r(&depart, &parts) != NULL) strftime(depart_text, sizeof(depart_text), "%d/%m/%Y %H:%M", &parts);
        int written = snprintf(body + used, body_size - used,
                               "Vé %s - %s\n  Chuyến %s, %s -> %s, khởi hành %s (giờ Việt Nam)\n  Ghế %s, hạng %s\n\n",
                               ticket->ticket_no, ticket->full_name, ticket->flight_number, ticket->origin,
                               ticket->destination, depart_text, ticket->seat_no, ticket->seat_class);
        if (written < 0 || (size_t)written >= body_size - used) break;
        used += (size_t)written;
    }
}

// Xếp email vé của đơn vừa PAID vào hàng đợi (luồng nền gửi, lỗi thì thử lại). Cùng transaction với
// việc cấp vé: đơn PAID thì chắc chắn có email trong hàng đợi.
static status_t queue_ticket_email(sqlite3 *db, int64_t order_id, const order_owner_t *owner, int64_t now) {
    ticket_info_t tickets[MAX_ITEMS_PER_ORDER];
    size_t ticket_count = 0;
    status_t status = booking_repo_list_order_tickets(db, order_id, tickets, MAX_ITEMS_PER_ORDER, &ticket_count);
    if (status != STATUS_OK) return status;

    char body[TICKET_EMAIL_SIZE];
    build_ticket_email(owner->booking_code, tickets, ticket_count, body, sizeof(body));
    char subject[128];
    snprintf(subject, sizeof(subject), "Vé điện tử, mã đặt chỗ %s", owner->booking_code);
    return mailer_queue_email(db, owner->contact_email, subject, body, now);
}

// ---------- Chốt đơn ----------

// Đơn đang chờ kết quả thanh toán -> new_status. Đơn ở trạng thái khác: STATUS_ORDER_STATE_INVALID.
static status_t settle_order(sqlite3 *db, int64_t order_id, const char *new_status, int64_t now) {
    bool changed = false;
    status_t status = booking_repo_settle_order(db, order_id, new_status, now, &changed);
    if (status == STATUS_OK && !changed) return STATUS_ORDER_STATE_INVALID;
    return status;
}

status_t booking_mark_paid(sqlite3 *db, int64_t order_id, int64_t now, settled_order_t *settled) {
    status_t status = settle_order(db, order_id, "PAID", now);
    if (status != STATUS_OK) return status;

    order_item_t items[MAX_ITEMS_PER_ORDER];
    size_t item_count = 0;
    status = booking_repo_list_order_items(db, order_id, items, MAX_ITEMS_PER_ORDER, &item_count);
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
    order_owner_t owner;
    status = booking_repo_get_order_owner(db, order_id, &owner);
    if (status != STATUS_OK) return status;
    settled->user_id = owner.user_id;
    snprintf(settled->booking_code, sizeof(settled->booking_code), "%s", owner.booking_code);
    snprintf(settled->message, sizeof(settled->message), "Thanh toán thành công, đã cấp %d vé%s (mã đặt chỗ %s)",
             settled->ticket_count, owner.trip, settled->booking_code);
    status = notify_create(db, settled->user_id, "TICKET", settled->message, 0, 0, now, &settled->notification_id);
    if (status != STATUS_OK) return status;
    return queue_ticket_email(db, order_id, &owner, now);
}

void booking_write_unpaid_message(const order_owner_t *owner, bool is_failed, char *message, size_t message_size) {
    const char *reason = is_failed ? "thanh toán không thành công" : "đã hết hạn thanh toán";
    if (owner->is_change) {
        snprintf(message, message_size, "Đổi vé sang chuyến%s (mã đặt chỗ %s) %s, vé cũ vẫn giữ nguyên",
                 owner->trip, owner->booking_code, reason);
    }
    else {
        snprintf(message, message_size, "Đặt chỗ%s (mã đặt chỗ %s) %s, ghế đã được nhả",
                 owner->trip, owner->booking_code, reason);
    }
}

status_t booking_close_unpaid(sqlite3 *db, int64_t order_id, const char *final_status, int64_t now,
                              settled_order_t *settled) {
    bool is_failed = strcmp(final_status, "FAILED") == 0;
    if (!is_failed && strcmp(final_status, "EXPIRED") != 0) return STATUS_INVALID_VALUE;

    status_t status = settle_order(db, order_id, final_status, now);
    if (status != STATUS_OK) return status;
    status = booking_release_order_seats(db, order_id);
    if (status != STATUS_OK) return status;

    order_owner_t owner;
    status = booking_repo_get_order_owner(db, order_id, &owner);
    if (status != STATUS_OK) return status;
    settled->order_id = order_id;
    settled->ticket_count = 0;
    settled->user_id = owner.user_id;
    snprintf(settled->booking_code, sizeof(settled->booking_code), "%s", owner.booking_code);
    booking_write_unpaid_message(&owner, is_failed, settled->message, sizeof(settled->message));
    return notify_create(db, settled->user_id, "ORDER", settled->message, 0, 0, now, &settled->notification_id);
}
