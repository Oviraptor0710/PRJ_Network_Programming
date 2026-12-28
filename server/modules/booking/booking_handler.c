#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "booking_handler.h"
#include "booking.h"

// Số trường mong đợi, tính cả tên lệnh và request id (docs/protocol.md)
enum {
    BOOKINGS_EXPECTED_FIELD_COUNT      = 2,  // BOOKINGS, id
    UPDATE_CONTACT_EXPECTED_FIELD_COUNT = 5, // UPDATE_CONTACT, id, mã đặt chỗ, email, điện thoại
    LIST_TICKETS_EXPECTED_FIELD_COUNT  = 3,  // LIST_TICKETS, id, mã đặt chỗ
    TICKET_DETAIL_EXPECTED_FIELD_COUNT = 3,  // TICKET_DETAIL, id, số vé
    CANCEL_QUOTE_EXPECTED_FIELD_COUNT  = 3,  // CANCEL_QUOTE, id, số vé
    CANCEL_TICKET_EXPECTED_FIELD_COUNT = 3,  // CANCEL_TICKET, id, số vé
    CHANGE_QUOTE_EXPECTED_FIELD_COUNT  = 5,  // CHANGE_QUOTE, id, số vé, flight id mới, hạng mới
    CHANGE_TICKET_EXPECTED_FIELD_COUNT = 6,  // CHANGE_TICKET, id, số vé, flight id mới, hạng mới, ghế
    ORDER_EXPECTED_FIELD_COUNT         = 3,  // ORDER, id, order id
    CANCEL_ORDER_EXPECTED_FIELD_COUNT  = 3   // CANCEL_ORDER, id, order id
};

// BOOK không có số trường cố định: phần đầu 8 trường, rồi n nhóm hành khách (n ở trường 7).
// Tổng số trường = BOOK_FIXED_FIELD_COUNT + BOOK_PASSENGER_FIELD_COUNT * n.
#define BOOK_FIXED_FIELD_COUNT 8       // BOOK, id, hạng, email, điện thoại, chuyến đi, chuyến về, n
#define BOOK_PASSENGER_FIELD_COUNT 6   // danh xưng, họ tên, ngày sinh, số giấy tờ, ghế đi, ghế về

static const char *booking_error_text(status_t status) {
    switch (status) {
        case STATUS_INVALID_VALUE: return "Giá trị sai định dạng hoặc ngoài phạm vi";
        case STATUS_FLIGHT_NOT_FOUND: return "Không có chuyến bay này";
        case STATUS_FLIGHT_NOT_BOOKABLE: return "Chuyến bay đã hủy, đã bay hoặc còn dưới 3 giờ";
        case STATUS_SEAT_UNAVAILABLE: return "Ghế đã có người giữ hoặc đã bán";
        case STATUS_NOT_ENOUGH_SEATS: return "Không đủ ghế trống ở hạng đã chọn";
        case STATUS_TOO_MANY_PENDING: return "Đã có 2 đơn đang chờ thanh toán";
        case STATUS_ORDER_STATE_INVALID: return "Vé đang có đơn đổi chờ thanh toán";
        case STATUS_TICKET_NOT_FOUND: return "Không có vé hoặc đặt chỗ này";
        case STATUS_CANCEL_NOT_ALLOWED: return "Đã quá hạn hủy, hoặc vé phổ thông còn dưới 24 giờ";
        case STATUS_CHANGE_NOT_ALLOWED: return "Đã quá hạn đổi vé";
        case STATUS_CHANGE_ROUTE_MISMATCH: return "Chuyến mới phải cùng điểm đi và điểm đến";
        case STATUS_CHANGE_CLASS_DOWNGRADE: return "Không được đổi sang hạng thấp hơn";
        case STATUS_TICKET_STATE_INVALID: return "Vé không còn ở trạng thái đã cấp";
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        default: return "Lỗi hệ thống";
    }
}

