#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "reply.h"

// Kiểm thử client/gtk/reply.c: mỗi trường của phản hồi vào đúng trường của struct. Các dòng mẫu theo docs/protocol.md mục 7.
// Chạy từ thư mục gốc của dự án: make test

static int failures = 0;

static void check_true(const char *name, bool condition) {
    if (!condition) {
        printf("FAIL %s\n", name);
        failures++;
    }
}

static void check_text(const char *name, const char *actual, const char *expected) {
    if (strcmp(actual, expected) != 0) {
        printf("FAIL %s: nhận \"%s\", cần \"%s\"\n", name, actual, expected);
        failures++;
    }
}

static void check_number(const char *name, int64_t actual, int64_t expected) {
    if (actual != expected) {
        printf("FAIL %s: nhận %lld, cần %lld\n", name, (long long)actual, (long long)expected);
        failures++;
    }
}

static void split_line(cc_line_t *line, const char *text) {
    line->buffer = strdup(text);
    line->count = 0;
    char *cursor = line->buffer;
    while (cursor != NULL && line->count < MAX_FIELD_COUNT) {
        line->fields[line->count++] = cursor;
        cursor = strchr(cursor, '|');
        if (cursor != NULL) *cursor++ = '\0';
    }
}

// Dựng phản hồi giả từ dòng RES và một dòng ROW (row NULL: không có)
static cc_response_t make_response(const char *head, const char *row) {
    cc_response_t response;
    memset(&response, 0, sizeof(response));
    split_line(&response.head, head);
    response.code = atoi(response.head.fields[2]);
    if (row != NULL) {
        response.rows = calloc(1, sizeof(cc_line_t));
        response.row_count = 1;
        split_line(&response.rows[0], row);
    }
    return response;
}

static void test_account(void) {
    cc_response_t response = make_response("RES|2|100|OK|7|hien|1|9f2c|hien@example.com|0912345678", NULL);
    session_t session;
    session_from_reply(&response, &session);
    check_text("LOGIN username", session.username, "hien");
    check_true("LOGIN is admin", session.is_admin);
    check_text("LOGIN email", session.email, "hien@example.com");
    check_text("LOGIN phone", session.phone, "0912345678");
    cc_response_free(&response);

    response = make_response("RES|3|100|OK|7|hien|h@x.vn|0912|MS|Trần Thị Hiên|2004-03-15|001204000123", NULL);
    profile_t profile;
    profile_from_reply(&response, &profile);
    check_text("PROFILE email", profile.email, "h@x.vn");
    check_text("PROFILE phone", profile.phone, "0912");
    check_text("PROFILE title", profile.title, "MS");
    check_text("PROFILE full name", profile.full_name, "Trần Thị Hiên");
    check_text("PROFILE birth date", profile.birth_date, "2004-03-15");
    check_text("PROFILE identity number", profile.identity_number, "001204000123");
    cc_response_free(&response);
}

static void test_search(void) {
    cc_response_t response = make_response("RES|3|101|OK|1",
        "ROW|3|OUT|101|VJ|Vietjet Air|VJ123|HAN|SGN|1797382800|1797390600|130|ECONOMY|1250000|96|SCHEDULED");
    flight_t flight;
    check_true("SEARCH dòng hợp lệ", flight_from_row(&response, 0, &flight));
    check_text("SEARCH id", flight.id, "101");
    check_text("SEARCH airline code", flight.airline_code, "VJ");
    check_text("SEARCH airline name", flight.airline_name, "Vietjet Air");
    check_text("SEARCH number", flight.number, "VJ123");
    check_text("SEARCH from", flight.from, "HAN");
    check_text("SEARCH to", flight.to, "SGN");
    check_number("SEARCH depart", flight.depart_at, 1797382800);
    check_number("SEARCH arrive", flight.arrive_at, 1797390600);
    check_number("SEARCH minutes", flight.minutes, 130);
    check_number("SEARCH price", flight.price, 1250000);
    check_number("SEARCH free seats", flight.free_seats, 96);
    check_text("SEARCH status", flight.status, "SCHEDULED");
    check_true("SEARCH dòng không có thì không dùng được", !flight_from_row(&response, 1, &flight));
    cc_response_free(&response);

    response = make_response("RES|4|101|OK|1", "ROW|4|VN|Vietnam Airlines|3|2100000|2400000|125|1797390000");
    airline_offer_t offer;
    airline_offer_from_row(&response, 0, &offer);
    check_text("COMPARE code", offer.code, "VN");
    check_text("COMPARE name", offer.name, "Vietnam Airlines");
    check_number("COMPARE flight count", offer.flight_count, 3);
    check_number("COMPARE lowest price", offer.lowest_price, 2100000);
    check_number("COMPARE average price", offer.average_price, 2400000);
    check_number("COMPARE shortest minutes", offer.shortest_minutes, 125);
    check_number("COMPARE earliest depart", offer.earliest_depart_at, 1797390000);
    cc_response_free(&response);

    response = make_response("RES|5|101|OK|1", "ROW|5|12A|FREE");
    seat_t seat;
    seat_from_row(&response, 0, &seat);
    check_text("SEATMAP number", seat.number, "12A");
    check_true("SEATMAP free", seat.is_free);
    cc_response_free(&response);
}

