#include <stdio.h>
#include <string.h>
#include <time.h>
#include <openssl/rand.h>
#include "booking.h"
#include "fixture.h"

#define CASE_PREFIX "BK"
#include "cases.h"

// Kiểm thử lệnh BOOK (docs/protocol.md mục 7.3, docs/business-rules.md mục 3) trên database thật tạo từ db/schema.sql.
// Các hàm kiểm tra giá trị là static nên được gọi qua booking_create. Chạy từ thư mục gốc của dự án: make test

#define TEST_DB "build/test_booking.db"
#define NOW 1798434000               // 12:00 28/12/2026 giờ Việt Nam
#define DAY 86400
#define PRICE 1000000

// Chuyến 1 (HAN - SGN) do fixture_create tạo, hạ cánh lúc OUT_ARRIVE. Các chuyến khác thêm ở create_flights.
#define OUT_ARRIVE (NOW + DAY + 7200)
enum { FLIGHT_OUT = 1, RETURN_AT_ARRIVAL, RETURN_AFTER_ARRIVAL, RETURN_WRONG_ORIGIN, RETURN_WRONG_DESTINATION, NO_FLIGHT = 999 };

// Thay time() bằng giờ cố định, để "hôm nay" và giờ hạ cánh luôn giống nhau
time_t time(time_t *out) {
    if (out != NULL) *out = NOW;
    return NOW;
}

// Thay bộ sinh số ngẫu nhiên của OpenSSL: mỗi lần gọi ra một mã đặt chỗ khác, trừ khi test cố tình cho trùng hoặc lỗi
static enum { RANDOM_NORMAL, RANDOM_SAME, RANDOM_SAME_ONCE, RANDOM_BROKEN } random_mode = RANDOM_NORMAL;
int RAND_bytes(unsigned char *buffer, int size) {
    static unsigned counter = 0;
    if (random_mode == RANDOM_BROKEN) return 0;
    if (random_mode == RANDOM_NORMAL) counter++;
    if (random_mode == RANDOM_SAME_ONCE) random_mode = RANDOM_NORMAL;
    for (int i = 0; i < size; i++) buffer[i] = (unsigned char)((counter >> (5 * (i % 6))) & 31);
    return 1;
}

static char text_a[256];   // chuỗi dài toàn chữ 'a' hoặc chữ số '1', dùng để thử độ dài
static const char *repeat(char c, size_t length) {
    memset(text_a, c, length);
    text_a[length] = '\0';
    return text_a;
}

static void create_flights(void) {
    sqlite3 *db = db_get();
    char sql[1024];
    run_sql(db, "INSERT INTO airports VALUES ('DAD', 'Da Nang', 'Da Nang')");
    snprintf(sql, sizeof(sql),
             "INSERT INTO flights (id, airline_code, flight_no, origin, destination, depart_at, arrive_at) VALUES "
             "(2, 'VN', 'VN200', 'SGN', 'HAN', %ld, %ld), (3, 'VN', 'VN201', 'SGN', 'HAN', %ld, %ld), "
             "(4, 'VN', 'VN202', 'DAD', 'HAN', %ld, %ld), (5, 'VN', 'VN203', 'SGN', 'DAD', %ld, %ld)",
             (long)OUT_ARRIVE, (long)OUT_ARRIVE + 7200, (long)OUT_ARRIVE + 1, (long)OUT_ARRIVE + 7201,
             (long)OUT_ARRIVE + 1, (long)OUT_ARRIVE + 7201, (long)OUT_ARRIVE + 1, (long)OUT_ARRIVE + 7201);
    run_sql(db, sql);
    // Chỉ bán hạng phổ thông; mỗi chuyến đúng 9 ghế: 1A đến 1I
    for (int flight = 1; flight <= 5; flight++) {
        snprintf(sql, sizeof(sql), "INSERT INTO flight_fares VALUES (%d, 'ECONOMY', %d)", flight, PRICE);
        run_sql(db, sql);
        for (int seat = 0; seat < MAX_PASSENGERS; seat++) {
            snprintf(sql, sizeof(sql), "INSERT INTO seats (flight_id, seat_no, seat_class) VALUES (%d, '1%c', 'ECONOMY')",
                     flight, 'A' + seat);
            run_sql(db, sql);
        }
    }
}