const char *booking_order_error_text(status_t status) {
    switch (status) {
        case STATUS_ORDER_NOT_FOUND: return "Không có đơn này";
        case STATUS_ORDER_EXPIRED: return "Đơn đã hết hạn giữ ghế";
        case STATUS_ORDER_STATE_INVALID: return "Đơn không ở trạng thái chờ thanh toán";
        case STATUS_INVALID_VALUE: return "Giá trị sai định dạng hoặc ngoài phạm vi";
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        case STATUS_GATEWAY_UNAVAILABLE: return "Chưa kết nối được cổng thanh toán VNPAY";
        default: return "Lỗi hệ thống";
    }
}

// Số vé: đúng 13 chữ số. Mã đặt chỗ: 6 ký tự in hoa hoặc chữ số.
static bool is_ticket_number(const char *text) {
    if (strlen(text) != TICKET_NUMBER_SIZE - 1) return false;
    for (size_t i = 0; text[i] != '\0'; i++) {
        if (text[i] < '0' || text[i] > '9') return false;
    }
    return true;
}

static void send_ticket_error(client_t *client, const request_t *request, status_t status) {
    send_error(client, request, client_visible_status(status), booking_error_text(status));
}

static void send_invalid_value(client_t *client, const request_t *request) {
    send_error(client, request, STATUS_INVALID_VALUE, booking_error_text(STATUS_INVALID_VALUE));
}

static void send_order_error(client_t *client, const request_t *request, status_t status) {
    send_error(client, request, client_visible_status(status), booking_order_error_text(status));
}

static void send_booking_result(client_t *client, const request_t *request, const booking_result_t *result) {
    list_reply_t reply;
    list_reply_init(&reply, client, request);

    char item_count[16], order_id[24], total[24], expires[24];
    snprintf(item_count, sizeof(item_count), "%zu", result->item_count);
    snprintf(order_id, sizeof(order_id), "%lld", (long long)result->order_id);
    snprintf(total, sizeof(total), "%lld", (long long)result->total_amount);
    snprintf(expires, sizeof(expires), "%lld", (long long)result->hold_expires_at);
    const char *header[] = { "RES", request->id, "101", "OK", item_count, result->code, order_id, total, expires };
    list_reply_add(&reply, header, 9);

    for (size_t i = 0; i < result->item_count; i++) {
        const booking_item_t *item = &result->items[i];
        char passenger_number[16], flight_id[24], price[24];
        snprintf(passenger_number, sizeof(passenger_number), "%zu", item->passenger_number);
        snprintf(flight_id, sizeof(flight_id), "%lld", (long long)item->flight_id);
        snprintf(price, sizeof(price), "%lld", (long long)item->price);
        const char *row[] = { "ROW", request->id, passenger_number, item->is_return ? "RET" : "OUT", flight_id,
                              item->seat_no, price };
        list_reply_add(&reply, row, 7);
    }
    list_reply_send(&reply);
}

// BOOK|<id>|<hạng>|<email>|<điện thoại>|<flight id đi>|[flight id về]|<n>| rồi n nhóm:
// <danh xưng>|<họ tên>|<ngày sinh>|<số giấy tờ>|[ghế đi]|[ghế về]
void booking_handle_book(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (field_count < BOOK_FIXED_FIELD_COUNT) {
        send_error(client, request, STATUS_WRONG_FIELD_COUNT, "Sai số trường của lệnh");
        return;
    }
    long long passenger_count;
    if (!parse_int_in_range(fields[7], 1, MAX_PASSENGERS, &passenger_count)) {
        send_error(client, request, STATUS_INVALID_VALUE, booking_error_text(STATUS_INVALID_VALUE));
        return;
    }
    if (!check_field_count(client, request, field_count,
                           BOOK_FIXED_FIELD_COUNT + BOOK_PASSENGER_FIELD_COUNT * (size_t)passenger_count)) return;

    booking_request_t booking = { .seat_class = fields[2], .contact_email = fields[3], .contact_phone = fields[4],
                                  .passenger_count = (size_t)passenger_count };
    long long flight_out, flight_return = 0;
    bool is_valid = parse_int_in_range(fields[5], 1, INT64_MAX, &flight_out)
                 && (fields[6][0] == '\0' || parse_int_in_range(fields[6], 1, INT64_MAX, &flight_return));
    if (!is_valid) {
        send_error(client, request, STATUS_INVALID_VALUE, booking_error_text(STATUS_INVALID_VALUE));
        return;
    }
    booking.flight_out = flight_out;
    booking.flight_return = flight_return;
    for (size_t p = 0; p < booking.passenger_count; p++) {
        char **group = &fields[BOOK_FIXED_FIELD_COUNT + BOOK_PASSENGER_FIELD_COUNT * p];
        booking.passengers[p] = (passenger_input_t){ .title = group[0], .full_name = group[1], .birth_date = group[2],
                                                     .identity_number = group[3], .seat_out = group[4],
                                                     .seat_return = group[5] };
    }

    booking_result_t result;
    status_t status = booking_create(client->user_id, &booking, &result);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), booking_error_text(status));
        return;
    }
    send_booking_result(client, request, &result);
}

