#include <stdio.h>
#include "flight_repo.h"
#include "db.h"

// ---------- SEARCH, COMPARE, SEATMAP ----------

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
          "AND f.status IN ('SCHEDULED', 'DELAYED', 'RESCHEDULED') " \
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

status_t flight_repo_search(sqlite3 *db, const flight_filter_t *filter, flight_sort_t sort, flight_info_t rows[],
                            size_t max_rows, size_t *row_count) {
    *row_count = 0;
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, search_sql(sort), &stmt, "flight: search");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, filter->seat_class, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, filter->origin, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, filter->destination, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, filter->day_start);
    sqlite3_bind_int64(stmt, 5, filter->day_end);
    sqlite3_bind_int64(stmt, 6, filter->min_depart_at);
    sqlite3_bind_text(stmt, 7, filter->airline_code, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 8, filter->passengers);
    sqlite3_bind_int64(stmt, 9, (sqlite3_int64)max_rows);

    size_t count = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW && count < max_rows) {
        flight_info_t *row = &rows[count];
        row->flight_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, row->airline_code, sizeof(row->airline_code));
        db_copy_text(stmt, 2, row->airline_name, sizeof(row->airline_name));
        db_copy_text(stmt, 3, row->flight_number, sizeof(row->flight_number));
        db_copy_text(stmt, 4, row->origin, sizeof(row->origin));
        db_copy_text(stmt, 5, row->destination, sizeof(row->destination));
        row->depart_at = sqlite3_column_int64(stmt, 6);
        row->arrive_at = sqlite3_column_int64(stmt, 7);
        row->duration_minutes = (int)((row->arrive_at - row->depart_at) / 60);
        snprintf(row->seat_class, sizeof(row->seat_class), "%s", filter->seat_class);
        row->price = sqlite3_column_int64(stmt, 8);
        db_copy_text(stmt, 9, row->status, sizeof(row->status));
        row->free_seats = sqlite3_column_int(stmt, 10);
        count++;
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) status = db_step_failed(db, rc, "flight: search");
    sqlite3_finalize(stmt);
    if (status == STATUS_OK) *row_count = count;
    return status;
}

status_t flight_repo_compare(sqlite3 *db, const flight_filter_t *filter, flight_compare_row_t rows[], size_t max_rows,
                             size_t *row_count) {
    *row_count = 0;
    // Cùng điều kiện lọc với SEARCH_SQL_BASE, rồi gom theo hãng ở truy vấn ngoài.
    static const char *const sql =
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
                  "AND f.status IN ('SCHEDULED', 'DELAYED', 'RESCHEDULED')"
            ") WHERE free_seats >= ?7"
        ") "
        "SELECT e.airline_code, e.name, COUNT(*), MIN(e.price), CAST(ROUND(AVG(e.price)) AS INTEGER), "
               "MIN(e.arrive_at - e.depart_at), MIN(e.depart_at) "
        "FROM eligible e GROUP BY e.airline_code, e.name ORDER BY MIN(e.price), e.airline_code LIMIT ?8";

    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, sql, &stmt, "flight: compare");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, filter->seat_class, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, filter->origin, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, filter->destination, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, filter->day_start);
    sqlite3_bind_int64(stmt, 5, filter->day_end);
    sqlite3_bind_int64(stmt, 6, filter->min_depart_at);
    sqlite3_bind_int(stmt, 7, filter->passengers);
    sqlite3_bind_int64(stmt, 8, (sqlite3_int64)max_rows);

    size_t count = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW && count < max_rows) {
        flight_compare_row_t *row = &rows[count];
        db_copy_text(stmt, 0, row->airline_code, sizeof(row->airline_code));
        db_copy_text(stmt, 1, row->airline_name, sizeof(row->airline_name));
        row->flight_count = sqlite3_column_int(stmt, 2);
        row->min_price = sqlite3_column_int64(stmt, 3);
        row->avg_price = sqlite3_column_int64(stmt, 4);
        row->shortest_minutes = (int)(sqlite3_column_int64(stmt, 5) / 60);
        row->earliest_depart_at = sqlite3_column_int64(stmt, 6);
        count++;
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) status = db_step_failed(db, rc, "flight: compare");
    sqlite3_finalize(stmt);
    if (status == STATUS_OK) *row_count = count;
    return status;
}

status_t flight_repo_list_seats(sqlite3 *db, int64_t flight_id, const char *seat_class, flight_seat_t rows[],
                                size_t max_rows, size_t *row_count) {
    *row_count = 0;
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT seat_no, status = 'AVAILABLE' FROM seats "
        "WHERE flight_id = ?1 AND seat_class = ?2 ORDER BY id LIMIT ?3", &stmt, "flight: list_seats");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_text(stmt, 2, seat_class, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)max_rows);

    size_t count = 0;
    int rc = SQLITE_ROW;
    while (count < max_rows && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        db_copy_text(stmt, 0, rows[count].seat_no, sizeof(rows[count].seat_no));
        rows[count].is_free = sqlite3_column_int(stmt, 1) != 0;
        count++;
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) status = db_step_failed(db, rc, "flight: list_seats");
    sqlite3_finalize(stmt);
    if (status == STATUS_OK) *row_count = count;
    return status;
}

// ---------- Một chuyến ----------

