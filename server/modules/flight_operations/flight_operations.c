#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "flight_operations.h"
#include "booking.h"
#include "db.h"
#include "flight.h"
#include "mailer.h"
#include "notify.h"
#include "push.h"

#define VIETNAM_UTC_OFFSET_SECONDS (7 * 60 * 60)
#define MESSAGE_BUFFER_SIZE 768   // lý do 255 byte + phần cố định; notify_create cắt xuống 511 byte nếu cần

static const char *change_name(flight_operations_change_t change) {
    switch (change) {
        case FLIGHT_OPERATIONS_DELAY: return "DELAY";
        case FLIGHT_OPERATIONS_RESCHEDULE: return "RESCHEDULE";
        default: return "CANCEL";
    }
}

// Giá trị của flight_events.kind và flights.status
static const char *event_name(flight_operations_change_t change) {
    switch (change) {
        case FLIGHT_OPERATIONS_DELAY: return "DELAYED";
        case FLIGHT_OPERATIONS_RESCHEDULE: return "RESCHEDULED";
        default: return "CANCELLED";
    }
}

// "14:30 20/12/2026" theo giờ Việt Nam
static void format_vietnam_time(int64_t unix_time, char *out, size_t out_size) {
    time_t shifted = (time_t)(unix_time + VIETNAM_UTC_OFFSET_SECONDS);
    struct tm parts;
    gmtime_r(&shifted, &parts);
    strftime(out, out_size, "%H:%M %d/%m/%Y", &parts);
}

static void build_message(const flight_schedule_t *flight, flight_operations_change_t change, int64_t new_depart_at,
                          const char *reason, char *out, size_t out_size) {
    char old_time[32], new_time[32];
    format_vietnam_time(flight->depart_at, old_time, sizeof(old_time));
    format_vietnam_time(new_depart_at, new_time, sizeof(new_time));
    switch (change) {
        case FLIGHT_OPERATIONS_DELAY:
            snprintf(out, out_size, "Chuyến %s bị hoãn: giờ đi mới %s (giờ cũ %s). Lý do: %s",
                     flight->flight_number, new_time, old_time, reason);
            break;
        case FLIGHT_OPERATIONS_RESCHEDULE:
            snprintf(out, out_size, "Chuyến %s đổi giờ đi từ %s sang %s. Lý do: %s",
                     flight->flight_number, old_time, new_time, reason);
            break;
        default:
            snprintf(out, out_size, "Chuyến %s (giờ đi %s) đã bị hủy. Lý do: %s",
                     flight->flight_number, old_time, reason);
            break;
    }
}

// Một người có nhiều email liên hệ thì chiếm nhiều dòng liền nhau: chỉ dòng đầu tạo thông báo và tin PUSH
static bool is_same_user_as_previous(const booking_affected_user_t *users, size_t i) {
    return i > 0 && users[i].user_id == users[i - 1].user_id;
}

// Phần việc trong transaction. Lỗi ở đâu cũng trả về, người gọi ROLLBACK.
static status_t change_in_transaction(sqlite3 *db, int64_t flight_id, flight_operations_change_t change,
                                      int64_t new_depart_at, const char *reason, int64_t now,
                                      flight_schedule_t *flight, booking_affected_user_t **users, size_t *user_count,
                                      int *ticket_count) {
    status_t status = flight_get(db, flight_id, flight);
    if (status != STATUS_OK) return status;

    // Chuyến đã hủy, đã bay hoặc đã quá giờ đi thì không đổi được nữa
    if (strcmp(flight->status, "CANCELLED") == 0 || strcmp(flight->status, "DEPARTED") == 0
        || flight->depart_at <= now) {
        return STATUS_FLIGHT_NOT_BOOKABLE;
    }
    if (change == FLIGHT_OPERATIONS_DELAY && new_depart_at <= flight->depart_at) return STATUS_INVALID_VALUE;
    if (change == FLIGHT_OPERATIONS_RESCHEDULE && (new_depart_at == flight->depart_at || new_depart_at <= now)) {
        return STATUS_INVALID_VALUE;
    }

    status = booking_list_affected_users(db, flight_id, users, user_count, ticket_count);
    if (status != STATUS_OK) return status;
    status = flight_apply_change(db, flight, event_name(change), change == FLIGHT_OPERATIONS_CANCEL ? 0 : new_depart_at,
                                 reason, now);
    if (status != STATUS_OK) return status;

    char message[MESSAGE_BUFFER_SIZE];
    build_message(flight, change, new_depart_at, reason, message, sizeof(message));
    char subject[64];
    snprintf(subject, sizeof(subject), "Thay đổi chuyến bay %s", flight->flight_number);
    for (size_t i = 0; i < *user_count; i++) {
        booking_affected_user_t *user = &(*users)[i];
        if (!is_same_user_as_previous(*users, i)) {
            status = notify_create(db, user->user_id, "FLIGHT", message, flight_id, 0, now, &user->notification_id);
            if (status != STATUS_OK) return status;
        }
        status = mailer_queue_email(db, user->email, subject, message, now);
        if (status != STATUS_OK) return status;
    }
    return STATUS_OK;
}

status_t flight_operations_set_status(int64_t flight_id, flight_operations_change_t change, int64_t new_depart_at,
                                      const char *reason, int64_t now, int *ticket_count, int *pushed_count) {
    *ticket_count = 0;
    *pushed_count = 0;
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    // Transaction ghi: hai quản trị viên đổi cùng một chuyến chạy lần lượt
    status_t status = db_begin_write(db);
    if (status != STATUS_OK) return status;

    flight_schedule_t flight;
    booking_affected_user_t *users = NULL;
    size_t user_count = 0;
    status = db_end_write(db, change_in_transaction(db, flight_id, change, new_depart_at, reason, now, &flight, &users,
                                                    &user_count, ticket_count));
    if (status != STATUS_OK) {
        free(users);
        *ticket_count = 0;
        return status;
    }

    // Chỉ gửi tin đẩy sau khi đã commit: người nhận không bao giờ thấy tin về thay đổi chưa được lưu
    for (size_t i = 0; i < user_count; i++) {
        if (is_same_user_as_previous(users, i)) continue;
        if (push_flight(users[i].user_id, flight.flight_id, flight.flight_number, change_name(change),
                        flight.depart_at, change == FLIGHT_OPERATIONS_CANCEL ? 0 : new_depart_at,
                        users[i].notification_id, reason)) {
            (*pushed_count)++;
        }
    }
    free(users);
    return STATUS_OK;
}
