#include <stdio.h>
#include <string.h>
#include <time.h>
#include <openssl/rand.h>
#include "booking.h"
#include "booking_internal.h"
#include "booking_repo.h"
#include "auth.h"
#include "config.h"
#include "db.h"
#include "flight.h"
#include "log.h"

#define BOOKING_CODE_LEN 6
#define BOOKING_CODE_TRIES 5
// 32 ký tự, bỏ I, O, 0, 1 cho dễ đọc; đúng 32 nên lấy 5 bit của một byte ngẫu nhiên là đều
#define BOOKING_CODE_ALPHABET "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"
#define MAX_LEGS 2                    // chiều đi và chiều về

// ---------- Kiểm tra giá trị ----------

static bool is_valid_seat_class(const char *seat_class) {
    return strcmp(seat_class, "ECONOMY") == 0 || strcmp(seat_class, "BUSINESS") == 0;
}

// Ngày có thật, từ năm 1900 đến hôm nay
static bool is_valid_birth_date(const char *text) {
    int64_t day_start;
    if (!flight_parse_date(text, &day_start)) return false;
    return strcmp(text, "1900-01-01") >= 0 && day_start <= (int64_t)time(NULL);
}

// Số liên hệ: đúng dạng số điện thoại của tài khoản nhưng không được bỏ trống
static bool is_valid_contact_phone(const char *phone) {
    size_t digits = strlen(phone) - (phone[0] == '+' ? 1 : 0);
    return auth_is_valid_phone(phone) && digits >= MIN_CONTACT_PHONE_DIGITS;
}

static bool is_valid_passenger(const passenger_input_t *passenger, bool has_return) {
    if (strcmp(passenger->title, "MR") != 0 && strcmp(passenger->title, "MS") != 0) return false;
    if (passenger->full_name[0] == '\0' || strlen(passenger->full_name) >= FULL_NAME_SIZE) return false;
    // Số giấy tờ (CCCD hoặc hộ chiếu) bắt buộc; không kiểm tra định dạng
    if (passenger->identity_number[0] == '\0' || strlen(passenger->identity_number) >= IDENTITY_NUMBER_SIZE) return false;
    if (strlen(passenger->seat_out) >= SEAT_NUMBER_SIZE || strlen(passenger->seat_return) >= SEAT_NUMBER_SIZE) return false;
    if (!is_valid_birth_date(passenger->birth_date)) return false;
    // Không có chuyến về mà vẫn chọn ghế chiều về là sai
    if (!has_return && passenger->seat_return[0] != '\0') return false;
    return true;
}

static bool is_valid_request(const booking_request_t *request) {
    bool has_return = request->flight_return != 0;
    if (!is_valid_seat_class(request->seat_class)) return false;
    if (!auth_is_valid_email(request->contact_email) || !is_valid_contact_phone(request->contact_phone)) return false;
    if (request->flight_out <= 0 || request->flight_return < 0 || request->flight_return == request->flight_out) return false;
    if (request->passenger_count < 1 || request->passenger_count > MAX_PASSENGERS) return false;
    for (size_t i = 0; i < request->passenger_count; i++) {
        if (!is_valid_passenger(&request->passengers[i], has_return)) return false;
    }
    return true;
}

// ---------- Tạo đặt chỗ ----------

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

// Thêm đặt chỗ với mã ngẫu nhiên; trùng mã thì sinh mã khác, tối đa BOOKING_CODE_TRIES lần.
static status_t insert_booking(sqlite3 *db, int64_t user_id, const booking_request_t *request, int64_t now,
                               char code[BOOKING_CODE_SIZE], int64_t *booking_id) {
    const char *trip_type = request->flight_return != 0 ? "ROUND_TRIP" : "ONE_WAY";
    for (int attempt = 0; attempt < BOOKING_CODE_TRIES; attempt++) {
        status_t status = make_booking_code(code);
        if (status != STATUS_OK) return status;
        bool is_duplicate = false;
        status = booking_repo_insert_booking(db, user_id, code, trip_type, request->contact_email, request->contact_phone, now,
                                             booking_id, &is_duplicate);
        if (status != STATUS_OK || !is_duplicate) return status;
    }
    log_info("booking: %d lần liền sinh mã đặt chỗ trùng", BOOKING_CODE_TRIES);
    return STATUS_INTERNAL_ERROR;
}


// Kiểm tra các chuyến và lấy giá từng chặng. Chặng về phải đi ngược tuyến và cất cánh sau khi chặng đi hạ cánh.
static status_t load_legs(sqlite3 *db, const booking_request_t *request, int64_t flight_ids[MAX_LEGS],
                          int64_t prices[MAX_LEGS], size_t *leg_count) {
    flight_ids[0] = request->flight_out;
    flight_ids[1] = request->flight_return;
    *leg_count = request->flight_return != 0 ? 2 : 1;

    flight_schedule_t briefs[MAX_LEGS];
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
    status_t status = booking_repo_count_pending_orders(db, user_id, &pending_count);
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
        status = booking_repo_insert_passenger(db, booking_id, &request->passengers[p], &passenger_ids[p]);
        if (status != STATUS_OK) return status;
    }
    status = booking_repo_insert_order(db, booking_id, "BOOKING", "HOLD", total_amount, hold_expires_at, now, &order_id);
    if (status != STATUS_OK) return status;

    result->item_count = 0;
    int64_t seat_ids[MAX_PASSENGERS];
    char seat_numbers[MAX_PASSENGERS][SEAT_NUMBER_SIZE];
    // Mỗi khách có các dòng của mọi chặng liền nhau (docs/protocol.md mục 10), nên điền theo chỉ số khách trước
    for (size_t leg = 0; leg < leg_count; leg++) {
        status = hold_leg_seats(db, request, leg, order_id, seat_ids, seat_numbers);
        if (status != STATUS_OK) return status;

        for (size_t p = 0; p < request->passenger_count; p++) {
            status = booking_repo_insert_order_item(db, order_id, passenger_ids[p], flight_ids[leg], seat_ids[p],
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

    // Transaction ghi: hai khách tranh một ghế sẽ chạy lần lượt, không giữ trùng.
    // Lỗi thì hủy mọi thứ đã ghi, kể cả ghế đã giữ dở dang
    status_t status = db_begin_write(db);
    if (status != STATUS_OK) return status;
    return db_end_write(db, create_in_transaction(db, user_id, request, result));
}
