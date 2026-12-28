#include <stdio.h>
#include <string.h>
#include <time.h>
#include "booking.h"
#include "fixture.h"

#define CASE_PREFIX "CN"
#include "cases.h"

// Kiểm thử hạn chót và phí hủy vé đúng từng giây, từng đồng (docs/business-rules.md mục 4.1, 4.2, 5).
// Các lệnh quản lý vé khác nằm ở test_tickets.c. Chạy từ thư mục gốc của dự án: make test

#define TEST_DB "build/test_cancel.db"
#define NOW 1798434000               // 12:00 28/12/2026 giờ Việt Nam
#define HOUR 3600
#define PRICE 2000000
#define TICKET "0000000000001"

time_t time(time_t *out) {
    if (out != NULL) *out = NOW;
    return NOW;
}

static cancel_quote_t quote;

// Đặt lại vé, giá và chuyến bay rồi hỏi giá hủy
static status_t quote_for(const char *seat_class, long seconds_left, int price, const char *flight_status,
                          const char *ticket_status) {
    char sql[512];
    snprintf(sql, sizeof(sql),
             "UPDATE flights SET depart_at = %ld, arrive_at = %ld, status = '%s';"
             "UPDATE order_items SET seat_class = '%s', fare_price = %d; UPDATE tickets SET status = '%s'",
             NOW + seconds_left, NOW + seconds_left + 7200, flight_status, seat_class, price, ticket_status);
    run_sql(db_get(), sql);
    return booking_cancel_quote(1, TICKET, &quote);
}

static status_t quote_at(const char *seat_class, long seconds_left) {
    return quote_for(seat_class, seconds_left, PRICE, "SCHEDULED", "ISSUED");
}

// Số tiền được hoàn của vé còn 48 giờ, giá price; -1 nếu không hủy được
static long long refund_of(const char *seat_class, int price) {
    return quote_for(seat_class, 48 * HOUR, price, "SCHEDULED", "ISSUED") == STATUS_OK ? quote.refund : -1;
}

static void test_deadlines(void) {
    check_case("compute_cancel", "phổ thông, còn 24 giờ thiếu 1 giây (dưới biên)", quote_at("ECONOMY", 24 * HOUR - 1), STATUS_CANCEL_NOT_ALLOWED);
    check_case("compute_cancel", "phổ thông, còn đúng 24 giờ (biên)", quote_at("ECONOMY", 24 * HOUR), STATUS_OK);
    check_case("compute_cancel", "phổ thông, còn đúng 3 giờ", quote_at("ECONOMY", 3 * HOUR), STATUS_CANCEL_NOT_ALLOWED);
    check_case("compute_cancel", "thương gia, còn 24 giờ thiếu 1 giây", quote_at("BUSINESS", 24 * HOUR - 1), STATUS_OK);
    check_case("compute_cancel", "thương gia, còn 3 giờ thiếu 1 giây (dưới biên)", quote_at("BUSINESS", 3 * HOUR - 1), STATUS_CANCEL_NOT_ALLOWED);
    check_case("compute_cancel", "thương gia, còn đúng 3 giờ (biên)", quote_at("BUSINESS", 3 * HOUR), STATUS_OK);
    check_case("compute_cancel", "đúng giờ khởi hành", quote_at("BUSINESS", 0), STATUS_CANCEL_NOT_ALLOWED);
    check_case("compute_cancel", "vé đã đổi sang vé khác", quote_for("ECONOMY", 48 * HOUR, PRICE, "SCHEDULED", "EXCHANGED"), STATUS_TICKET_STATE_INVALID);
}

static void test_fees(void) {
    check_case("compute_cancel", "phổ thông, giá kém phí 1 đồng", refund_of("ECONOMY", 499999), 0);
    check_case("compute_cancel", "phổ thông, giá bằng phí 500.000 (biên)", refund_of("ECONOMY", 500000), 0);
    check_case("compute_cancel", "phổ thông, giá hơn phí 1 đồng", refund_of("ECONOMY", 500001), 1);
    check_case("compute_cancel", "thương gia, giá kém phí 1 đồng", refund_of("BUSINESS", 299999), 0);
    check_case("compute_cancel", "thương gia, giá bằng phí 300.000 (biên)", refund_of("BUSINESS", 300000), 0);
    check_case("compute_cancel", "thương gia, giá hơn phí 1 đồng", refund_of("BUSINESS", 300001), 1);
}

// Hãng hoãn chuyến delay giây, vé phổ thông còn 1 giờ: chỉ hủy được khi độ trễ đủ để coi như đổi lịch
static status_t quote_after_delay(long delay) {
    char sql[256];
    snprintf(sql, sizeof(sql), "DELETE FROM flight_events; INSERT INTO flight_events (flight_id, kind, old_depart_at, "
             "new_depart_at, created_at) VALUES (1, 'DELAYED', %ld, %ld, 1)", (long)NOW, NOW + delay);
    run_sql(db_get(), sql);
    status_t status = quote_for("ECONOMY", HOUR, PRICE, "DELAYED", "ISSUED");
    run_sql(db_get(), "DELETE FROM flight_events");
    return status;
}

static void test_airline_change(void) {
    check_case("compute_cancel", "hãng hủy chuyến, còn 1 giây (biên)", quote_for("ECONOMY", 1, PRICE, "CANCELLED", "ISSUED"), STATUS_OK);
    check_case("compute_cancel", "hãng hủy chuyến: hoàn đủ tiền vé", quote.refund, PRICE);
    check_case("compute_cancel", "hãng hủy chuyến nhưng đã đến giờ khởi hành", quote_for("ECONOMY", 0, PRICE, "CANCELLED", "ISSUED"), STATUS_CANCEL_NOT_ALLOWED);
    check_case("flight_has_major_change", "trễ 3 giờ thiếu 1 giây (dưới biên)", quote_after_delay(3 * HOUR - 1), STATUS_CANCEL_NOT_ALLOWED);
    check_case("flight_has_major_change", "trễ đúng 3 giờ (biên)", quote_after_delay(3 * HOUR), STATUS_OK);
}

int main(void) {
    fixture_create(TEST_DB);
    if (db_init(TEST_DB) != 0) return 1;
    fixture_add_order(db_get(), 1, "PAID", "SOLD", "SUCCESS");
    run_sql(db_get(), "INSERT INTO tickets (ticket_no, order_item_id, seat_id, issued_at, updated_at) VALUES ('" TICKET "', 1, 1, 1, 1)");
    test_deadlines();
    test_fees();
    test_airline_change();
    if (case_failures > 0) return 1;
    printf("test_cancel: OK\n");
    return 0;
}