// BOOKINGS|<id>
void booking_handle_bookings(client_t *client, const request_t *request, size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, BOOKINGS_EXPECTED_FIELD_COUNT)) return;

    booking_summary_t *rows = calloc(MAX_ROW_COUNT, sizeof(*rows));
    if (rows == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t row_count = 0;
    status_t status = booking_list(client->user_id, rows, MAX_ROW_COUNT, &row_count);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        free(rows);
        return;
    }

    list_reply_t reply;
    list_reply_init(&reply, client, request);
    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", row_count == MAX_ROW_COUNT ? "Kết quả bị cắt còn 200 dòng" : "OK",
                             row_count_text };
    list_reply_add(&reply, header, 5);
    for (size_t i = 0; i < row_count; i++) {
        const booking_summary_t *booking = &rows[i];
        char created_at[24], depart_at[24];
        int64_to_text(booking->created_at, created_at, sizeof(created_at));
        int64_to_text(booking->depart_at, depart_at, sizeof(depart_at));
        char order_id[24] = "", amount[24] = "", expires_at[24] = "";   // để rỗng khi không có đơn chờ trả tiền
        if (booking->payable_order_id != 0) {
            int64_to_text(booking->payable_order_id, order_id, sizeof(order_id));
            int64_to_text(booking->payable_amount, amount, sizeof(amount));
            int64_to_text(booking->payable_expires_at, expires_at, sizeof(expires_at));
        }
        char ticket_count[24], cancelled_count[24];
        int64_to_text(booking->ticket_count, ticket_count, sizeof(ticket_count));
        int64_to_text(booking->cancelled_ticket_count, cancelled_count, sizeof(cancelled_count));
        const char *row[] = { "ROW", request->id, booking->code, booking->trip_type, created_at, booking->origin,
                              booking->destination, depart_at, booking->latest_order_status, order_id, amount, expires_at,
                              booking->contact_email, booking->contact_phone, ticket_count, cancelled_count };
        list_reply_add(&reply, row, 16);
    }
    list_reply_send(&reply);
    free(rows);
}

// UPDATE_CONTACT|<id>|<mã đặt chỗ>|<email liên hệ>|<điện thoại liên hệ>
void booking_handle_contact(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, UPDATE_CONTACT_EXPECTED_FIELD_COUNT)) return;
    if (!is_code_of_length(fields[2], BOOKING_CODE_SIZE - 1)) {
        send_invalid_value(client, request);
        return;
    }

    status_t status = booking_update_contact(client->user_id, fields[2], fields[3], fields[4]);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    send_response(client, request, REPLY_OK, "OK", NULL, 0);
}