// Yêu cầu hợp lệ, một chiều, `count` khách. Mỗi test chỉ sửa đúng trường nó muốn thử.
static booking_request_t valid_request(size_t count) {
    booking_request_t request = { .seat_class = "ECONOMY", .contact_email = "a@x.vn", .contact_phone = "0912345678",
                                  .flight_out = FLIGHT_OUT, .flight_return = 0, .passenger_count = count };
    for (size_t p = 0; p < MAX_PASSENGERS; p++) {
        request.passengers[p] = (passenger_input_t){ .title = "MR", .full_name = "Nguyen Van An", .birth_date = "2000-01-01",
                                                     .identity_number = "001204000111", .seat_out = "", .seat_return = "" };
    }
    return request;
}

static booking_result_t result;

// Xóa mọi đơn cũ để các test không ảnh hưởng nhau
static void clear_orders(void) {
    run_sql(db_get(), "DELETE FROM order_items; UPDATE seats SET status = 'AVAILABLE', hold_order_id = NULL;"
                      "DELETE FROM orders; DELETE FROM passengers; DELETE FROM bookings");
}

static status_t book(const booking_request_t *request) {
    return booking_create(1, request, &result);
}

static status_t book_for(size_t passenger_count) {
    clear_orders();
    booking_request_t request = valid_request(passenger_count);
    return book(&request);
}

// Đặt với một trường của yêu cầu, hoặc của khách thứ nhất, được thay bằng giá trị cần thử
#define book_with(field, value) (request = valid_request(1), request.field = (value), clear_orders(), book(&request))
#define check_request(function, description, field, value, expected) \
    check_case(function, description, book_with(field, value), expected)
#define check_passenger(description, field, value, expected) \
    check_case("is_valid_passenger", description, book_with(passengers[0].field, value), expected)

static void test_request_values(void) {
    booking_request_t request;
    check_request("is_valid_seat_class", "hạng ECONOMY", seat_class, "ECONOMY", STATUS_OK);
    check_request("is_valid_seat_class", "hạng BUSINESS (chuyến không bán hạng này)", seat_class, "BUSINESS", STATUS_NOT_ENOUGH_SEATS);
    check_request("is_valid_seat_class", "hạng không có", seat_class, "FIRST", STATUS_INVALID_VALUE);

    check_request("is_valid_request", "email liên hệ sai", contact_email, "sai", STATUS_INVALID_VALUE);
    check_request("is_valid_contact_phone", "bỏ trống điện thoại", contact_phone, "", STATUS_INVALID_VALUE);
    check_request("is_valid_contact_phone", "7 chữ số (dưới biên dưới)", contact_phone, "0912345", STATUS_INVALID_VALUE);
    check_request("is_valid_contact_phone", "8 chữ số (biên dưới)", contact_phone, "09123456", STATUS_OK);
    check_request("is_valid_contact_phone", "dấu + và 7 chữ số", contact_phone, "+8491234", STATUS_INVALID_VALUE);
    check_request("is_valid_contact_phone", "dấu + và 8 chữ số", contact_phone, "+84912345", STATUS_OK);
    check_request("is_valid_contact_phone", "20 chữ số (biên trên)", contact_phone, repeat('1', 20), STATUS_OK);
    check_request("is_valid_contact_phone", "21 chữ số (trên biên trên)", contact_phone, repeat('1', 21), STATUS_INVALID_VALUE);
    check_request("is_valid_contact_phone", "đủ dài nhưng có chữ", contact_phone, "09123abc45", STATUS_INVALID_VALUE);

    check_request("is_valid_request", "mã chuyến đi 0 (dưới biên dưới)", flight_out, 0, STATUS_INVALID_VALUE);
    check_request("is_valid_request", "mã chuyến đi 1 (biên dưới)", flight_out, 1, STATUS_OK);
    check_request("is_valid_request", "mã chuyến về -1 (dưới biên dưới)", flight_return, -1, STATUS_INVALID_VALUE);
    check_request("is_valid_request", "chuyến về trùng chuyến đi", flight_return, FLIGHT_OUT, STATUS_INVALID_VALUE);

    check_case("is_valid_request", "0 khách (dưới biên dưới)", book_for(0), STATUS_INVALID_VALUE);
    check_case("is_valid_request", "1 khách (biên dưới)", book_for(1), STATUS_OK);
    check_case("is_valid_request", "2 khách", book_for(2), STATUS_OK);
    check_case("is_valid_request", "8 khách", book_for(8), STATUS_OK);
    check_case("is_valid_request", "9 khách (biên trên)", book_for(9), STATUS_OK);
    check_case("is_valid_request", "10 khách (trên biên trên)", book_for(10), STATUS_INVALID_VALUE);
    clear_orders();
    request = valid_request(2);
    request.passengers[1].title = "DR";
    check_case("is_valid_request", "khách thứ hai sai dữ liệu", book(&request), STATUS_INVALID_VALUE);
}

