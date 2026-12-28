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
#include "notify.h"
#include "push.h"

// Quy tắc hủy và đổi: docs/business-rules.md mục 4 và 5
#define MIN_LEAD_SECONDS (3 * 3600)               // dưới 3 giờ trước giờ bay: không hủy, không đổi
#define ECONOMY_CANCEL_LEAD_SECONDS (24 * 3600)   // vé phổ thông chỉ được hủy khi còn từ 24 giờ
#define LONG_DELAY_SECONDS (3 * 3600)             // trễ từ 3 giờ trở lên được coi như hãng đổi lịch
#define ECONOMY_REFUND_FEE 500000
#define BUSINESS_REFUND_FEE 300000
#define ECONOMY_CHANGE_FEE 350000
#define BUSINESS_CHANGE_FEE 0
#define TICKET_NUMBER_DIGITS 13
#define TICKET_NUMBER_TRIES 5
#define MAX_PAYMENT_CHAIN 10                      // số vé tối đa đi ngược qua các lần đổi để tìm giao dịch gốc

// Không lộ vé của người khác có thật hay không: không tồn tại và không phải của mình cùng một mã.
static status_t ticket_status_code(status_t status) {
    return status == STATUS_NOT_FOUND ? STATUS_TICKET_NOT_FOUND : status;
}

// ---------- BOOKINGS, UPDATE_CONTACT, TICKET_DETAIL ----------

status_t booking_list(int64_t user_id, booking_summary_t rows[], size_t max_rows, size_t *row_count) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    return booking_repo_list_bookings(db, user_id, (int64_t)time(NULL), rows, max_rows, row_count);
}

static bool is_valid_contact_phone(const char *phone) {
    size_t digits = strlen(phone) - (phone[0] == '+' ? 1 : 0);
    return auth_is_valid_phone(phone) && digits >= MIN_CONTACT_PHONE_DIGITS;
}

status_t booking_update_contact(int64_t user_id, const char *booking_code, const char *contact_email,
                                const char *contact_phone) {
    if (strlen(booking_code) != BOOKING_CODE_SIZE - 1
        || !auth_is_valid_email(contact_email)
        || !is_valid_contact_phone(contact_phone)) {
        return STATUS_INVALID_VALUE;
    }
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    bool updated = false;
    status_t status = booking_repo_update_contact(db, user_id, booking_code, contact_email, contact_phone, &updated);
    if (status != STATUS_OK) return status;
    return updated ? STATUS_OK : STATUS_TICKET_NOT_FOUND;
}

status_t booking_get_ticket(int64_t user_id, const char *ticket_no, ticket_info_t *ticket) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    return ticket_status_code(booking_repo_get_ticket(db, user_id, ticket_no, ticket));
}

status_t booking_list_affected_users(sqlite3 *db, int64_t flight_id, booking_affected_user_t **users,
                                     size_t *user_count, int *ticket_count) {
    return booking_repo_list_affected_users(db, flight_id, users, user_count, ticket_count);
}

// ---------- Quy tắc chung của hủy và đổi ----------

// Đọc vé của user_id. *is_airline_change: sau khi khách đặt, hãng hủy chuyến, đổi lịch hoặc trễ từ 3 giờ
// (business-rules.md mục 5), khi đó không phí, không hạn chót 24 giờ. Không phải vé của người này thì STATUS_TICKET_NOT_FOUND.
static status_t load_ticket(sqlite3 *db, int64_t user_id, const char *ticket_no, ticket_record_t *ticket,
                            bool *is_airline_change) {
    status_t status = booking_repo_get_ticket_record(db, user_id, ticket_no, ticket);
    if (status != STATUS_OK) return ticket_status_code(status);
    return flight_has_major_change(db, ticket->flight_id, ticket->ordered_at, LONG_DELAY_SECONDS, is_airline_change);
}

static bool is_economy(const char *seat_class) {
    return strcmp(seat_class, "ECONOMY") == 0;
}

// Hạng càng cao số càng lớn, dùng để chặn đổi xuống hạng thấp hơn.
static int seat_class_rank(const char *seat_class) {
    return is_economy(seat_class) ? 0 : 1;
}

