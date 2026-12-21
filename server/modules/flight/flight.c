#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "flight.h"
#include "db.h"
#include "log.h"

#define BOOKABLE_LEAD_SECONDS (3 * 3600)        // chỉ bán chuyến khởi hành sau hiện tại ít nhất 3 giờ
#define VIETNAM_UTC_OFFSET_SECONDS (7 * 3600)
#define SECONDS_PER_DAY 86400

// Phần chung của câu SEARCH; phần ORDER BY nối thêm theo cách sắp xếp.
// Số ghế trống tính trong truy vấn con rồi lọc ở truy vấn ngoài vì WHERE không dùng được bí danh cột.
#define SEARCH_SQL_BASE \
    "SELECT id, airline_code, name, flight_no, origin, destination, depart_at, arrive_at, price, status, free_seats " \
    "FROM (" \
        "SELECT f.id, f.airline_code, a.name, f.flight_no, f.origin, f.destination, f.depart_at, f.arrive_at, " \
               "ff.price, f.status, " \
               "(SELECT COUNT(*) FROM seats s WHERE s.flight_id = f.id AND s.seat_class = ?1 " \
                                                  "AND s.status = 'AVAILABLE') AS free_seats " \
        "FROM flights f " \
        "JOIN airlines a ON a.code = f.airline_code " \
        "JOIN flight_fares ff ON ff.flight_id = f.id AND ff.seat_class = ?1 " \
        "WHERE f.origin = ?2 AND f.destination = ?3 " \
          "AND f.depart_at >= ?4 AND f.depart_at < ?5 AND f.depart_at >= ?6 " \
          "AND f.status IN ('SCHEDULED', 'DELAYED') " \
          "AND (?7 = '' OR f.airline_code = ?7)" \
    ") WHERE free_seats >= ?8 "

static const char *search_sql(flight_sort_t sort) {
    switch (sort) {
        case FLIGHT_SORT_DURATION:
            return SEARCH_SQL_BASE "ORDER BY (arrive_at - depart_at), price, depart_at LIMIT ?9";
        case FLIGHT_SORT_DEPART:
            return SEARCH_SQL_BASE "ORDER BY depart_at, price LIMIT ?9";
        case FLIGHT_SORT_PRICE:
        default:
            return SEARCH_SQL_BASE "ORDER BY price, depart_at LIMIT ?9";
    }
}

// Chép cột văn bản vào mảng; dài quá thì cắt (dữ liệu trong database đã bị CHECK giới hạn nên không xảy ra)
static void copy_column_text(sqlite3_stmt *stmt, int column, char *out, size_t out_size) {
    const unsigned char *text = sqlite3_column_text(stmt, column);
    snprintf(out, out_size, "%s", text == NULL ? "" : (const char*)text);
}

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