static void test_order(void) {
    cc_response_t response = make_response("RES|6|100|OK|55|CHANGE|PENDING_PAYMENT|2500000|1797301000|K7Q2MX", NULL);
    order_t order;
    order_from_reply(&response, &order);
    check_true("ORDER is change", order.is_change);
    check_text("ORDER status", order.status, "PENDING_PAYMENT");
    check_text("ORDER amount", order.amount, "2500000");
    check_number("ORDER hold expires", order.hold_expires_at, 1797301000);
    check_text("ORDER booking code", order.booking_code, "K7Q2MX");
    cc_response_free(&response);

    response = make_response("RES|4|101|OK|2|K7Q2MX|55|2500000|1797301000", NULL);
    check_text("BOOK order id", booked_order_id(&response), "55");
    cc_response_free(&response);
    response = make_response("RES|5|100|OK|https://sandbox.vnpayment.vn/pay|1797301000", NULL);
    check_text("PAY link", payment_link(&response), "https://sandbox.vnpayment.vn/pay");
    cc_response_free(&response);
    response = make_response("RES|5|100|OK|4", NULL);
    check_text("SET_FLIGHT_STATUS ticket count", affected_ticket_count(&response), "4");
    cc_response_free(&response);
}

static void test_bookings(void) {
    cc_response_t response = make_response("RES|6|101|OK|1",
        "ROW|6|K7Q2MX|ROUND_TRIP|1797300000|HAN|SGN|1797382800|HOLD|55|2500000|1797301000|a@x.vn|0987654321|4|1");
    booking_row_t booking;
    booking_from_row(&response, 0, &booking);
    check_text("BOOKINGS code", booking.code, "K7Q2MX");
    check_true("BOOKINGS round trip", booking.is_round_trip);
    check_number("BOOKINGS created", booking.created_at, 1797300000);
    check_text("BOOKINGS origin", booking.origin, "HAN");
    check_text("BOOKINGS destination", booking.destination, "SGN");
    check_number("BOOKINGS depart", booking.depart_at, 1797382800);
    check_text("BOOKINGS status", booking.status, "HOLD");
    check_text("BOOKINGS payable order", booking.payable_order, "55");
    check_text("BOOKINGS payable amount", booking.payable_amount, "2500000");
    check_number("BOOKINGS payable expires", booking.payable_expires_at, 1797301000);
    check_text("BOOKINGS email", booking.contact_email, "a@x.vn");
    check_text("BOOKINGS phone", booking.contact_phone, "0987654321");
    check_number("BOOKINGS tickets", booking.ticket_count, 4);
    check_number("BOOKINGS cancelled tickets", booking.cancelled_ticket_count, 1);
    cc_response_free(&response);
}