// Vé đang có một đơn đổi chờ thanh toán thì không được hủy hoặc đổi tiếp, nếu không đơn đổi
// khi trả tiền xong sẽ thay một vé đã không còn hiệu lực.
static status_t check_no_open_change(sqlite3 *db, int64_t ticket_id) {
    bool has_open_change = false;
    status_t status = booking_repo_has_open_change(db, ticket_id, &has_open_change);
    if (status != STATUS_OK) return status;
    return has_open_change ? STATUS_ORDER_STATE_INVALID : STATUS_OK;
}

// Vé ISSUED -> new_status. exchanged_to = 0: không đổi sang vé nào.
static status_t set_ticket_status(sqlite3 *db, int64_t ticket_id, const char *new_status, int64_t exchanged_to,
                                  int64_t now) {
    bool changed = false;
    status_t status = booking_repo_close_ticket(db, ticket_id, new_status, exchanged_to, now, &changed);
    if (status != STATUS_OK) return status;
    // Vé không còn ISSUED giữa lúc đọc và lúc ghi: không thể xảy ra trong transaction ghi, giữ lại làm lớp bảo vệ
    return changed ? STATUS_OK : STATUS_TICKET_STATE_INVALID;
}

// ---------- Hủy vé ----------

// Tính phí hoàn và số tiền hoàn (business-rules.md mục 4.1, 4.2, 5).
static status_t compute_cancel(const ticket_record_t *ticket, bool is_airline_change, int64_t now,
                               cancel_quote_t *quote) {
    if (strcmp(ticket->ticket_status, "ISSUED") != 0) return STATUS_TICKET_STATE_INVALID;
    if (now >= ticket->depart_at) return STATUS_CANCEL_NOT_ALLOWED;

    if (is_airline_change) {
        quote->fee = 0;
    }
    else {
        int64_t remaining = ticket->depart_at - now;
        if (remaining < MIN_LEAD_SECONDS) return STATUS_CANCEL_NOT_ALLOWED;
        if (is_economy(ticket->seat_class) && remaining < ECONOMY_CANCEL_LEAD_SECONDS) return STATUS_CANCEL_NOT_ALLOWED;
        quote->fee = is_economy(ticket->seat_class) ? ECONOMY_REFUND_FEE : BUSINESS_REFUND_FEE;
    }
    quote->refund = ticket->price > quote->fee ? ticket->price - quote->fee : 0;
    return STATUS_OK;
}

// Nằm ở đây vì cần compute_cancel để biết vé nào còn hủy được
status_t booking_list_tickets(int64_t user_id, const char *booking_code, ticket_info_t rows[], size_t max_rows,
                              size_t *row_count) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    status_t status = booking_repo_check_booking_owner(db, user_id, booking_code);
    if (status != STATUS_OK) return ticket_status_code(status);
    status = booking_repo_list_tickets(db, user_id, booking_code, rows, max_rows, row_count);
    if (status != STATUS_OK) return status;

    int64_t now = (int64_t)time(NULL);
    for (size_t i = 0; i < *row_count; i++) {
        ticket_record_t ticket;
        bool is_airline_change = false;
        cancel_quote_t quote;
        rows[i].can_cancel = false;
        if (strcmp(rows[i].status, "ISSUED") != 0) continue;
        status = load_ticket(db, user_id, rows[i].ticket_no, &ticket, &is_airline_change);
        if (status != STATUS_OK) return status;
        rows[i].can_cancel = compute_cancel(&ticket, is_airline_change, now, &quote) == STATUS_OK;
    }
    return STATUS_OK;
}

status_t booking_cancel_quote(int64_t user_id, const char *ticket_no, cancel_quote_t *quote) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    ticket_record_t ticket;
    bool is_airline_change = false;
    status_t status = load_ticket(db, user_id, ticket_no, &ticket, &is_airline_change);
    if (status != STATUS_OK) return status;
    return compute_cancel(&ticket, is_airline_change, (int64_t)time(NULL), quote);
}

