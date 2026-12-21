#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "admin.h"
#include "db.h"
#include "log.h"
#include "notify.h"
#include "push.h"

#define VIETNAM_UTC_OFFSET_SECONDS (7 * 60 * 60)
#define MESSAGE_BUFFER_SIZE 768   // lý do 255 byte + phần cố định; notify_create cắt xuống 511 byte nếu cần

typedef struct {
    int64_t flight_id;
    char flight_number[FLIGHT_NUMBER_SIZE];
    int64_t depart_at;
    int64_t arrive_at;
    char status[FLIGHT_STATUS_SIZE];
} flight_row_t;

// Một người có vé trên chuyến bị đổi
typedef struct {
    int64_t user_id;
    char email[EMAIL_SIZE];
    int64_t notification_id;
} affected_user_t;

static const char *change_name(admin_flight_change_t change) {
    switch (change) {
        case ADMIN_FLIGHT_DELAY: return "DELAY";
        case ADMIN_FLIGHT_RESCHEDULE: return "RESCHEDULE";
        default: return "CANCEL";
    }
}

// Giá trị của flight_events.kind và flights.status
static const char *event_name(admin_flight_change_t change) {
    switch (change) {
        case ADMIN_FLIGHT_DELAY: return "DELAYED";
        case ADMIN_FLIGHT_RESCHEDULE: return "RESCHEDULED";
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

static status_t exec_sql(sqlite3 *db, const char *sql) {
    int rc = sqlite3_exec(db, sql, NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        log_info("admin: %s: %s", sql, sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}

static status_t read_flight(sqlite3 *db, int64_t flight_id, flight_row_t *flight) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "SELECT id, flight_no, depart_at, arrive_at, status FROM flights WHERE id = ?1",
                           -1, &stmt, NULL) != SQLITE_OK) {
        log_info("admin: prepare read_flight: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, flight_id);
    int rc = sqlite3_step(stmt);
    status_t status = STATUS_OK;
    if (rc == SQLITE_ROW) {
        flight->flight_id = sqlite3_column_int64(stmt, 0);
        snprintf(flight->flight_number, sizeof(flight->flight_number), "%s", (const char *)sqlite3_column_text(stmt, 1));
        flight->depart_at = sqlite3_column_int64(stmt, 2);
        flight->arrive_at = sqlite3_column_int64(stmt, 3);
        snprintf(flight->status, sizeof(flight->status), "%s", (const char *)sqlite3_column_text(stmt, 4));
    }
    else if (rc == SQLITE_DONE) {
        status = STATUS_FLIGHT_NOT_FOUND;
    }
    else {
        log_info("admin: step read_flight: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// Ghi flight_events và cập nhật chuyến. new_depart_at = 0 khi hủy.
static status_t write_change(sqlite3 *db, const flight_row_t *flight, admin_flight_change_t change,
                             int64_t new_depart_at, const char *reason, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "INSERT INTO flight_events (flight_id, kind, old_depart_at, new_depart_at, reason, created_at) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6)", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("admin: prepare INSERT flight_events: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, flight->flight_id);
    sqlite3_bind_text(stmt, 2, event_name(change), -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 3, flight->depart_at);
    if (change == ADMIN_FLIGHT_CANCEL) sqlite3_bind_null(stmt, 4);
    else sqlite3_bind_int64(stmt, 4, new_depart_at);
    sqlite3_bind_text(stmt, 5, reason, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, now);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("admin: step INSERT flight_events: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }

    // Giờ đến dời cùng khoảng với giờ đi để thời gian bay không đổi
    int64_t delta = change == ADMIN_FLIGHT_CANCEL ? 0 : new_depart_at - flight->depart_at;
    rc = sqlite3_prepare_v2(db, "UPDATE flights SET status = ?2, depart_at = depart_at + ?3, arrive_at = arrive_at + ?3 "
                                "WHERE id = ?1", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("admin: prepare UPDATE flights: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, flight->flight_id);
    sqlite3_bind_text(stmt, 2, event_name(change), -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 3, delta);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        // UNIQUE (flight_no, depart_at): đã có chuyến cùng số hiệu ở giờ mới
        if (sqlite3_extended_errcode(db) == SQLITE_CONSTRAINT_UNIQUE) return STATUS_INVALID_VALUE;
        log_info("admin: step UPDATE flights: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}

// Mỗi người có vé ISSUED trên chuyến một dòng; *ticket_count là tổng số vé. Người gọi free(*users).
static status_t read_affected_users(sqlite3 *db, int64_t flight_id, affected_user_t **users, size_t *user_count,
                                    int *ticket_count) {
    *users = NULL;
    *user_count = 0;
    *ticket_count = 0;
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "SELECT u.id, u.email, COUNT(t.id) FROM tickets t "
        "JOIN order_items oi ON oi.id = t.order_item_id "
        "JOIN orders o ON o.id = oi.order_id "
        "JOIN bookings b ON b.id = o.booking_id "
        "JOIN users u ON u.id = b.user_id "
        "WHERE oi.flight_id = ?1 AND t.status = 'ISSUED' GROUP BY u.id ORDER BY u.id", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("admin: prepare affected: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, flight_id);

    size_t capacity = 0;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (*user_count == capacity) {
            capacity = capacity == 0 ? 16 : capacity * 2;
            affected_user_t *grown = realloc(*users, capacity * sizeof(**users));
            if (grown == NULL) {
                sqlite3_finalize(stmt);
                free(*users);
                *users = NULL;
                return STATUS_INTERNAL_ERROR;
            }
            *users = grown;
        }
        affected_user_t *user = &(*users)[(*user_count)++];
        user->user_id = sqlite3_column_int64(stmt, 0);
        snprintf(user->email, sizeof(user->email), "%s", (const char *)sqlite3_column_text(stmt, 1));
        user->notification_id = 0;
        *ticket_count += sqlite3_column_int(stmt, 2);
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("admin: step affected: %s", sqlite3_errmsg(db));
        free(*users);
        *users = NULL;
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}

static void build_message(const flight_row_t *flight, admin_flight_change_t change, int64_t new_depart_at,
                          const char *reason, char *out, size_t out_size) {
    char old_time[32], new_time[32];
    format_vietnam_time(flight->depart_at, old_time, sizeof(old_time));
    format_vietnam_time(new_depart_at, new_time, sizeof(new_time));
    switch (change) {
        case ADMIN_FLIGHT_DELAY:
            snprintf(out, out_size, "Chuyến %s bị hoãn: giờ đi mới %s (giờ cũ %s). Lý do: %s",
                     flight->flight_number, new_time, old_time, reason);
            break;
        case ADMIN_FLIGHT_RESCHEDULE:
            snprintf(out, out_size, "Chuyến %s đổi giờ đi từ %s sang %s. Lý do: %s",
                     flight->flight_number, old_time, new_time, reason);
            break;
        default:
            snprintf(out, out_size, "Chuyến %s (giờ đi %s) đã bị hủy. Lý do: %s",
                     flight->flight_number, old_time, reason);
            break;
    }
}

// Phần việc trong transaction. Lỗi ở đâu cũng trả về, người gọi ROLLBACK.
static status_t change_in_transaction(sqlite3 *db, int64_t flight_id, admin_flight_change_t change,
                                      int64_t new_depart_at, const char *reason, int64_t now,
                                      flight_row_t *flight, affected_user_t **users, size_t *user_count,
                                      int *ticket_count) {
    status_t status = read_flight(db, flight_id, flight);
    if (status != STATUS_OK) return status;

    // Chuyến đã hủy, đã bay hoặc đã quá giờ đi thì không đổi được nữa
    if (strcmp(flight->status, "CANCELLED") == 0 || strcmp(flight->status, "DEPARTED") == 0
        || flight->depart_at <= now) {
        return STATUS_FLIGHT_NOT_BOOKABLE;
    }
    if (change == ADMIN_FLIGHT_DELAY && new_depart_at <= flight->depart_at) return STATUS_INVALID_VALUE;
    if (change == ADMIN_FLIGHT_RESCHEDULE && (new_depart_at == flight->depart_at || new_depart_at <= now)) {
        return STATUS_INVALID_VALUE;
    }

    status = read_affected_users(db, flight_id, users, user_count, ticket_count);
    if (status != STATUS_OK) return status;
    status = write_change(db, flight, change, new_depart_at, reason, now);
    if (status != STATUS_OK) return status;

    char message[MESSAGE_BUFFER_SIZE];
    build_message(flight, change, new_depart_at, reason, message, sizeof(message));
    char subject[64];
    snprintf(subject, sizeof(subject), "Thay đổi chuyến bay %s", flight->flight_number);
    for (size_t i = 0; i < *user_count; i++) {
        affected_user_t *user = &(*users)[i];
        status = notify_create(db, user->user_id, "FLIGHT", message, flight_id, now, &user->notification_id);
        if (status != STATUS_OK) return status;
        status = notify_queue_email(db, user->email, subject, message, now);
        if (status != STATUS_OK) return status;
    }
    return STATUS_OK;
}

status_t admin_change_flight(int64_t flight_id, admin_flight_change_t change, int64_t new_depart_at,
                             const char *reason, int64_t now, int *ticket_count, int *pushed_count) {
    *ticket_count = 0;
    *pushed_count = 0;
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    // BEGIN IMMEDIATE: hai quản trị viên đổi cùng một chuyến chạy lần lượt
    status_t status = exec_sql(db, "BEGIN IMMEDIATE");
    if (status != STATUS_OK) return status;

    flight_row_t flight;
    affected_user_t *users = NULL;
    size_t user_count = 0;
    status = change_in_transaction(db, flight_id, change, new_depart_at, reason, now, &flight, &users, &user_count,
                                   ticket_count);
    if (status == STATUS_OK) status = exec_sql(db, "COMMIT");
    if (status != STATUS_OK) {
        exec_sql(db, "ROLLBACK");
        free(users);
        *ticket_count = 0;
        return status;
    }

    // Chỉ gửi tin đẩy sau khi đã commit: người nhận không bao giờ thấy tin về thay đổi chưa được lưu
    for (size_t i = 0; i < user_count; i++) {
        if (push_flight(users[i].user_id, flight.flight_id, flight.flight_number, change_name(change),
                        flight.depart_at, change == ADMIN_FLIGHT_CANCEL ? 0 : new_depart_at,
                        users[i].notification_id, reason)) {
            (*pushed_count)++;
        }
    }
    free(users);
    return STATUS_OK;
}