static void test_tickets(void) {
    cc_response_t response = make_response("RES|6|101|OK|1",
        "ROW|6|7380000000001|Nguyễn Văn An|VJ123|HAN|SGN|1797382800|12A|ECONOMY|ISSUED|1250000|1");
    ticket_row_t row;
    ticket_from_row(&response, 0, &row);
    check_text("LIST_TICKETS number", row.number, "7380000000001");
    check_text("LIST_TICKETS passenger", row.passenger, "Nguyễn Văn An");
    check_text("LIST_TICKETS flight number", row.flight_number, "VJ123");
    check_text("LIST_TICKETS from", row.from, "HAN");
    check_text("LIST_TICKETS to", row.to, "SGN");
    check_number("LIST_TICKETS depart", row.depart_at, 1797382800);
    check_text("LIST_TICKETS seat", row.seat, "12A");
    check_text("LIST_TICKETS seat class", row.seat_class, "ECONOMY");
    check_text("LIST_TICKETS status", row.status, "ISSUED");
    check_text("LIST_TICKETS price", row.price, "1250000");
    check_true("LIST_TICKETS can cancel", row.can_cancel);
    cc_response_free(&response);

    response = make_response("RES|5|100|OK|7380000000001|K7Q2MX|Nguyễn Văn An|001204000123|Vietjet Air|VJ123|HAN|SGN|1700000000|"
                             "1700007800|12A|ECONOMY|1250000|ISSUED|1699990000", NULL);
    ticket_detail_t ticket;
    ticket_detail_from_reply(&response, &ticket);
    check_text("TICKET_DETAIL number", ticket.number, "7380000000001");
    check_text("TICKET_DETAIL booking code", ticket.booking_code, "K7Q2MX");
    check_text("TICKET_DETAIL passenger", ticket.passenger, "Nguyễn Văn An");
    check_text("TICKET_DETAIL identity number", ticket.identity_number, "001204000123");
    check_text("TICKET_DETAIL airline", ticket.airline_name, "Vietjet Air");
    check_text("TICKET_DETAIL flight number", ticket.flight_number, "VJ123");
    check_text("TICKET_DETAIL from", ticket.from, "HAN");
    check_text("TICKET_DETAIL to", ticket.to, "SGN");
    check_number("TICKET_DETAIL depart", ticket.depart_at, 1700000000);
    check_number("TICKET_DETAIL arrive", ticket.arrive_at, 1700007800);
    check_text("TICKET_DETAIL seat", ticket.seat, "12A");
    check_text("TICKET_DETAIL seat class", ticket.seat_class, "ECONOMY");
    check_text("TICKET_DETAIL price", ticket.price, "1250000");
    check_text("TICKET_DETAIL status", ticket.status, "ISSUED");
    cc_response_free(&response);
}

static void test_cancel_and_change(void) {
    cc_response_t response = make_response("RES|7|100|OK|350000|900000", NULL);
    cancel_quote_t cancel_quote;
    cancel_quote_from_reply(&response, &cancel_quote);
    check_text("CANCEL_QUOTE fee", cancel_quote.fee, "350000");
    check_text("CANCEL_QUOTE refund", cancel_quote.refund, "900000");
    cc_response_free(&response);

    response = make_response("RES|8|100|OK|CANCEL_REQUESTED|900000", NULL);
    cancel_result_t result;
    cancel_result_from_reply(&response, &result);
    check_true("CANCEL_TICKET refund pending", result.is_refund_pending);
    check_text("CANCEL_TICKET refund", result.refund, "900000");
    cc_response_free(&response);

    response = make_response("RES|9|100|OK|350000|100000|450000", NULL);
    change_quote_t change_quote;
    change_quote_from_reply(&response, &change_quote);
    check_text("CHANGE_QUOTE fee", change_quote.fee, "350000");
    check_text("CHANGE_QUOTE difference", change_quote.fare_difference, "100000");
    check_text("CHANGE_QUOTE total", change_quote.total, "450000");
    cc_response_free(&response);

    response = make_response("RES|10|102|PAYMENT_REQUIRED|56|450000|1797301000", NULL);
    const char *order_id = change_order_id(&response);
    check_text("CHANGE_TICKET order id", order_id == NULL ? "(NULL)" : order_id, "56");
    cc_response_free(&response);
    response = make_response("RES|10|100|DONE|7380000000009", NULL);
    check_true("CHANGE_TICKET không phải trả thêm", change_order_id(&response) == NULL);
    cc_response_free(&response);
}

static void test_notifications(void) {
    cc_response_t response = make_response("RES|11|101|OK|1", "ROW|11|31|FLIGHT|1797300000|0|Chuyến VJ123 bị trễ|K7Q2MX");
    notification_row_t notification;
    notification_from_row(&response, 0, &notification);
    check_text("NOTIFICATIONS id", notification.id, "31");
    check_text("NOTIFICATIONS kind", notification.kind, "FLIGHT");
    check_number("NOTIFICATIONS created", notification.created_at, 1797300000);
    check_true("NOTIFICATIONS unread", notification.is_unread);
    check_text("NOTIFICATIONS message", notification.message, "Chuyến VJ123 bị trễ");
    check_text("NOTIFICATIONS booking code", notification.booking_code, "K7Q2MX");
    cc_response_free(&response);
}

int main(void) {
    test_account();
    test_search();
    test_order();
    test_bookings();
    test_tickets();
    test_cancel_and_change();
    test_notifications();
    if (failures == 0) printf("test_reply: tất cả đạt\n");
    return failures == 0 ? 0 : 1;
}