// Tìm giao dịch đã thanh toán để ghi yêu cầu hoàn. Vé từ đơn đổi miễn phí không có giao dịch riêng,
// nên đi ngược theo replaces_ticket_id đến vé gốc đã trả tiền.
static status_t find_paid_payment(sqlite3 *db, int64_t order_item_id, int64_t *payment_id) {
    for (int hop = 0; hop < MAX_PAYMENT_CHAIN; hop++) {
        int64_t previous_item_id;
        status_t status = booking_repo_get_item_payment(db, order_item_id, payment_id, &previous_item_id);
        if (status != STATUS_OK) return status;
        if (*payment_id != 0) return STATUS_OK;
        if (previous_item_id == 0) break;
        order_item_id = previous_item_id;
    }
    return STATUS_NOT_FOUND;
}

static status_t cancel_in_transaction(sqlite3 *db, int64_t user_id, const char *ticket_no, cancel_result_t *result) {
    ticket_record_t ticket;
    bool is_airline_change = false;
    status_t status = load_ticket(db, user_id, ticket_no, &ticket, &is_airline_change);
    if (status != STATUS_OK) return status;

    int64_t now = (int64_t)time(NULL);
    cancel_quote_t quote;
    status = compute_cancel(&ticket, is_airline_change, now, &quote);
    if (status != STATUS_OK) return status;
    status = check_no_open_change(db, ticket.ticket_id);
    if (status != STATUS_OK) return status;

    if (quote.refund > 0) {
        int64_t payment_id;
        status = find_paid_payment(db, ticket.order_item_id, &payment_id);
        if (status == STATUS_NOT_FOUND) {
            log_info("booking: vé %s có tiền hoàn nhưng không tìm thấy giao dịch đã thanh toán", ticket_no);
            return STATUS_INTERNAL_ERROR;
        }
        if (status != STATUS_OK) return status;
        status = booking_repo_insert_refund(db, payment_id, ticket.ticket_id, &quote,
                                            is_airline_change ? "AIRLINE_CHANGE" : "USER_CANCEL", now);
        if (status != STATUS_OK) return status;
    }
    // Còn tiền hoàn thì vé chờ VNPAY xác nhận (module payment đổi tiếp trạng thái); hoàn 0 đồng thì xong ngay
    const char *new_status = quote.refund > 0 ? "CANCEL_REQUESTED" : "REFUNDED";
    status = set_ticket_status(db, ticket.ticket_id, new_status, 0, now);
    if (status != STATUS_OK) return status;
    status = flight_release_seat(db, ticket.seat_id);
    if (status != STATUS_OK) return status;

    snprintf(result->new_status, sizeof(result->new_status), "%s", new_status);
    result->refund = quote.refund;
    return STATUS_OK;
}

status_t booking_cancel(int64_t user_id, const char *ticket_no, cancel_result_t *result) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    status_t status = db_begin_write(db);
    if (status != STATUS_OK) return status;
    return db_end_write(db, cancel_in_transaction(db, user_id, ticket_no, result));
}

status_t booking_set_refund_status(sqlite3 *db, int64_t ticket_id, const char *old_status, const char *new_status,
                                   int64_t now) {
    bool changed = false;
    return booking_repo_move_ticket(db, ticket_id, old_status, new_status, now, &changed);
}

// ---------- Đổi vé ----------