static void test_passenger_values(void) {
    booking_request_t request;
    check_passenger("danh xưng MR", title, "MR", STATUS_OK);
    check_passenger("danh xưng MS", title, "MS", STATUS_OK);
    check_passenger("danh xưng khác MR, MS", title, "DR", STATUS_INVALID_VALUE);
    check_passenger("họ tên rỗng (dưới biên dưới)", full_name, "", STATUS_INVALID_VALUE);
    check_passenger("họ tên 1 byte (biên dưới)", full_name, "A", STATUS_OK);
    check_passenger("họ tên 150 byte (biên trên)", full_name, repeat('a', 150), STATUS_OK);
    check_passenger("họ tên 151 byte (trên biên trên)", full_name, repeat('a', 151), STATUS_INVALID_VALUE);
    check_passenger("số giấy tờ rỗng (dưới biên dưới)", identity_number, "", STATUS_INVALID_VALUE);
    check_passenger("số giấy tờ 1 ký tự (biên dưới)", identity_number, "1", STATUS_OK);
    check_passenger("số giấy tờ 20 ký tự (biên trên)", identity_number, repeat('1', 20), STATUS_OK);
    check_passenger("số giấy tờ 21 ký tự (trên biên trên)", identity_number, repeat('1', 21), STATUS_INVALID_VALUE);
    check_passenger("số ghế 4 ký tự (biên trên), không có ghế này", seat_out, "100A", STATUS_SEAT_UNAVAILABLE);
    check_passenger("số ghế 5 ký tự (trên biên trên)", seat_out, "1000A", STATUS_INVALID_VALUE);
    check_passenger("số ghế chiều về 5 ký tự", seat_return, "1000A", STATUS_INVALID_VALUE);
    check_passenger("một chiều mà chọn ghế chiều về", seat_return, "1A", STATUS_INVALID_VALUE);
}

#define check_birth(description, value, expected) \
    check_case("is_valid_birth_date", description, book_with(passengers[0].birth_date, value), expected)

static void test_birth_date(void) {
    booking_request_t request;
    check_birth("31/12/1899 (dưới biên dưới)", "1899-12-31", STATUS_INVALID_VALUE);
    check_birth("01/01/1900 (biên dưới)", "1900-01-01", STATUS_OK);
    check_birth("hôm nay (biên trên)", "2026-12-28", STATUS_OK);
    check_birth("ngày mai (trên biên trên)", "2026-12-29", STATUS_INVALID_VALUE);
    check_birth("ngày không có thật", "2023-02-29", STATUS_INVALID_VALUE);
}

static status_t book_return(int64_t flight_return, const char *seat_return) {
    booking_request_t request = valid_request(1);
    request.flight_return = flight_return;
    request.passengers[0].seat_return = seat_return;
    return book(&request);
}