// LIST_TICKETS|<id>|<mã đặt chỗ>
void booking_handle_tickets(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, LIST_TICKETS_EXPECTED_FIELD_COUNT)) return;
    if (!is_code_of_length(fields[2], BOOKING_CODE_SIZE - 1)) {
        send_invalid_value(client, request);
        return;
    }

    ticket_info_t *rows = calloc(MAX_ROW_COUNT, sizeof(*rows));
    if (rows == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t row_count = 0;
    status_t status = booking_list_tickets(client->user_id, fields[2], rows, MAX_ROW_COUNT, &row_count);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        free(rows);
        return;
    }

    list_reply_t reply;
    list_reply_init(&reply, client, request);
    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", row_count == MAX_ROW_COUNT ? "Kết quả bị cắt còn 200 dòng" : "OK",
                             row_count_text };
    list_reply_add(&reply, header, 5);
    for (size_t i = 0; i < row_count; i++) {
        const ticket_info_t *ticket = &rows[i];
        char depart_at[24], price[24];
        int64_to_text(ticket->depart_at, depart_at, sizeof(depart_at));
        int64_to_text(ticket->price, price, sizeof(price));
        const char *row[] = { "ROW", request->id, ticket->ticket_no, ticket->full_name, ticket->flight_number,
                              ticket->origin, ticket->destination, depart_at, ticket->seat_no, ticket->seat_class,
                              ticket->status, price, ticket->can_cancel ? "1" : "0" };
        list_reply_add(&reply, row, 13);
    }
    list_reply_send(&reply);
    free(rows);
}

// TICKET_DETAIL|<id>|<số vé>
void booking_handle_ticket(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, TICKET_DETAIL_EXPECTED_FIELD_COUNT)) return;
    if (!is_ticket_number(fields[2])) {
        send_invalid_value(client, request);
        return;
    }

    ticket_info_t ticket;
    status_t status = booking_get_ticket(client->user_id, fields[2], &ticket);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    char depart_at[24], arrive_at[24], price[24], issued_at[24];
    int64_to_text(ticket.depart_at, depart_at, sizeof(depart_at));
    int64_to_text(ticket.arrive_at, arrive_at, sizeof(arrive_at));
    int64_to_text(ticket.price, price, sizeof(price));
    int64_to_text(ticket.issued_at, issued_at, sizeof(issued_at));
    const char *extra[] = { ticket.ticket_no, ticket.booking_code, ticket.full_name, ticket.identity_number,
                            ticket.airline_name, ticket.flight_number, ticket.origin, ticket.destination, depart_at,
                            arrive_at, ticket.seat_no, ticket.seat_class, price, ticket.status, issued_at };
    send_response(client, request, REPLY_OK, "OK", extra, 15);
}

// CANCEL_QUOTE|<id>|<số vé>
void booking_handle_cancel_quote(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, CANCEL_QUOTE_EXPECTED_FIELD_COUNT)) return;
    if (!is_ticket_number(fields[2])) {
        send_invalid_value(client, request);
        return;
    }

    cancel_quote_t quote;
    status_t status = booking_cancel_quote(client->user_id, fields[2], &quote);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    char fee[24], refund[24];
    int64_to_text(quote.fee, fee, sizeof(fee));
    int64_to_text(quote.refund, refund, sizeof(refund));
    const char *extra[] = { fee, refund };
    send_response(client, request, REPLY_OK, "OK", extra, 2);
}

// CANCEL_TICKET|<id>|<số vé>
void booking_handle_cancel(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, CANCEL_TICKET_EXPECTED_FIELD_COUNT)) return;
    if (!is_ticket_number(fields[2])) {
        send_invalid_value(client, request);
        return;
    }

    cancel_result_t result;
    status_t status = booking_cancel(client->user_id, fields[2], &result);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    char refund[24];
    int64_to_text(result.refund, refund, sizeof(refund));
    const char *extra[] = { result.new_status, refund };
    send_response(client, request, REPLY_OK, "OK", extra, 2);
}

