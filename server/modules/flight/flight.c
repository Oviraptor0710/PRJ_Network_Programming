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
