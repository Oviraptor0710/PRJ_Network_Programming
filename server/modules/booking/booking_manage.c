#include <stdio.h>
#include <string.h>
#include <time.h>
#include <openssl/rand.h>
#include "booking.h"
#include "booking_internal.h"
#include "config.h"
#include "db.h"
#include "flight.h"
#include "log.h"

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

// ---------- Đọc cột ----------

// Chép cột văn bản vào buffer; cột NULL thành chuỗi rỗng.
static void copy_text(sqlite3_stmt *stmt, int column, char *out, size_t out_size) {
    const unsigned char *text = sqlite3_column_text(stmt, column);
    snprintf(out, out_size, "%s", text == NULL ? "" : (const char *)text);
}

static status_t step_failed(sqlite3 *db, const char *what, int result_code) {
    log_info("booking: step %s: %s", what, sqlite3_errmsg(db));
    return db_status_from_sqlite(result_code);
}

// ---------- Transaction ----------

// BEGIN IMMEDIATE lấy khóa ghi ngay, nên hai yêu cầu cùng hủy hoặc cùng đổi một vé chạy lần lượt.
static status_t begin_write(sqlite3 *db) {
    int rc = sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        log_info("booking: BEGIN IMMEDIATE: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}

// status == STATUS_OK thì COMMIT, ngược lại hoặc COMMIT lỗi thì ROLLBACK. Trả về status cuối cùng.
static status_t end_write(sqlite3 *db, status_t status) {
    if (status == STATUS_OK) {
        int rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
        if (rc != SQLITE_OK) {
            log_info("booking: COMMIT: %s", sqlite3_errmsg(db));
            status = db_status_from_sqlite(rc);
        }
    }
    if (status != STATUS_OK) {
        sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    }
    return status;
}

// ---------- BOOKINGS ----------

status_t booking_list(int64_t user_id, booking_summary_t rows[], size_t max_rows, size_t *row_count) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    // Chặng đầu là chuyến có giờ đi sớm nhất trong đơn đặt mới (đơn đổi vé không tính).
    // Trạng thái đơn gần nhất là đơn có id lớn nhất của đặt chỗ.
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "SELECT b.code, b.trip_type, b.created_at, f.origin, f.destination, f.depart_at, "
               "(SELECT o2.status FROM orders o2 WHERE o2.booking_id = b.id ORDER BY o2.id DESC LIMIT 1) "
        "FROM bookings b "
        "LEFT JOIN flights f ON f.id = (SELECT oi.flight_id FROM order_items oi "
                                       "JOIN orders o ON o.id = oi.order_id "
                                       "JOIN flights f2 ON f2.id = oi.flight_id "
                                       "WHERE o.booking_id = b.id AND o.kind = 'BOOKING' "
                                       "ORDER BY f2.depart_at LIMIT 1) "
        "WHERE b.user_id = ?1 ORDER BY b.created_at DESC, b.id DESC LIMIT ?2", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, user_id);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)max_rows);

    size_t count = 0;
    int rc = SQLITE_ROW;
    while (count < max_rows && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        booking_summary_t *row = &rows[count];
        copy_text(stmt, 0, row->code, sizeof(row->code));
        copy_text(stmt, 1, row->trip_type, sizeof(row->trip_type));
        row->created_at = sqlite3_column_int64(stmt, 2);
        copy_text(stmt, 3, row->origin, sizeof(row->origin));
        copy_text(stmt, 4, row->destination, sizeof(row->destination));
        row->depart_at = sqlite3_column_int64(stmt, 5);
        copy_text(stmt, 6, row->latest_order_status, sizeof(row->latest_order_status));
        count++;
    }
    // Còn chỗ trong rows mà vòng lặp vẫn dừng nghĩa là sqlite3_step trả khác ROW: DONE là hết dòng, còn lại là lỗi
    status = STATUS_OK;
    if (count < max_rows && rc != SQLITE_DONE) status = step_failed(db, "BOOKINGS", rc);
    sqlite3_finalize(stmt);
    if (status == STATUS_OK) *row_count = count;
    return status;
}

// ---------- TICKETS, TICKET ----------