// Đọc <flight id mới> và <hạng mới> của CHANGE_QUOTE / CHANGE_TICKET. Trả false (và đã gửi lỗi) nếu sai.
static bool parse_change_target(client_t *client, const request_t *request, char *fields[], int64_t *new_flight_id) {
    long long flight_id;
    if (!is_ticket_number(fields[2]) || !parse_int_in_range(fields[3], 1, INT64_MAX, &flight_id)
        || !is_seat_class(fields[4])) {
        send_invalid_value(client, request);
        return false;
    }
    *new_flight_id = flight_id;
    return true;
}

// CHANGE_QUOTE|<id>|<số vé>|<flight id mới>|<hạng mới>
void booking_handle_change_quote(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, CHANGE_QUOTE_EXPECTED_FIELD_COUNT)) return;
    int64_t new_flight_id;
    if (!parse_change_target(client, request, fields, &new_flight_id)) return;

    change_quote_t quote;
    status_t status = booking_change_quote(client->user_id, fields[2], new_flight_id, fields[4], &quote);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    char fee[24], difference[24], total[24];
    int64_to_text(quote.fee, fee, sizeof(fee));
    int64_to_text(quote.price_difference, difference, sizeof(difference));
    int64_to_text(quote.total, total, sizeof(total));
    const char *extra[] = { fee, difference, total };
    send_response(client, request, REPLY_OK, "OK", extra, 3);
}

// CHANGE_TICKET|<id>|<số vé>|<flight id mới>|<hạng mới>|[ghế]
void booking_handle_change(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, CHANGE_TICKET_EXPECTED_FIELD_COUNT)) return;
    int64_t new_flight_id;
    if (!parse_change_target(client, request, fields, &new_flight_id)) return;
    if (strlen(fields[5]) >= SEAT_NUMBER_SIZE) {
        send_invalid_value(client, request);
        return;
    }

    change_result_t result;
    status_t status = booking_change(client->user_id, fields[2], new_flight_id, fields[4], fields[5], &result);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    if (!result.payment_required) {
        const char *extra[] = { result.new_ticket_no };
        send_response(client, request, REPLY_OK, "DONE", extra, 1);
        return;
    }
    char order_id[24], amount[24], hold_expires_at[24];
    int64_to_text(result.order_id, order_id, sizeof(order_id));
    int64_to_text(result.amount, amount, sizeof(amount));
    int64_to_text(result.hold_expires_at, hold_expires_at, sizeof(hold_expires_at));
    const char *extra[] = { order_id, amount, hold_expires_at };
    send_response(client, request, REPLY_PAYMENT_REQUIRED, "PAYMENT_REQUIRED", extra, 3);
}

// ORDER|<id>|<order id>
void booking_handle_order(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, ORDER_EXPECTED_FIELD_COUNT)) return;
    long long order_id;
    if (!parse_int_in_range(fields[2], 1, INT64_MAX, &order_id)) {
        send_order_error(client, request, STATUS_INVALID_VALUE);
        return;
    }

    order_info_t order;
    status_t status = booking_get_order(client->user_id, order_id, &order);
    if (status != STATUS_OK) {
        send_order_error(client, request, status);
        return;
    }
    char order_id_text[24], amount[24], hold_expires_at[24];
    int64_to_text(order.order_id, order_id_text, sizeof(order_id_text));
    int64_to_text(order.amount, amount, sizeof(amount));
    int64_to_text(order.hold_expires_at, hold_expires_at, sizeof(hold_expires_at));
    const char *extra[] = { order_id_text, order.kind, order.status, amount, hold_expires_at, order.booking_code };
    send_response(client, request, REPLY_OK, "OK", extra, 6);
}

// CANCEL_ORDER|<id>|<order id>
void booking_handle_cancel_order(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, CANCEL_ORDER_EXPECTED_FIELD_COUNT)) return;
    long long order_id;
    if (!parse_int_in_range(fields[2], 1, INT64_MAX, &order_id)) {
        send_order_error(client, request, STATUS_INVALID_VALUE);
        return;
    }
    status_t status = booking_cancel_order(client->user_id, order_id);
    if (status != STATUS_OK) {
        send_order_error(client, request, status);
        return;
    }
    send_response(client, request, REPLY_OK, "OK", NULL, 0);
}