static void test_legs(void) {
    booking_request_t request;
    check_request("load_legs", "không có chuyến đi", flight_out, NO_FLIGHT, STATUS_FLIGHT_NOT_FOUND);
    clear_orders();
    request = valid_request(1);
    request.flight_out = NO_FLIGHT;
    request.flight_return = RETURN_AFTER_ARRIVAL;
    check_case("load_legs", "khứ hồi mà không có chuyến đi", book(&request), STATUS_FLIGHT_NOT_FOUND);
    check_case("load_legs", "không có chuyến về", book_return(NO_FLIGHT, ""), STATUS_FLIGHT_NOT_FOUND);
    check_case("load_legs", "chuyến về đi đúng lúc chuyến đi hạ cánh (biên)", book_return(RETURN_AT_ARRIVAL, ""), STATUS_INVALID_VALUE);
    check_case("load_legs", "chuyến về đi sau khi hạ cánh 1 giây (trên biên)", book_return(RETURN_AFTER_ARRIVAL, "1C"), STATUS_OK);
    check_case("booking_create", "khứ hồi một khách có 2 vé", result.item_count, 2);
    check_case("booking_create", "khứ hồi: tổng tiền bằng 2 lần giá vé", result.total_amount, 2 * PRICE);
    check_case("booking_create", "ghế chiều về đúng ghế đã chọn", strcmp(result.items[1].seat_no, "1C"), 0);
    clear_orders();
    request = valid_request(2);
    request.flight_return = RETURN_AFTER_ARRIVAL;
    check_case("booking_create", "khứ hồi hai khách", book(&request), STATUS_OK);
    check_case("booking_create", "khứ hồi hai khách có 4 vé", result.item_count, 4);
    clear_orders();
    check_case("load_legs", "chuyến về không đi từ nơi đến", book_return(RETURN_WRONG_ORIGIN, ""), STATUS_INVALID_VALUE);
    check_case("load_legs", "chuyến về không về nơi đi", book_return(RETURN_WRONG_DESTINATION, ""), STATUS_INVALID_VALUE);
}

static void test_seats(void) {
    // Khách 1 để server chọn, khách 2 chọn 1A: ghế khách chọn phải được giữ trước
    clear_orders();
    booking_request_t request = valid_request(2);
    request.passengers[1].seat_out = "1A";
    check_case("hold_leg_seats", "một khách chọn ghế, một khách để tự động", book(&request), STATUS_OK);
    check_case("hold_leg_seats", "khách chọn 1A được 1A", strcmp(result.items[1].seat_no, "1A"), 0);
    check_case("hold_leg_seats", "khách tự động được ghế kế tiếp 1B", strcmp(result.items[0].seat_no, "1B"), 0);

    clear_orders();
    request.passengers[0].seat_out = "1A";
    check_case("hold_leg_seats", "hai khách chọn cùng một ghế", book(&request), STATUS_SEAT_UNAVAILABLE);
    check_case("booking_create", "lỗi thì không giữ lại ghế nào", query_int("SELECT count(*) FROM seats WHERE status = 'HELD'"), 0);

    // Chuyến có 9 ghế: còn 9 thì 9 khách đặt được (test 9 khách ở trên), còn 8 thì không
    clear_orders();
    run_sql(db_get(), "UPDATE seats SET status = 'SOLD' WHERE flight_id = 1 AND seat_no = '1I'");
    request = valid_request(9);
    check_case("hold_leg_seats", "9 khách nhưng chỉ còn 8 ghế", book(&request), STATUS_NOT_ENOUGH_SEATS);
    check_case("booking_create", "thiếu một ghế thì không giữ ghế nào", query_int("SELECT count(*) FROM seats WHERE status = 'HELD'"), 0);
    request = valid_request(8);
    check_case("hold_leg_seats", "8 khách và còn đúng 8 ghế (biên)", book(&request), STATUS_OK);
}

static void test_pending_limit(void) {
    booking_request_t request = valid_request(1);
    clear_orders();
    check_case("create_in_transaction", "chưa có đơn chờ thanh toán", book(&request), STATUS_OK);
    check_case("create_in_transaction", "đã có 1 đơn chờ (dưới biên)", book(&request), STATUS_OK);
    check_case("create_in_transaction", "đã có 2 đơn chờ (biên)", book(&request), STATUS_TOO_MANY_PENDING);
}

