#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "flight.h"
#include "flight_repo.h"
#include "db.h"

#define BOOKABLE_LEAD_SECONDS (3 * 3600)        // chỉ bán chuyến khởi hành sau hiện tại ít nhất 3 giờ
#define VIETNAM_UTC_OFFSET_SECONDS (7 * 3600)
#define SECONDS_PER_DAY 86400

bool flight_parse_date(const char *text, int64_t *day_start) {
    if (strlen(text) != 10) return false;
    for (int i = 0; i < 10; i++) {
        if (i == 4 || i == 7) {
            if (text[i] != '-') return false;
        }
        else if (!isdigit((unsigned char)text[i])) {
            return false;
        }
    }
    int year, month, day;
    if (sscanf(text, "%4d-%2d-%2d", &year, &month, &day) != 3) return false;

    struct tm parts = { .tm_year = year - 1900, .tm_mon = month - 1, .tm_mday = day };
    time_t utc = timegm(&parts);   // timegm chỉnh ngày không có thật (30/02 thành 02/03), nên so lại bên dưới
    if (utc == (time_t)-1 || parts.tm_mday != day || parts.tm_mon != month - 1) return false;

    *day_start = (int64_t)utc - VIETNAM_UTC_OFFSET_SECONDS;
    return true;
}

// Giờ đi sớm nhất còn được bán, tính từ bây giờ.
static int64_t min_bookable_depart_at(void) {
    return (int64_t)time(NULL) + BOOKABLE_LEAD_SECONDS;
}

status_t flight_search(const char *origin, const char *destination, int64_t day_start, int passengers,
                       const char *seat_class, flight_sort_t sort, const char *airline_code,
                       flight_info_t rows[], size_t max_rows, size_t *row_count) {
    *row_count = 0;
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    flight_filter_t filter = { .origin = origin, .destination = destination, .day_start = day_start,
                               .day_end = day_start + SECONDS_PER_DAY, .min_depart_at = min_bookable_depart_at(),
                               .passengers = passengers, .seat_class = seat_class, .airline_code = airline_code };
    return flight_repo_search(db, &filter, sort, rows, max_rows, row_count);
}

status_t flight_compare(const char *origin, const char *destination, int64_t day_start, int passengers,
                        const char *seat_class, flight_compare_row_t rows[], size_t max_rows, size_t *row_count) {
    *row_count = 0;
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    flight_filter_t filter = { .origin = origin, .destination = destination, .day_start = day_start,
                               .day_end = day_start + SECONDS_PER_DAY, .min_depart_at = min_bookable_depart_at(),
                               .passengers = passengers, .seat_class = seat_class, .airline_code = "" };
    return flight_repo_compare(db, &filter, rows, max_rows, row_count);
}

status_t flight_get(sqlite3 *db, int64_t flight_id, flight_schedule_t *flight) {
    status_t status = flight_repo_get(db, flight_id, flight);
    return status == STATUS_NOT_FOUND ? STATUS_FLIGHT_NOT_FOUND : status;
}

status_t flight_seatmap(int64_t flight_id, const char *seat_class, flight_seat_t rows[], size_t max_rows,
                        size_t *row_count) {
    *row_count = 0;
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    flight_schedule_t flight;
    status_t status = flight_get(db, flight_id, &flight);
    if (status != STATUS_OK) return status;
    return flight_repo_list_seats(db, flight_id, seat_class, rows, max_rows, row_count);
}

status_t flight_get_bookable(sqlite3 *db, int64_t flight_id, flight_schedule_t *flight) {
    status_t status = flight_get(db, flight_id, flight);
    if (status != STATUS_OK) return status;
    bool is_open = strcmp(flight->status, "SCHEDULED") == 0 || strcmp(flight->status, "DELAYED") == 0
                   || strcmp(flight->status, "RESCHEDULED") == 0;
    if (!is_open || flight->depart_at < min_bookable_depart_at()) return STATUS_FLIGHT_NOT_BOOKABLE;
    return STATUS_OK;
}

status_t flight_get_fare(sqlite3 *db, int64_t flight_id, const char *seat_class, int64_t *price) {
    return flight_repo_get_fare(db, flight_id, seat_class, price);
}

status_t flight_hold_seat(sqlite3 *db, int64_t flight_id, const char *seat_class, const char *requested_seat_no,
                          int64_t order_id, int64_t *seat_id, char seat_no[SEAT_NUMBER_SIZE]) {
    status_t status = flight_repo_find_available_seat(db, flight_id, seat_class, requested_seat_no, seat_id, seat_no);
    if (status == STATUS_NOT_FOUND) {
        return requested_seat_no[0] == '\0' ? STATUS_NOT_ENOUGH_SEATS : STATUS_SEAT_UNAVAILABLE;
    }
    if (status != STATUS_OK) return status;

    // Người gọi đang giữ transaction ghi nên không ai chen vào giữa lúc tìm và lúc giữ;
    // changed kiểm tra lại trạng thái ghế là lớp bảo vệ thứ hai.
    bool changed = false;
    status = flight_repo_hold_seat(db, *seat_id, order_id, &changed);
    if (status != STATUS_OK) return status;
    return changed ? STATUS_OK : STATUS_SEAT_UNAVAILABLE;
}

status_t flight_count_free_seats(sqlite3 *db, int64_t flight_id, const char *seat_class, int *count) {
    return flight_repo_count_available_seats(db, flight_id, seat_class, count);
}

status_t flight_sell_seat(sqlite3 *db, int64_t seat_id) {
    bool changed = false;
    status_t status = flight_repo_sell_seat(db, seat_id, &changed);
    if (status != STATUS_OK) return status;
    return changed ? STATUS_OK : STATUS_SEAT_UNAVAILABLE;
}

status_t flight_release_seat(sqlite3 *db, int64_t seat_id) {
    return flight_repo_release_seat(db, seat_id);
}

status_t flight_apply_change(sqlite3 *db, const flight_schedule_t *flight, const char *new_status,
                             int64_t new_depart_at, const char *reason, int64_t now) {
    status_t status = flight_repo_insert_event(db, flight->flight_id, new_status, flight->depart_at, new_depart_at,
                                               reason, now);
    if (status != STATUS_OK) return status;
    // Giờ đến dời cùng khoảng với giờ đi để thời gian bay không đổi
    int64_t delta = new_depart_at == 0 ? 0 : new_depart_at - flight->depart_at;
    return flight_repo_shift(db, flight->flight_id, new_status, delta);
}

status_t flight_has_major_change(sqlite3 *db, int64_t flight_id, int64_t since, int64_t min_delay_seconds, bool *result) {
    return flight_repo_has_major_change(db, flight_id, since, min_delay_seconds, result);
}
