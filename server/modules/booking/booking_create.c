#include <stdio.h>
#include <string.h>
#include <time.h>
#include <openssl/rand.h>
#include "booking.h"
#include "booking_internal.h"
#include "auth.h"
#include "config.h"
#include "db.h"
#include "flight.h"
#include "log.h"

#define MAX_PENDING_ORDERS 2          // docs/business-rules.md mục 3.2
#define BOOKING_CODE_LEN 6
#define BOOKING_CODE_TRIES 5
// 32 ký tự, bỏ I, O, 0, 1 cho dễ đọc; đúng 32 nên lấy 5 bit của một byte ngẫu nhiên là đều
#define BOOKING_CODE_ALPHABET "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"
#define MAX_LEGS 2                    // chiều đi và chiều về

// ---------- Kiểm tra giá trị ----------

static bool is_valid_seat_class(const char *seat_class) {
    return strcmp(seat_class, "ECONOMY") == 0 || strcmp(seat_class, "BUSINESS") == 0;
}

static bool is_valid_passenger(const passenger_input_t *passenger, bool has_return) {
    if (passenger->full_name[0] == '\0' || strlen(passenger->full_name) >= FULL_NAME_SIZE) return false;
    // Số giấy tờ (CCCD hoặc hộ chiếu) bắt buộc; không kiểm tra định dạng
    if (passenger->identity_number[0] == '\0' || strlen(passenger->identity_number) >= IDENTITY_NUMBER_SIZE) return false;
    if (strlen(passenger->seat_out) >= SEAT_NUMBER_SIZE || strlen(passenger->seat_return) >= SEAT_NUMBER_SIZE) return false;

    if (passenger->birth_date[0] != '\0') {
        int64_t ignored;
        if (!flight_parse_date(passenger->birth_date, &ignored)) return false;
    }
    // Không có chuyến về mà vẫn chọn ghế chiều về là sai
    if (!has_return && passenger->seat_return[0] != '\0') return false;
    return true;
}

static bool is_valid_request(const booking_request_t *request) {
    bool has_return = request->flight_return != 0;
    if (!is_valid_seat_class(request->seat_class)) return false;
    if (!auth_is_valid_email(request->contact_email)) return false;
    if (request->flight_out <= 0 || request->flight_return < 0 || request->flight_return == request->flight_out) return false;
    if (request->passenger_count < 1 || request->passenger_count > MAX_PASSENGERS) return false;
    for (size_t i = 0; i < request->passenger_count; i++) {
        if (!is_valid_passenger(&request->passengers[i], has_return)) return false;
    }
    return true;
}

// ---------- SQL của bảng booking sở hữu: bookings, passengers, orders, order_items ----------