static void test_booking_code(void) {
    booking_request_t request = valid_request(1);
    clear_orders();
    book(&request);
    random_mode = RANDOM_SAME_ONCE;
    check_case("insert_booking", "mã đầu trùng, mã thứ hai thì không", book(&request), STATUS_OK);
    clear_orders();
    book(&request);
    random_mode = RANDOM_SAME;
    check_case("insert_booking", "5 lần liền sinh mã đặt chỗ trùng", book(&request), STATUS_INTERNAL_ERROR);
    random_mode = RANDOM_BROKEN;
    check_case("make_booking_code", "OpenSSL không sinh được số ngẫu nhiên", book(&request), STATUS_INTERNAL_ERROR);
    request.flight_return = RETURN_AFTER_ARRIVAL;
    check_case("create_in_transaction", "khứ hồi, không sinh được mã đặt chỗ", book(&request), STATUS_INTERNAL_ERROR);
    random_mode = RANDOM_NORMAL;
}

// Cho đúng một câu SQL thất bại: đơn phải bị hủy toàn bộ, không giữ lại ghế nào
static status_t book_with_failure(const char *break_sql, const char *repair_sql) {
    clear_orders();
    run_sql(db_get(), break_sql);
    booking_request_t request = valid_request(1);
    status_t status = book(&request);
    run_sql(db_get(), repair_sql);
    return status;
}

#define FAIL_ON(event) "CREATE TRIGGER fail_test BEFORE " event " BEGIN SELECT RAISE(ABORT, 'lỗi giả'); END"
#define REPAIR "DROP TRIGGER fail_test"

static void test_database_failures(void) {
    check_case("create_in_transaction", "database lỗi khi đếm đơn chờ",
               book_with_failure("ALTER TABLE orders RENAME TO orders_x", "ALTER TABLE orders_x RENAME TO orders"), STATUS_INTERNAL_ERROR);
    check_case("load_legs", "database lỗi khi đọc giá",
               book_with_failure("ALTER TABLE flight_fares RENAME TO fares_x", "ALTER TABLE fares_x RENAME TO flight_fares"), STATUS_INTERNAL_ERROR);
    check_case("insert_booking", "database lỗi khi thêm đặt chỗ", book_with_failure(FAIL_ON("INSERT ON bookings"), REPAIR), STATUS_INTERNAL_ERROR);
    check_case("create_in_transaction", "database lỗi khi thêm khách", book_with_failure(FAIL_ON("INSERT ON passengers"), REPAIR), STATUS_INTERNAL_ERROR);
    check_case("create_in_transaction", "database lỗi khi thêm đơn", book_with_failure(FAIL_ON("INSERT ON orders"), REPAIR), STATUS_INTERNAL_ERROR);
    check_case("create_in_transaction", "database lỗi khi thêm dòng hàng", book_with_failure(FAIL_ON("INSERT ON order_items"), REPAIR), STATUS_INTERNAL_ERROR);
    check_case("booking_create", "lỗi giữa chừng thì không giữ lại ghế nào", query_int("SELECT count(*) FROM seats WHERE status = 'HELD'"), 0);
    // Đang có transaction khác trên cùng kết nối thì không mở được transaction mới
    check_case("booking_create", "không mở được transaction", book_with_failure("BEGIN", "ROLLBACK"), STATUS_INTERNAL_ERROR);
}

int main(void) {
    fixture_create(TEST_DB);
    // Đường dẫn không có file: db_get không mở được kết nối
    db_init("build/khong-co/test.db");
    booking_request_t request = valid_request(1);
    check_case("booking_create", "không mở được database", book(&request), STATUS_INTERNAL_ERROR);

    if (db_init(TEST_DB) != 0) return 1;
    create_flights();
    test_request_values();
    test_passenger_values();
    test_birth_date();
    test_legs();
    test_seats();
    test_pending_limit();
    test_booking_code();
    test_database_failures();
    if (case_failures > 0) return 1;
    printf("test_booking: OK\n");
    return 0;
}
