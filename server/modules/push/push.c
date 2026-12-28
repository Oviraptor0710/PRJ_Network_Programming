#include <stdio.h>
#include "push.h"
#include "codec.h"
#include "log.h"
#include "session.h"
#include "size_limits.h"

static void int64_to_text(int64_t value, char *out, size_t out_size) {
    snprintf(out, out_size, "%lld", (long long)value);
}

// Ghép và gửi một tin. Dòng không ghép được (lỗi lập trình hoặc nội dung quá dài) thì ghi log và bỏ.
static bool send_push(int64_t user_id, const char *const parts[], size_t part_count) {
    char line[MAX_LINE_SIZE + 1];
    size_t line_length;
    if (codec_join(parts, part_count, line, sizeof(line), &line_length) != STATUS_OK) {
        log_info("push: không ghép được tin %s cho user_id=%lld", parts[1], (long long)user_id);
        return false;
    }
    bool sent = session_send_line(user_id, line, line_length);
    log_info("push: user_id=%lld %s %s", (long long)user_id, parts[1], sent ? "đã gửi" : "không gửi được (không online hoặc kết nối đang bận)");
    return sent;
}

bool push_order(int64_t user_id, int64_t order_id, const char *new_status, int64_t notification_id,
                const char *message) {
    char order_id_text[24], notification_id_text[24];
    int64_to_text(order_id, order_id_text, sizeof(order_id_text));
    int64_to_text(notification_id, notification_id_text, sizeof(notification_id_text));
    const char *parts[] = { "PUSH", "ORDER", order_id_text, new_status, notification_id_text, message };
    return send_push(user_id, parts, 6);
}

bool push_ticket(int64_t user_id, const char *booking_code, int64_t order_id, int ticket_count,
                 int64_t notification_id) {
    char order_id_text[24], count_text[16], notification_id_text[24];
    int64_to_text(order_id, order_id_text, sizeof(order_id_text));
    snprintf(count_text, sizeof(count_text), "%d", ticket_count);
    int64_to_text(notification_id, notification_id_text, sizeof(notification_id_text));
    const char *parts[] = { "PUSH", "TICKET", booking_code, order_id_text, count_text, notification_id_text };
    return send_push(user_id, parts, 6);
}

bool push_flight(int64_t user_id, int64_t flight_id, const char *flight_number, const char *change_kind,
                 int64_t old_depart_at, int64_t new_depart_at, int64_t notification_id, const char *reason) {
    char flight_id_text[24], old_text[24], new_text[24], notification_id_text[24];
    int64_to_text(flight_id, flight_id_text, sizeof(flight_id_text));
    int64_to_text(old_depart_at, old_text, sizeof(old_text));
    if (new_depart_at == 0) new_text[0] = '\0';
    else int64_to_text(new_depart_at, new_text, sizeof(new_text));
    int64_to_text(notification_id, notification_id_text, sizeof(notification_id_text));
    const char *parts[] = { "PUSH", "FLIGHT", flight_id_text, flight_number, change_kind, old_text, new_text,
                            notification_id_text, reason };
    return send_push(user_id, parts, 9);
}

bool push_refund(int64_t user_id, const char *ticket_no, const char *refund_status, int64_t amount,
                 int64_t notification_id) {
    char amount_text[24], notification_id_text[24];
    int64_to_text(amount, amount_text, sizeof(amount_text));
    int64_to_text(notification_id, notification_id_text, sizeof(notification_id_text));
    const char *parts[] = { "PUSH", "REFUND", ticket_no, refund_status, amount_text, notification_id_text };
    return send_push(user_id, parts, 6);
}