// Kiểm tra đổi vé và tính tiền (business-rules.md mục 4.3, 5). Chỉ đọc.
static status_t compute_change(sqlite3 *db, const ticket_record_t *ticket, bool is_airline_change, int64_t now,
                               int64_t new_flight_id, const char *new_seat_class, change_quote_t *quote) {
    if (strcmp(ticket->ticket_status, "ISSUED") != 0) return STATUS_TICKET_STATE_INVALID;

    if (is_airline_change) {
        if (now >= ticket->depart_at) return STATUS_CHANGE_NOT_ALLOWED;
    }
    else if (ticket->depart_at - now < MIN_LEAD_SECONDS) {
        return STATUS_CHANGE_NOT_ALLOWED;
    }

    flight_schedule_t new_flight;
    status_t status = flight_get_bookable(db, new_flight_id, &new_flight);
    if (status != STATUS_OK) return status;
    if (strcmp(new_flight.origin, ticket->origin) != 0 || strcmp(new_flight.destination, ticket->destination) != 0) {
        return STATUS_CHANGE_ROUTE_MISMATCH;
    }
    // Đổi sang đúng chuyến và hạng đang có thì không có gì để đổi
    if (new_flight_id == ticket->flight_id && strcmp(new_seat_class, ticket->seat_class) == 0) {
        return STATUS_INVALID_VALUE;
    }
    if (seat_class_rank(new_seat_class) < seat_class_rank(ticket->seat_class)) return STATUS_CHANGE_CLASS_DOWNGRADE;

    int64_t new_price;
    status = flight_get_fare(db, new_flight_id, new_seat_class, &new_price);
    // Chuyến không bán hạng này thì coi như hết ghế hạng đó
    if (status == STATUS_NOT_FOUND) return STATUS_NOT_ENOUGH_SEATS;
    if (status != STATUS_OK) return status;

    int free_seats = 0;
    status = flight_count_free_seats(db, new_flight_id, new_seat_class, &free_seats);
    if (status != STATUS_OK) return status;
    if (free_seats < 1) return STATUS_NOT_ENOUGH_SEATS;

    bool is_same_class = strcmp(new_seat_class, ticket->seat_class) == 0;
    if (is_airline_change && is_same_class) {
        // Hãng đổi lịch: đổi sang chuyến cùng hạng miễn phí hoàn toàn, không thu chênh lệch
        quote->fee = 0;
        quote->price_difference = 0;
    }
    else {
        quote->fee = is_economy(ticket->seat_class) ? ECONOMY_CHANGE_FEE : BUSINESS_CHANGE_FEE;
        if (is_airline_change) quote->fee = 0;   // nâng hạng sau khi hãng đổi lịch: chỉ trả chênh lệch
        // Giá mới thấp hơn thì không hoàn chênh lệch
        quote->price_difference = new_price > ticket->price ? new_price - ticket->price : 0;
    }
    quote->total = quote->fee + quote->price_difference;
    return STATUS_OK;
}

status_t booking_change_quote(int64_t user_id, const char *ticket_no, int64_t new_flight_id,
                              const char *new_seat_class, change_quote_t *quote) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    ticket_record_t ticket;
    bool is_airline_change = false;
    status_t status = load_ticket(db, user_id, ticket_no, &ticket, &is_airline_change);
    if (status != STATUS_OK) return status;
    return compute_change(db, &ticket, is_airline_change, (int64_t)time(NULL), new_flight_id, new_seat_class, quote);
}

// Giá vé chuyến mới. compute_change đã kiểm tra chuyến có bán hạng này nên ở đây chỉ đọc lại.
static status_t read_new_price(sqlite3 *db, int64_t flight_id, const char *seat_class, int64_t *price) {
    status_t status = flight_get_fare(db, flight_id, seat_class, price);
    return status == STATUS_NOT_FOUND ? STATUS_NOT_ENOUGH_SEATS : status;
}