status_t booking_prepare(sqlite3 *db, const char *sql, sqlite3_stmt **stmt) {
    if (sqlite3_prepare_v2(db, sql, -1, stmt, NULL) != SQLITE_OK) {
        log_info("booking: prepare: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    return STATUS_OK;
}

// Chạy một câu INSERT/UPDATE đã bind xong rồi finalize
status_t booking_finish(sqlite3 *db, sqlite3_stmt *stmt) {
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) return STATUS_OK;
    log_info("booking: step: %s", sqlite3_errmsg(db));
    return db_status_from_sqlite(rc);
}

status_t booking_count_pending_orders(sqlite3 *db, int64_t user_id, int *count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "SELECT COUNT(*) FROM orders o JOIN bookings b ON b.id = o.booking_id "
        "WHERE b.user_id = ?1 AND o.status IN ('HOLD', 'PENDING_PAYMENT', 'VERIFYING')", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, user_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *count = sqlite3_column_int(stmt, 0);
    }
    else {
        log_info("booking: step count_pending: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

static status_t make_booking_code(char code[BOOKING_CODE_SIZE]) {
    unsigned char bytes[BOOKING_CODE_LEN];
    if (RAND_bytes(bytes, sizeof(bytes)) != 1) {
        log_info("booking: OpenSSL không sinh được số ngẫu nhiên");
        return STATUS_INTERNAL_ERROR;
    }
    for (size_t i = 0; i < BOOKING_CODE_LEN; i++) {
        code[i] = BOOKING_CODE_ALPHABET[bytes[i] & 31];
    }
    code[BOOKING_CODE_LEN] = '\0';
    return STATUS_OK;
}

// Thêm đặt chỗ với mã ngẫu nhiên; trùng mã (UNIQUE) thì sinh mã khác, tối đa BOOKING_CODE_TRIES lần.
// Câu INSERT lỗi không hủy transaction của SQLite nên thử lại trong cùng transaction được.
static status_t insert_booking(sqlite3 *db, int64_t user_id, const booking_request_t *request, int64_t now,
                               char code[BOOKING_CODE_SIZE], int64_t *booking_id) {
    for (int attempt = 0; attempt < BOOKING_CODE_TRIES; attempt++) {
        status_t status = make_booking_code(code);
        if (status != STATUS_OK) return status;

        sqlite3_stmt *stmt = NULL;
        status = booking_prepare(db,
            "INSERT INTO bookings (code, user_id, trip_type, contact_email, created_at) VALUES (?1, ?2, ?3, ?4, ?5)", &stmt);
        if (status != STATUS_OK) return status;
        sqlite3_bind_text(stmt, 1, code, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, user_id);
        sqlite3_bind_text(stmt, 3, request->flight_return != 0 ? "ROUND_TRIP" : "ONE_WAY", -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 4, request->contact_email, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 5, now);

        int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        if (rc == SQLITE_DONE) {
            *booking_id = sqlite3_last_insert_rowid(db);
            return STATUS_OK;
        }
        if (sqlite3_extended_errcode(db) != SQLITE_CONSTRAINT_UNIQUE) {
            log_info("booking: step INSERT bookings: %s", sqlite3_errmsg(db));
            return db_status_from_sqlite(rc);
        }
    }
    log_info("booking: %d lần liền sinh mã đặt chỗ trùng", BOOKING_CODE_TRIES);
    return STATUS_INTERNAL_ERROR;
}

static status_t insert_passenger(sqlite3 *db, int64_t booking_id, const passenger_input_t *passenger, int64_t *passenger_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "INSERT INTO passengers (booking_id, full_name, birth_date, id_number) VALUES (?1, ?2, ?3, ?4)", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, booking_id);
    sqlite3_bind_text(stmt, 2, passenger->full_name, -1, SQLITE_TRANSIENT);
    // Trường tùy chọn để trống thì lưu NULL
    if (passenger->birth_date[0] == '\0') {
        sqlite3_bind_null(stmt, 3);
    }
    else {
        sqlite3_bind_text(stmt, 3, passenger->birth_date, -1, SQLITE_TRANSIENT);
    }
    if (passenger->identity_number[0] == '\0') {
        sqlite3_bind_null(stmt, 4);
    }
    else {
        sqlite3_bind_text(stmt, 4, passenger->identity_number, -1, SQLITE_TRANSIENT);
    }
    status = booking_finish(db, stmt);
    if (status == STATUS_OK) *passenger_id = sqlite3_last_insert_rowid(db);
    return status;
}

status_t booking_insert_order(sqlite3 *db, int64_t booking_id, const char *kind, const char *order_status,
                              int64_t amount, int64_t hold_expires_at, int64_t now, int64_t *order_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "INSERT INTO orders (booking_id, kind, status, amount, hold_expires_at, created_at, updated_at) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?6)", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, booking_id);
    sqlite3_bind_text(stmt, 2, kind, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, order_status, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 4, amount);
    sqlite3_bind_int64(stmt, 5, hold_expires_at);
    sqlite3_bind_int64(stmt, 6, now);
    status = booking_finish(db, stmt);
    if (status == STATUS_OK) *order_id = sqlite3_last_insert_rowid(db);
    return status;
}

status_t booking_insert_order_item(sqlite3 *db, int64_t order_id, int64_t passenger_id, int64_t flight_id,
                                   int64_t seat_id, const char *seat_class, int64_t price, int64_t change_fee,
                                   int64_t replaces_ticket_id, int64_t *order_item_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "INSERT INTO order_items (order_id, passenger_id, flight_id, seat_id, seat_class, fare_price, change_fee, "
        "replaces_ticket_id) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8)", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_int64(stmt, 2, passenger_id);
    sqlite3_bind_int64(stmt, 3, flight_id);
    sqlite3_bind_int64(stmt, 4, seat_id);
    sqlite3_bind_text(stmt, 5, seat_class, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, price);
    sqlite3_bind_int64(stmt, 7, change_fee);
    if (replaces_ticket_id == 0) {
        sqlite3_bind_null(stmt, 8);
    }
    else {
        sqlite3_bind_int64(stmt, 8, replaces_ticket_id);
    }
    status = booking_finish(db, stmt);
    if (status == STATUS_OK && order_item_id != NULL) *order_item_id = sqlite3_last_insert_rowid(db);
    return status;
}

// ---------- Tạo đặt chỗ ----------

// Kiểm tra các chuyến và lấy giá từng chặng. Chặng về phải đi ngược tuyến và cất cánh sau khi chặng đi hạ cánh.
static status_t load_legs(sqlite3 *db, const booking_request_t *request, int64_t flight_ids[MAX_LEGS],
                          int64_t prices[MAX_LEGS], size_t *leg_count) {
    flight_ids[0] = request->flight_out;
    flight_ids[1] = request->flight_return;
    *leg_count = request->flight_return != 0 ? 2 : 1;

    flight_brief_t briefs[MAX_LEGS];
    for (size_t leg = 0; leg < *leg_count; leg++) {
        status_t status = flight_get_bookable(db, flight_ids[leg], &briefs[leg]);
        if (status != STATUS_OK) return status;

        status = flight_get_fare(db, flight_ids[leg], request->seat_class, &prices[leg]);
        // Chuyến không bán hạng này thì coi như hết ghế hạng đó
        if (status == STATUS_NOT_FOUND) return STATUS_NOT_ENOUGH_SEATS;
        if (status != STATUS_OK) return status;
    }
    if (*leg_count == 2) {
        bool is_reverse_route = strcmp(briefs[1].origin, briefs[0].destination) == 0
                             && strcmp(briefs[1].destination, briefs[0].origin) == 0;
        if (!is_reverse_route || briefs[1].depart_at <= briefs[0].arrive_at) return STATUS_INVALID_VALUE;
    }
    return STATUS_OK;
}

// Giữ ghế cho mọi hành khách trên một chặng. Ghế khách tự chọn được giữ trước, rồi mới tới ghế tự động,
// để ghế tự động không lấy mất ghế một khách khác đã chọn.
static status_t hold_leg_seats(sqlite3 *db, const booking_request_t *request, size_t leg, int64_t order_id,
                               int64_t seat_ids[MAX_PASSENGERS], char seat_numbers[MAX_PASSENGERS][SEAT_NUMBER_SIZE]) {
    int64_t flight_id = leg == 0 ? request->flight_out : request->flight_return;
    for (int pass = 0; pass < 2; pass++) {
        for (size_t p = 0; p < request->passenger_count; p++) {
            const char *wanted = leg == 0 ? request->passengers[p].seat_out : request->passengers[p].seat_return;
            bool is_chosen_seat = wanted[0] != '\0';
            if (is_chosen_seat != (pass == 0)) continue;

            status_t status = flight_hold_seat(db, flight_id, request->seat_class, wanted, order_id,
                                               &seat_ids[p], seat_numbers[p]);
            if (status != STATUS_OK) return status;
        }
    }
    return STATUS_OK;
}

// Phần việc trong transaction. Lỗi ở đâu cũng trả về, người gọi ROLLBACK.
static status_t create_in_transaction(sqlite3 *db, int64_t user_id, const booking_request_t *request,
                                      booking_result_t *result) {
    int pending_count = 0;
    status_t status = booking_count_pending_orders(db, user_id, &pending_count);
    if (status != STATUS_OK) return status;
    if (pending_count >= MAX_PENDING_ORDERS) return STATUS_TOO_MANY_PENDING;

    int64_t flight_ids[MAX_LEGS], prices[MAX_LEGS];
    size_t leg_count;
    status = load_legs(db, request, flight_ids, prices, &leg_count);
    if (status != STATUS_OK) return status;

    int64_t total_amount = 0;
    for (size_t leg = 0; leg < leg_count; leg++) {
        total_amount += prices[leg] * (int64_t)request->passenger_count;
    }

    int64_t now = (int64_t)time(NULL);
    int64_t hold_expires_at = now + config_hold_seconds();
    int64_t booking_id, order_id;
    status = insert_booking(db, user_id, request, now, result->code, &booking_id);
    if (status != STATUS_OK) return status;

    int64_t passenger_ids[MAX_PASSENGERS];
    for (size_t p = 0; p < request->passenger_count; p++) {
        status = insert_passenger(db, booking_id, &request->passengers[p], &passenger_ids[p]);
        if (status != STATUS_OK) return status;
    }
    status = booking_insert_order(db, booking_id, "BOOKING", "HOLD", total_amount, hold_expires_at, now, &order_id);
    if (status != STATUS_OK) return status;

    result->item_count = 0;
    int64_t seat_ids[MAX_PASSENGERS];
    char seat_numbers[MAX_PASSENGERS][SEAT_NUMBER_SIZE];
    // Mỗi khách có các dòng của mọi chặng liền nhau (docs/protocol.md mục 10), nên điền theo chỉ số khách trước
    for (size_t leg = 0; leg < leg_count; leg++) {
        status = hold_leg_seats(db, request, leg, order_id, seat_ids, seat_numbers);
        if (status != STATUS_OK) return status;

        for (size_t p = 0; p < request->passenger_count; p++) {
            status = booking_insert_order_item(db, order_id, passenger_ids[p], flight_ids[leg], seat_ids[p],
                                               request->seat_class, prices[leg], 0, 0, NULL);
            if (status != STATUS_OK) return status;

            booking_item_t *item = &result->items[p * leg_count + leg];
            item->passenger_number = p + 1;
            item->is_return = leg == 1;
            item->flight_id = flight_ids[leg];
            snprintf(item->seat_no, sizeof(item->seat_no), "%s", seat_numbers[p]);
            item->price = prices[leg];
        }
    }
    result->item_count = request->passenger_count * leg_count;
    result->order_id = order_id;
    result->total_amount = total_amount;
    result->hold_expires_at = hold_expires_at;
    return STATUS_OK;
}

status_t booking_create(int64_t user_id, const booking_request_t *request, booking_result_t *result) {
    if (!is_valid_request(request)) return STATUS_INVALID_VALUE;

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    // BEGIN IMMEDIATE lấy khóa ghi ngay: hai khách tranh một ghế sẽ chạy lần lượt, không giữ trùng
    int rc = sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        log_info("booking: BEGIN IMMEDIATE: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    status_t status = create_in_transaction(db, user_id, request, result);
    if (status == STATUS_OK) {
        rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
        if (rc != SQLITE_OK) {
            log_info("booking: COMMIT: %s", sqlite3_errmsg(db));
            status = db_status_from_sqlite(rc);
        }
    }
    if (status != STATUS_OK) {
        // Hủy mọi thứ đã ghi, kể cả ghế đã giữ dở dang
        sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    }
    return status;
}