status_t flight_search(const char *origin, const char *destination, int64_t day_start, int passengers,
                       const char *seat_class, flight_sort_t sort, const char *airline_code,
                       flight_info_t rows[], size_t max_rows, size_t *row_count) {
    *row_count = 0;
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, search_sql(sort), -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("flight: prepare SEARCH: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_text(stmt, 1, seat_class, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, origin, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, destination, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, day_start);
    sqlite3_bind_int64(stmt, 5, day_start + SECONDS_PER_DAY);
    sqlite3_bind_int64(stmt, 6, (sqlite3_int64)time(NULL) + BOOKABLE_LEAD_SECONDS);
    sqlite3_bind_text(stmt, 7, airline_code, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 8, passengers);
    sqlite3_bind_int64(stmt, 9, (sqlite3_int64)max_rows);

    size_t count = 0;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW && count < max_rows) {
        flight_info_t *row = &rows[count];
        row->flight_id = sqlite3_column_int64(stmt, 0);
        copy_column_text(stmt, 1, row->airline_code, sizeof(row->airline_code));
        copy_column_text(stmt, 2, row->airline_name, sizeof(row->airline_name));
        copy_column_text(stmt, 3, row->flight_number, sizeof(row->flight_number));
        copy_column_text(stmt, 4, row->origin, sizeof(row->origin));
        copy_column_text(stmt, 5, row->destination, sizeof(row->destination));
        row->depart_at = sqlite3_column_int64(stmt, 6);
        row->arrive_at = sqlite3_column_int64(stmt, 7);
        row->duration_minutes = (int)((row->arrive_at - row->depart_at) / 60);
        snprintf(row->seat_class, sizeof(row->seat_class), "%s", seat_class);
        row->price = sqlite3_column_int64(stmt, 8);
        copy_column_text(stmt, 9, row->status, sizeof(row->status));
        row->free_seats = sqlite3_column_int(stmt, 10);
        count++;
    }
    status_t status = STATUS_OK;
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        log_info("flight: step SEARCH: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    if (status == STATUS_OK) *row_count = count;
    return status;
}

status_t flight_compare(const char *origin, const char *destination, int64_t day_start, int passengers,
                        const char *seat_class, flight_compare_row_t rows[], size_t max_rows, size_t *row_count) {
    *row_count = 0;
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    // Cùng điều kiện lọc với SEARCH_SQL_BASE, rồi gom theo hãng ở truy vấn ngoài.
    const char *sql =
        "WITH eligible AS ("
            "SELECT airline_code, name, depart_at, arrive_at, price FROM ("
                "SELECT f.id, f.airline_code, a.name, f.depart_at, f.arrive_at, ff.price, "
                       "(SELECT COUNT(*) FROM seats s WHERE s.flight_id = f.id AND s.seat_class = ?1 "
                                                          "AND s.status = 'AVAILABLE') AS free_seats "
                "FROM flights f "
                "JOIN airlines a ON a.code = f.airline_code "
                "JOIN flight_fares ff ON ff.flight_id = f.id AND ff.seat_class = ?1 "
                "WHERE f.origin = ?2 AND f.destination = ?3 "
                  "AND f.depart_at >= ?4 AND f.depart_at < ?5 AND f.depart_at >= ?6 "
                  "AND f.status IN ('SCHEDULED', 'DELAYED')"
            ") WHERE free_seats >= ?7"
        ") "
        "SELECT e.airline_code, e.name, COUNT(*), MIN(e.price), CAST(ROUND(AVG(e.price)) AS INTEGER), "
               "MIN(e.arrive_at - e.depart_at), MIN(e.depart_at) "
        "FROM eligible e GROUP BY e.airline_code, e.name ORDER BY MIN(e.price), e.airline_code LIMIT ?8";

    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("flight: prepare COMPARE: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_text(stmt, 1, seat_class, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, origin, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, destination, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, day_start);
    sqlite3_bind_int64(stmt, 5, day_start + SECONDS_PER_DAY);
    sqlite3_bind_int64(stmt, 6, (sqlite3_int64)time(NULL) + BOOKABLE_LEAD_SECONDS);
    sqlite3_bind_int(stmt, 7, passengers);
    sqlite3_bind_int64(stmt, 8, (sqlite3_int64)max_rows);

    size_t count = 0;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW && count < max_rows) {
        flight_compare_row_t *row = &rows[count];
        copy_column_text(stmt, 0, row->airline_code, sizeof(row->airline_code));
        copy_column_text(stmt, 1, row->airline_name, sizeof(row->airline_name));
        row->flight_count = sqlite3_column_int(stmt, 2);
        row->min_price = sqlite3_column_int64(stmt, 3);
        row->avg_price = sqlite3_column_int64(stmt, 4);
        row->shortest_minutes = (int)(sqlite3_column_int64(stmt, 5) / 60);
        row->earliest_depart_at = sqlite3_column_int64(stmt, 6);
        count++;
    }
    status_t status = STATUS_OK;
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        log_info("flight: step COMPARE: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    if (status == STATUS_OK) *row_count = count;
    return status;
}

status_t flight_seatmap(int64_t flight_id, const char *seat_class, flight_seat_t rows[], size_t max_rows,
                        size_t *row_count) {
    *row_count = 0;
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    sqlite3_stmt *stmt = NULL;
    const char *exists_sql = "SELECT 1 FROM flights WHERE id = ?1";
    int rc = sqlite3_prepare_v2(db, exists_sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("flight: prepare SEATMAP exists: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, flight_id);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) return STATUS_FLIGHT_NOT_FOUND;
    if (rc != SQLITE_ROW) {
        log_info("flight: step SEATMAP exists: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }

    const char *sql = "SELECT seat_no, status = 'AVAILABLE' FROM seats "
                      "WHERE flight_id = ?1 AND seat_class = ?2 ORDER BY id LIMIT ?3";
    stmt = NULL;
    rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("flight: prepare SEATMAP: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_text(stmt, 2, seat_class, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)max_rows);

    size_t count = 0;
    while (count < max_rows && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        copy_column_text(stmt, 0, rows[count].seat_no, sizeof(rows[count].seat_no));
        rows[count].is_free = sqlite3_column_int(stmt, 1) != 0;
        count++;
    }
    status_t status = STATUS_OK;
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        log_info("flight: step SEATMAP: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    if (status == STATUS_OK) *row_count = count;
    return status;
}

status_t flight_get_bookable(sqlite3 *db, int64_t flight_id, flight_brief_t *brief) {
    sqlite3_stmt *stmt = NULL;
    const char *sql = "SELECT origin, destination, depart_at, arrive_at, status FROM flights WHERE id = ?1";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        log_info("flight: prepare get_bookable: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, flight_id);

    status_t status = STATUS_OK;
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        status = STATUS_FLIGHT_NOT_FOUND;
    }
    else if (rc != SQLITE_ROW) {
        log_info("flight: step get_bookable: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    else {
        copy_column_text(stmt, 0, brief->origin, sizeof(brief->origin));
        copy_column_text(stmt, 1, brief->destination, sizeof(brief->destination));
        brief->depart_at = sqlite3_column_int64(stmt, 2);
        brief->arrive_at = sqlite3_column_int64(stmt, 3);
        char flight_status[FLIGHT_STATUS_SIZE];
        copy_column_text(stmt, 4, flight_status, sizeof(flight_status));

        bool is_open = strcmp(flight_status, "SCHEDULED") == 0 || strcmp(flight_status, "DELAYED") == 0;
        if (!is_open || brief->depart_at < (int64_t)time(NULL) + BOOKABLE_LEAD_SECONDS) {
            status = STATUS_FLIGHT_NOT_BOOKABLE;
        }
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t flight_get_fare(sqlite3 *db, int64_t flight_id, const char *seat_class, int64_t *price) {
    sqlite3_stmt *stmt = NULL;
    const char *sql = "SELECT price FROM flight_fares WHERE flight_id = ?1 AND seat_class = ?2";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        log_info("flight: prepare get_fare: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_text(stmt, 2, seat_class, -1, SQLITE_TRANSIENT);

    status_t status = STATUS_OK;
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *price = sqlite3_column_int64(stmt, 0);
    }
    else if (rc == SQLITE_DONE) {
        status = STATUS_NOT_FOUND;
    }
    else {
        log_info("flight: step get_fare: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// Tìm ghế còn trống. requested_seat_no rỗng thì lấy ghế đầu tiên của hạng (theo id).
// Trả STATUS_NOT_FOUND nếu không có ghế nào thỏa.
static status_t find_available_seat(sqlite3 *db, int64_t flight_id, const char *seat_class,
                                    const char *requested_seat_no, int64_t *seat_id, char seat_no[SEAT_NUMBER_SIZE]) {
    sqlite3_stmt *stmt = NULL;
    const char *sql = "SELECT id, seat_no FROM seats "
                      "WHERE flight_id = ?1 AND seat_class = ?2 AND status = 'AVAILABLE' "
                      "AND (?3 = '' OR seat_no = ?3) ORDER BY id LIMIT 1";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        log_info("flight: prepare find_seat: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_text(stmt, 2, seat_class, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, requested_seat_no, -1, SQLITE_TRANSIENT);

    status_t status = STATUS_OK;
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *seat_id = sqlite3_column_int64(stmt, 0);
        copy_column_text(stmt, 1, seat_no, SEAT_NUMBER_SIZE);
    }
    else if (rc == SQLITE_DONE) {
        status = STATUS_NOT_FOUND;
    }
    else {
        log_info("flight: step find_seat: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t flight_hold_seat(sqlite3 *db, int64_t flight_id, const char *seat_class, const char *requested_seat_no,
                          int64_t order_id, int64_t *seat_id, char seat_no[SEAT_NUMBER_SIZE]) {
    status_t status = find_available_seat(db, flight_id, seat_class, requested_seat_no, seat_id, seat_no);
    if (status == STATUS_NOT_FOUND) {
        return requested_seat_no[0] == '\0' ? STATUS_NOT_ENOUGH_SEATS : STATUS_SEAT_UNAVAILABLE;
    }
    if (status != STATUS_OK) return status;

    // Người gọi đang giữ transaction BEGIN IMMEDIATE nên không ai chen vào giữa lúc tìm và lúc giữ;
    // điều kiện status = 'AVAILABLE' ở đây là lớp bảo vệ thứ hai.
    sqlite3_stmt *stmt = NULL;
    const char *sql = "UPDATE seats SET status = 'HELD', hold_order_id = ?1 WHERE id = ?2 AND status = 'AVAILABLE'";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        log_info("flight: prepare hold_seat: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_int64(stmt, 2, *seat_id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("flight: step hold_seat: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return sqlite3_changes(db) == 1 ? STATUS_OK : STATUS_SEAT_UNAVAILABLE;
}

status_t flight_count_free_seats(sqlite3 *db, int64_t flight_id, const char *seat_class, int *count) {
    sqlite3_stmt *stmt = NULL;
    const char *sql = "SELECT COUNT(*) FROM seats WHERE flight_id = ?1 AND seat_class = ?2 AND status = 'AVAILABLE'";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        log_info("flight: prepare count_free_seats: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_text(stmt, 2, seat_class, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    status_t status = STATUS_OK;
    if (rc == SQLITE_ROW) {
        *count = sqlite3_column_int(stmt, 0);
    }
    else {
        log_info("flight: step count_free_seats: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// Chạy một câu UPDATE seats có một tham số là id ghế; trả số dòng bị đổi qua changed.
static status_t update_seat(sqlite3 *db, const char *sql, int64_t seat_id, int *changed) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        log_info("flight: prepare update_seat: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, seat_id);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("flight: step update_seat: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    *changed = sqlite3_changes(db);
    return STATUS_OK;
}

status_t flight_sell_seat(sqlite3 *db, int64_t seat_id) {
    int changed = 0;
    status_t status = update_seat(db, "UPDATE seats SET status = 'SOLD', hold_order_id = NULL "
                                      "WHERE id = ?1 AND status = 'HELD'", seat_id, &changed);
    if (status != STATUS_OK) return status;
    return changed == 1 ? STATUS_OK : STATUS_SEAT_UNAVAILABLE;
}

status_t flight_release_seat(sqlite3 *db, int64_t seat_id) {
    int changed = 0;
    return update_seat(db, "UPDATE seats SET status = 'AVAILABLE', hold_order_id = NULL WHERE id = ?1",
                       seat_id, &changed);
}