static status_t change_in_transaction(sqlite3 *db, int64_t user_id, const char *ticket_no, int64_t new_flight_id,
                                      const char *new_seat_class, const char *new_seat_no, change_result_t *result) {
    ticket_record_t ticket;
    bool is_airline_change = false;
    status_t status = load_ticket(db, user_id, ticket_no, &ticket, &is_airline_change);
    if (status != STATUS_OK) return status;

    int64_t now = (int64_t)time(NULL);
    change_quote_t quote;
    status = compute_change(db, &ticket, is_airline_change, now, new_flight_id, new_seat_class, &quote);
    if (status != STATUS_OK) return status;
    status = check_no_open_change(db, ticket.ticket_id);
    if (status != STATUS_OK) return status;

    bool is_free = quote.total == 0;
    if (!is_free) {
        int pending_count = 0;
        status = booking_repo_count_pending_orders(db, user_id, &pending_count);
        if (status != STATUS_OK) return status;
        if (pending_count >= MAX_PENDING_ORDERS) return STATUS_TOO_MANY_PENDING;
    }
    int64_t new_price;
    status = read_new_price(db, new_flight_id, new_seat_class, &new_price);
    if (status != STATUS_OK) return status;

    // Đổi miễn phí thì đơn xong ngay (PAID, không có giao dịch); còn lại giữ ghế như đơn đặt mới
    int64_t hold_expires_at = is_free ? now : now + config_hold_seconds();
    int64_t order_id;
    status = booking_repo_insert_order(db, ticket.booking_id, "CHANGE", is_free ? "PAID" : "HOLD", quote.total,
                                  hold_expires_at, now, &order_id);
    if (status != STATUS_OK) return status;

    int64_t new_seat_id;
    char new_seat_text[SEAT_NUMBER_SIZE];
    status = flight_hold_seat(db, new_flight_id, new_seat_class, new_seat_no, order_id, &new_seat_id, new_seat_text);
    if (status != STATUS_OK) return status;

    int64_t new_item_id;
    status = booking_repo_insert_order_item(db, order_id, ticket.passenger_id, new_flight_id, new_seat_id, new_seat_class,
                                       new_price, quote.fee, ticket.ticket_id, &new_item_id);
    if (status != STATUS_OK) return status;

    result->payment_required = !is_free;
    result->order_id = order_id;
    result->amount = quote.total;
    result->hold_expires_at = hold_expires_at;
    result->new_ticket_no[0] = '\0';
    if (!is_free) return STATUS_OK;

    // Đổi ngay: ghế mới bán, vé mới được cấp, vé cũ thành EXCHANGED và nhả ghế cũ
    status = flight_sell_seat(db, new_seat_id);
    if (status != STATUS_OK) return status;
    int64_t new_ticket_id;
    status = booking_issue_ticket(db, new_item_id, new_seat_id, now, result->new_ticket_no, &new_ticket_id);
    if (status != STATUS_OK) return status;
    status = set_ticket_status(db, ticket.ticket_id, "EXCHANGED", new_ticket_id, now);
    if (status != STATUS_OK) return status;
    return flight_release_seat(db, ticket.seat_id);
}

status_t booking_change(int64_t user_id, const char *ticket_no, int64_t new_flight_id, const char *new_seat_class,
                        const char *new_seat_no, change_result_t *result) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    status_t status = db_begin_write(db);
    if (status != STATUS_OK) return status;
    return db_end_write(db, change_in_transaction(db, user_id, ticket_no, new_flight_id, new_seat_class, new_seat_no,
                                               result));
}

// ---------- Cấp vé ----------

// Số vé 13 chữ số ngẫu nhiên. 10^13 < 2^63 nên lấy 64 bit rồi chia dư; độ lệch không đáng kể.
static status_t make_ticket_number(char ticket_no[TICKET_NUMBER_SIZE]) {
    uint64_t random_value;
    if (RAND_bytes((unsigned char *)&random_value, sizeof(random_value)) != 1) {
        log_info("booking: OpenSSL không sinh được số ngẫu nhiên");
        return STATUS_INTERNAL_ERROR;
    }
    uint64_t limit = 1;
    for (int i = 0; i < TICKET_NUMBER_DIGITS; i++) limit *= 10;
    snprintf(ticket_no, TICKET_NUMBER_SIZE, "%013llu", (unsigned long long)(random_value % limit));
    return STATUS_OK;
}

status_t booking_issue_ticket(sqlite3 *db, int64_t order_item_id, int64_t seat_id, int64_t now,
                              char ticket_no[TICKET_NUMBER_SIZE], int64_t *ticket_id) {
    for (int attempt = 0; attempt < TICKET_NUMBER_TRIES; attempt++) {
        status_t status = make_ticket_number(ticket_no);
        if (status != STATUS_OK) return status;

        bool is_duplicate = false;
        status = booking_repo_insert_ticket(db, ticket_no, order_item_id, seat_id, now, ticket_id, &is_duplicate);
        if (status != STATUS_OK || !is_duplicate) return status;   // trùng số vé thì sinh số khác
    }
    log_info("booking: %d lần liền sinh số vé trùng", TICKET_NUMBER_TRIES);
    return STATUS_INTERNAL_ERROR;
}