status_t flight_repo_get(sqlite3 *db, int64_t flight_id, flight_schedule_t *flight) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT id, flight_no, origin, destination, depart_at, arrive_at, status FROM flights WHERE id = ?1",
        &stmt, "flight: get");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, flight_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        flight->flight_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, flight->flight_number, sizeof(flight->flight_number));
        db_copy_text(stmt, 2, flight->origin, sizeof(flight->origin));
        db_copy_text(stmt, 3, flight->destination, sizeof(flight->destination));
        flight->depart_at = sqlite3_column_int64(stmt, 4);
        flight->arrive_at = sqlite3_column_int64(stmt, 5);
        db_copy_text(stmt, 6, flight->status, sizeof(flight->status));
    }
    else {
        status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "flight: get");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t flight_repo_get_fare(sqlite3 *db, int64_t flight_id, const char *seat_class, int64_t *price) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, "SELECT price FROM flight_fares WHERE flight_id = ?1 AND seat_class = ?2", &stmt,
                                 "flight: get_fare");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_text(stmt, 2, seat_class, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) *price = sqlite3_column_int64(stmt, 0);
    else status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "flight: get_fare");
    sqlite3_finalize(stmt);
    return status;
}

// ---------- Ghế ----------

status_t flight_repo_find_available_seat(sqlite3 *db, int64_t flight_id, const char *seat_class,
                                         const char *requested_seat_no, int64_t *seat_id,
                                         char seat_no[SEAT_NUMBER_SIZE]) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT id, seat_no FROM seats WHERE flight_id = ?1 AND seat_class = ?2 AND status = 'AVAILABLE' "
        "AND (?3 = '' OR seat_no = ?3) ORDER BY id LIMIT 1", &stmt, "flight: find_available_seat");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_text(stmt, 2, seat_class, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, requested_seat_no, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *seat_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, seat_no, SEAT_NUMBER_SIZE);
    }
    else {
        status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "flight: find_available_seat");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t flight_repo_count_available_seats(sqlite3 *db, int64_t flight_id, const char *seat_class, int *count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT COUNT(*) FROM seats WHERE flight_id = ?1 AND seat_class = ?2 AND status = 'AVAILABLE'", &stmt,
        "flight: count_available_seats");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_text(stmt, 2, seat_class, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) *count = sqlite3_column_int(stmt, 0);
    else status = db_step_failed(db, rc, "flight: count_available_seats");
    sqlite3_finalize(stmt);
    return status;
}

status_t flight_repo_hold_seat(sqlite3 *db, int64_t seat_id, int64_t order_id, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE seats SET status = 'HELD', hold_order_id = ?1 WHERE id = ?2 AND status = 'AVAILABLE'", &stmt,
        "flight: hold_seat");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_int64(stmt, 2, seat_id);
    status = db_finish(db, stmt, "flight: hold_seat");
    if (status == STATUS_OK) *changed = sqlite3_changes(db) == 1;
    return status;
}

status_t flight_repo_sell_seat(sqlite3 *db, int64_t seat_id, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE seats SET status = 'SOLD', hold_order_id = NULL WHERE id = ?1 AND status = 'HELD'", &stmt,
        "flight: sell_seat");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, seat_id);
    status = db_finish(db, stmt, "flight: sell_seat");
    if (status == STATUS_OK) *changed = sqlite3_changes(db) == 1;
    return status;
}

status_t flight_repo_release_seat(sqlite3 *db, int64_t seat_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, "UPDATE seats SET status = 'AVAILABLE', hold_order_id = NULL WHERE id = ?1",
                                 &stmt, "flight: release_seat");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, seat_id);
    return db_finish(db, stmt, "flight: release_seat");
}

// ---------- Hãng đổi chuyến ----------

status_t flight_repo_insert_event(sqlite3 *db, int64_t flight_id, const char *kind, int64_t old_depart_at,
                                  int64_t new_depart_at, const char *reason, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO flight_events (flight_id, kind, old_depart_at, new_depart_at, reason, created_at) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6)", &stmt, "flight: insert_event");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_text(stmt, 2, kind, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, old_depart_at);
    if (new_depart_at == 0) sqlite3_bind_null(stmt, 4);
    else sqlite3_bind_int64(stmt, 4, new_depart_at);
    sqlite3_bind_text(stmt, 5, reason, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, now);
    return db_finish(db, stmt, "flight: insert_event");
}

status_t flight_repo_shift(sqlite3 *db, int64_t flight_id, const char *new_status, int64_t delta_seconds) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE flights SET status = ?2, depart_at = depart_at + ?3, arrive_at = arrive_at + ?3 WHERE id = ?1", &stmt,
        "flight: shift");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_text(stmt, 2, new_status, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, delta_seconds);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) return STATUS_OK;
    // UNIQUE (flight_no, depart_at): đã có chuyến cùng số hiệu ở giờ mới
    if (sqlite3_extended_errcode(db) == SQLITE_CONSTRAINT_UNIQUE) return STATUS_INVALID_VALUE;
    return db_step_failed(db, rc, "flight: shift");
}

status_t flight_repo_has_major_change(sqlite3 *db, int64_t flight_id, int64_t since, int64_t min_delay_seconds,
                                      bool *result) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT 1 FROM flights f WHERE f.id = ?1 AND (f.status = 'CANCELLED' "
        "OR EXISTS (SELECT 1 FROM flight_events e WHERE e.flight_id = f.id AND e.created_at >= ?3 "
                   "AND (e.kind = 'RESCHEDULED' "
                        "OR (e.kind = 'DELAYED' AND e.new_depart_at - e.old_depart_at >= ?2))))", &stmt,
        "flight: has_major_change");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_int64(stmt, 2, min_delay_seconds);
    sqlite3_bind_int64(stmt, 3, since);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW || rc == SQLITE_DONE) *result = rc == SQLITE_ROW;
    else status = db_step_failed(db, rc, "flight: has_major_change");
    sqlite3_finalize(stmt);
    return status;
}