// Phần FROM chung của mọi truy vấn lấy thông tin vé; cột SELECT và thứ tự cột xem read_ticket_row.
#define TICKET_SELECT_SQL \
    "SELECT t.ticket_no, b.code, p.full_name, p.id_number, a.name, f.flight_no, f.origin, f.destination, " \
           "f.depart_at, f.arrive_at, s.seat_no, oi.seat_class, oi.fare_price, t.status, t.issued_at " \
    "FROM tickets t " \
    "JOIN order_items oi ON oi.id = t.order_item_id " \
    "JOIN orders o ON o.id = oi.order_id " \
    "JOIN bookings b ON b.id = o.booking_id " \
    "JOIN passengers p ON p.id = oi.passenger_id " \
    "JOIN flights f ON f.id = oi.flight_id " \
    "JOIN airlines a ON a.code = f.airline_code " \
    "JOIN seats s ON s.id = t.seat_id "

static void read_ticket_row(sqlite3_stmt *stmt, ticket_info_t *ticket) {
    copy_text(stmt, 0, ticket->ticket_no, sizeof(ticket->ticket_no));
    copy_text(stmt, 1, ticket->booking_code, sizeof(ticket->booking_code));
    copy_text(stmt, 2, ticket->full_name, sizeof(ticket->full_name));
    copy_text(stmt, 3, ticket->identity_number, sizeof(ticket->identity_number));
    copy_text(stmt, 4, ticket->airline_name, sizeof(ticket->airline_name));
    copy_text(stmt, 5, ticket->flight_number, sizeof(ticket->flight_number));
    copy_text(stmt, 6, ticket->origin, sizeof(ticket->origin));
    copy_text(stmt, 7, ticket->destination, sizeof(ticket->destination));
    ticket->depart_at = sqlite3_column_int64(stmt, 8);
    ticket->arrive_at = sqlite3_column_int64(stmt, 9);
    copy_text(stmt, 10, ticket->seat_no, sizeof(ticket->seat_no));
    copy_text(stmt, 11, ticket->seat_class, sizeof(ticket->seat_class));
    ticket->price = sqlite3_column_int64(stmt, 12);
    copy_text(stmt, 13, ticket->status, sizeof(ticket->status));
    ticket->issued_at = sqlite3_column_int64(stmt, 14);
}

// Đặt chỗ có tồn tại và thuộc người dùng này không.
static status_t check_booking_owner(sqlite3 *db, int64_t user_id, const char *booking_code) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db, "SELECT 1 FROM bookings WHERE code = ?1 AND user_id = ?2", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, booking_code, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        status = STATUS_OK;
    }
    else if (rc == SQLITE_DONE) {
        status = STATUS_TICKET_NOT_FOUND;
    }
    else {
        status = step_failed(db, "check_booking_owner", rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t booking_list_tickets(int64_t user_id, const char *booking_code, ticket_info_t rows[], size_t max_rows,
                              size_t *row_count) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    status_t status = check_booking_owner(db, user_id, booking_code);
    if (status != STATUS_OK) return status;

    sqlite3_stmt *stmt = NULL;
    status = booking_prepare(db, TICKET_SELECT_SQL "WHERE b.code = ?1 AND b.user_id = ?2 "
                                 "ORDER BY p.id, f.depart_at, t.id LIMIT ?3", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, booking_code, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)max_rows);

    size_t count = 0;
    int rc = SQLITE_ROW;
    while (count < max_rows && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        read_ticket_row(stmt, &rows[count]);
        count++;
    }
    status = STATUS_OK;
    if (count < max_rows && rc != SQLITE_DONE) status = step_failed(db, "TICKETS", rc);
    sqlite3_finalize(stmt);
    if (status == STATUS_OK) *row_count = count;
    return status;
}

status_t booking_get_ticket(int64_t user_id, const char *ticket_no, ticket_info_t *ticket) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db, TICKET_SELECT_SQL "WHERE t.ticket_no = ?1 AND b.user_id = ?2", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, ticket_no, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        read_ticket_row(stmt, ticket);
        status = STATUS_OK;
    }
    else if (rc == SQLITE_DONE) {
        status = STATUS_TICKET_NOT_FOUND;
    }
    else {
        status = step_failed(db, "TICKET", rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// ---------- Ngữ cảnh của một vé, dùng cho hủy và đổi ----------

typedef struct {
    int64_t ticket_id;
    int64_t order_item_id;
    int64_t seat_id;
    int64_t passenger_id;
    int64_t booking_id;
    int64_t flight_id;
    char ticket_status[TICKET_STATUS_SIZE];
    char seat_class[SEAT_CLASS_SIZE];
    int64_t price;
    int64_t depart_at;
    char origin[AIRPORT_CODE_SIZE];
    char destination[AIRPORT_CODE_SIZE];
    bool is_airline_change;   // hãng hủy chuyến, đổi lịch hoặc trễ từ 3 giờ: không phí, không hạn chót 24 giờ
} ticket_context_t;

// Chuyến bị hãng hủy, đổi lịch, hoặc trễ từ 3 giờ trở lên (business-rules.md mục 5).
static status_t is_airline_change(sqlite3 *db, int64_t flight_id, bool *result) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "SELECT 1 FROM flights f WHERE f.id = ?1 AND (f.status IN ('CANCELLED', 'RESCHEDULED') "
        "OR EXISTS (SELECT 1 FROM flight_events e WHERE e.flight_id = f.id "
                   "AND (e.kind IN ('RESCHEDULED', 'CANCELLED') "
                        "OR (e.kind = 'DELAYED' AND e.new_depart_at - e.old_depart_at >= ?2))))", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, flight_id);
    sqlite3_bind_int64(stmt, 2, LONG_DELAY_SECONDS);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW || rc == SQLITE_DONE) {
        *result = rc == SQLITE_ROW;
    }
    else {
        status = step_failed(db, "is_airline_change", rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// Đọc vé theo số vé và người sở hữu. Không phải của người này thì STATUS_TICKET_NOT_FOUND.
static status_t load_ticket_context(sqlite3 *db, int64_t user_id, const char *ticket_no, ticket_context_t *context) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "SELECT t.id, t.order_item_id, t.seat_id, oi.passenger_id, b.id, oi.flight_id, t.status, oi.seat_class, "
               "oi.fare_price, f.depart_at, f.origin, f.destination "
        "FROM tickets t "
        "JOIN order_items oi ON oi.id = t.order_item_id "
        "JOIN orders o ON o.id = oi.order_id "
        "JOIN bookings b ON b.id = o.booking_id "
        "JOIN flights f ON f.id = oi.flight_id "
        "WHERE t.ticket_no = ?1 AND b.user_id = ?2", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, ticket_no, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        context->ticket_id = sqlite3_column_int64(stmt, 0);
        context->order_item_id = sqlite3_column_int64(stmt, 1);
        context->seat_id = sqlite3_column_int64(stmt, 2);
        context->passenger_id = sqlite3_column_int64(stmt, 3);
        context->booking_id = sqlite3_column_int64(stmt, 4);
        context->flight_id = sqlite3_column_int64(stmt, 5);
        copy_text(stmt, 6, context->ticket_status, sizeof(context->ticket_status));
        copy_text(stmt, 7, context->seat_class, sizeof(context->seat_class));
        context->price = sqlite3_column_int64(stmt, 8);
        context->depart_at = sqlite3_column_int64(stmt, 9);
        copy_text(stmt, 10, context->origin, sizeof(context->origin));
        copy_text(stmt, 11, context->destination, sizeof(context->destination));
    }
    else if (rc == SQLITE_DONE) {
        status = STATUS_TICKET_NOT_FOUND;
    }
    else {
        status = step_failed(db, "load_ticket_context", rc);
    }
    sqlite3_finalize(stmt);
    if (status != STATUS_OK) return status;

    return is_airline_change(db, context->flight_id, &context->is_airline_change);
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
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "SELECT 1 FROM order_items oi JOIN orders o ON o.id = oi.order_id "
        "WHERE oi.replaces_ticket_id = ?1 AND o.status IN ('HOLD', 'PENDING_PAYMENT', 'VERIFYING') LIMIT 1", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, ticket_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        status = STATUS_ORDER_STATE_INVALID;
    }
    else if (rc != SQLITE_DONE) {
        status = step_failed(db, "check_no_open_change", rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// ---------- Hủy vé ----------

// Tính phí hoàn và số tiền hoàn (business-rules.md mục 4.1, 4.2, 5).
static status_t compute_cancel(const ticket_context_t *ticket, int64_t now, cancel_quote_t *quote) {
    if (strcmp(ticket->ticket_status, "ISSUED") != 0) return STATUS_TICKET_STATE_INVALID;
    if (now >= ticket->depart_at) return STATUS_CANCEL_NOT_ALLOWED;

    if (ticket->is_airline_change) {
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

status_t booking_cancel_quote(int64_t user_id, const char *ticket_no, cancel_quote_t *quote) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    ticket_context_t ticket;
    status_t status = load_ticket_context(db, user_id, ticket_no, &ticket);
    if (status != STATUS_OK) return status;
    return compute_cancel(&ticket, (int64_t)time(NULL), quote);
}

// Tìm giao dịch VNPAY đã thanh toán thành công để hoàn tiền về. Vé từ đơn đổi miễn phí không có giao dịch riêng,
// nên đi ngược theo replaces_ticket_id đến vé gốc đã trả tiền.
static status_t find_paid_payment(sqlite3 *db, int64_t order_item_id, int64_t *payment_id) {
    for (int hop = 0; hop < MAX_PAYMENT_CHAIN; hop++) {
        sqlite3_stmt *stmt = NULL;
        status_t status = booking_prepare(db,
            "SELECT (SELECT p.id FROM payments p WHERE p.order_id = oi.order_id AND p.status = 'SUCCESS' "
                     "ORDER BY p.id LIMIT 1), "
                   "(SELECT t2.order_item_id FROM tickets t2 WHERE t2.id = oi.replaces_ticket_id) "
            "FROM order_items oi WHERE oi.id = ?1", &stmt);
        if (status != STATUS_OK) return status;
        sqlite3_bind_int64(stmt, 1, order_item_id);

        int rc = sqlite3_step(stmt);
        int64_t next_item = 0;
        bool found = false;
        if (rc == SQLITE_ROW) {
            if (sqlite3_column_type(stmt, 0) != SQLITE_NULL) {
                *payment_id = sqlite3_column_int64(stmt, 0);
                found = true;
            }
            else if (sqlite3_column_type(stmt, 1) != SQLITE_NULL) {
                next_item = sqlite3_column_int64(stmt, 1);
            }
        }
        else if (rc != SQLITE_DONE) {
            status = step_failed(db, "find_paid_payment", rc);
        }
        sqlite3_finalize(stmt);
        if (status != STATUS_OK) return status;
        if (found) return STATUS_OK;
        if (next_item == 0) break;
        order_item_id = next_item;
    }
    return STATUS_NOT_FOUND;
}

static status_t insert_refund(sqlite3 *db, int64_t payment_id, int64_t ticket_id, const cancel_quote_t *quote,
                              bool is_airline_change, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "INSERT INTO refunds (payment_id, ticket_id, amount, fee, reason, status, created_at, updated_at) "
        "VALUES (?1, ?2, ?3, ?4, ?5, 'REQUESTED', ?6, ?6)", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, payment_id);
    sqlite3_bind_int64(stmt, 2, ticket_id);
    sqlite3_bind_int64(stmt, 3, quote->refund);
    sqlite3_bind_int64(stmt, 4, quote->fee);
    sqlite3_bind_text(stmt, 5, is_airline_change ? "AIRLINE_CHANGE" : "USER_CANCEL", -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 6, now);
    return booking_finish(db, stmt);
}

static status_t set_ticket_status(sqlite3 *db, int64_t ticket_id, const char *new_status, int64_t exchanged_to,
                                  int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = booking_prepare(db,
        "UPDATE tickets SET status = ?1, exchanged_to = ?2, updated_at = ?3 WHERE id = ?4 AND status = 'ISSUED'", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, new_status, -1, SQLITE_STATIC);
    if (exchanged_to == 0) {
        sqlite3_bind_null(stmt, 2);
    }
    else {
        sqlite3_bind_int64(stmt, 2, exchanged_to);
    }
    sqlite3_bind_int64(stmt, 3, now);
    sqlite3_bind_int64(stmt, 4, ticket_id);
    status = booking_finish(db, stmt);
    if (status != STATUS_OK) return status;
    // Vé không còn ISSUED giữa lúc đọc và lúc ghi: không thể xảy ra trong BEGIN IMMEDIATE, giữ lại làm lớp bảo vệ
    return sqlite3_changes(db) == 1 ? STATUS_OK : STATUS_TICKET_STATE_INVALID;
}

static status_t cancel_in_transaction(sqlite3 *db, int64_t user_id, const char *ticket_no, cancel_result_t *result) {
    ticket_context_t ticket;
    status_t status = load_ticket_context(db, user_id, ticket_no, &ticket);
    if (status != STATUS_OK) return status;

    int64_t now = (int64_t)time(NULL);
    cancel_quote_t quote;
    status = compute_cancel(&ticket, now, &quote);
    if (status != STATUS_OK) return status;
    status = check_no_open_change(db, ticket.ticket_id);
    if (status != STATUS_OK) return status;

    const char *new_status = quote.refund > 0 ? "CANCEL_REQUESTED" : "REFUNDED";
    if (quote.refund > 0) {
        int64_t payment_id;
        status = find_paid_payment(db, ticket.order_item_id, &payment_id);
        if (status == STATUS_NOT_FOUND) {
            log_info("booking: vé %s có tiền hoàn nhưng không tìm thấy giao dịch đã thanh toán", ticket_no);
            return STATUS_INTERNAL_ERROR;
        }
        if (status != STATUS_OK) return status;
        status = insert_refund(db, payment_id, ticket.ticket_id, &quote, ticket.is_airline_change, now);
        if (status != STATUS_OK) return status;
    }
    status = set_ticket_status(db, ticket.ticket_id, new_status, 0, now);
    if (status != STATUS_OK) return status;
    // Ghế được nhả ngay, không chờ tiền hoàn xong (business-rules.md mục 4.4)
    status = flight_release_seat(db, ticket.seat_id);
    if (status != STATUS_OK) return status;

    snprintf(result->new_status, sizeof(result->new_status), "%s", new_status);
    result->refund = quote.refund;
    return STATUS_OK;
}

status_t booking_cancel(int64_t user_id, const char *ticket_no, cancel_result_t *result) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    status_t status = begin_write(db);
    if (status != STATUS_OK) return status;
    return end_write(db, cancel_in_transaction(db, user_id, ticket_no, result));
}

// ---------- Đổi vé ----------

// Kiểm tra đổi vé và tính tiền (business-rules.md mục 4.3, 5). Chỉ đọc.
static status_t compute_change(sqlite3 *db, const ticket_context_t *ticket, int64_t now, int64_t new_flight_id,
                               const char *new_seat_class, change_quote_t *quote) {
    if (strcmp(ticket->ticket_status, "ISSUED") != 0) return STATUS_TICKET_STATE_INVALID;

    if (ticket->is_airline_change) {
        if (now >= ticket->depart_at) return STATUS_CHANGE_NOT_ALLOWED;
    }
    else if (ticket->depart_at - now < MIN_LEAD_SECONDS) {
        return STATUS_CHANGE_NOT_ALLOWED;
    }

    flight_brief_t new_flight;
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
    if (ticket->is_airline_change && is_same_class) {
        // Hãng đổi lịch: đổi sang chuyến cùng hạng miễn phí hoàn toàn, không thu chênh lệch
        quote->fee = 0;
        quote->price_difference = 0;
    }
    else {
        quote->fee = is_economy(ticket->seat_class) ? ECONOMY_CHANGE_FEE : BUSINESS_CHANGE_FEE;
        if (ticket->is_airline_change) quote->fee = 0;   // nâng hạng sau khi hãng đổi lịch: chỉ trả chênh lệch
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

    ticket_context_t ticket;
    status_t status = load_ticket_context(db, user_id, ticket_no, &ticket);
    if (status != STATUS_OK) return status;
    return compute_change(db, &ticket, (int64_t)time(NULL), new_flight_id, new_seat_class, quote);
}

// Giá vé chuyến mới. compute_change đã kiểm tra chuyến có bán hạng này nên ở đây chỉ đọc lại.
static status_t read_new_price(sqlite3 *db, int64_t flight_id, const char *seat_class, int64_t *price) {
    status_t status = flight_get_fare(db, flight_id, seat_class, price);
    return status == STATUS_NOT_FOUND ? STATUS_NOT_ENOUGH_SEATS : status;
}

static status_t change_in_transaction(sqlite3 *db, int64_t user_id, const char *ticket_no, int64_t new_flight_id,
                                      const char *new_seat_class, const char *new_seat_no, change_result_t *result) {
    ticket_context_t ticket;
    status_t status = load_ticket_context(db, user_id, ticket_no, &ticket);
    if (status != STATUS_OK) return status;

    int64_t now = (int64_t)time(NULL);
    change_quote_t quote;
    status = compute_change(db, &ticket, now, new_flight_id, new_seat_class, &quote);
    if (status != STATUS_OK) return status;
    status = check_no_open_change(db, ticket.ticket_id);
    if (status != STATUS_OK) return status;

    bool is_free = quote.total == 0;
    if (!is_free) {
        int pending_count = 0;
        status = booking_count_pending_orders(db, user_id, &pending_count);
        if (status != STATUS_OK) return status;
        if (pending_count >= 2) return STATUS_TOO_MANY_PENDING;   // business-rules.md mục 3.2
    }
    int64_t new_price;
    status = read_new_price(db, new_flight_id, new_seat_class, &new_price);
    if (status != STATUS_OK) return status;

    // Đổi miễn phí thì đơn xong ngay (PAID, không có giao dịch); còn lại giữ ghế như đơn đặt mới
    int64_t hold_expires_at = is_free ? now : now + config_hold_seconds();
    int64_t order_id;
    status = booking_insert_order(db, ticket.booking_id, "CHANGE", is_free ? "PAID" : "HOLD", quote.total,
                                  hold_expires_at, now, &order_id);
    if (status != STATUS_OK) return status;

    int64_t new_seat_id;
    char new_seat_text[SEAT_NUMBER_SIZE];
    status = flight_hold_seat(db, new_flight_id, new_seat_class, new_seat_no, order_id, &new_seat_id, new_seat_text);
    if (status != STATUS_OK) return status;

    int64_t new_item_id;
    status = booking_insert_order_item(db, order_id, ticket.passenger_id, new_flight_id, new_seat_id, new_seat_class,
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

    status_t status = begin_write(db);
    if (status != STATUS_OK) return status;
    return end_write(db, change_in_transaction(db, user_id, ticket_no, new_flight_id, new_seat_class, new_seat_no,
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

        sqlite3_stmt *stmt = NULL;
        status = booking_prepare(db,
            "INSERT INTO tickets (ticket_no, order_item_id, seat_id, status, issued_at, updated_at) "
            "VALUES (?1, ?2, ?3, 'ISSUED', ?4, ?4)", &stmt);
        if (status != STATUS_OK) return status;
        sqlite3_bind_text(stmt, 1, ticket_no, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, order_item_id);
        sqlite3_bind_int64(stmt, 3, seat_id);
        sqlite3_bind_int64(stmt, 4, now);

        int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        if (rc == SQLITE_DONE) {
            *ticket_id = sqlite3_last_insert_rowid(db);
            return STATUS_OK;
        }
        // Trùng số vé (UNIQUE) thì sinh số khác; lỗi khác thì dừng
        if (sqlite3_extended_errcode(db) != SQLITE_CONSTRAINT_UNIQUE) return step_failed(db, "INSERT tickets", rc);
    }
    log_info("booking: %d lần liền sinh số vé trùng", TICKET_NUMBER_TRIES);
    return STATUS_INTERNAL_ERROR;
}
