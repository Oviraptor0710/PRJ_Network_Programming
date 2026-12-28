#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sqlite3.h>
#include "booking.h"
#include "db.h"
#include "flight.h"

// Kiểm thử các lệnh quản lý vé (docs/protocol.md mục 7.4) trên một database thật tạo từ db/schema.sql.
// Chạy từ thư mục gốc của dự án: make test_tickets

#define TEST_DB_PATH "build/test_tickets.db"
#define SCHEMA_PATH "db/schema.sql"
#define HOUR 3600

enum { ME = 1, OTHER_USER = 2 };

static int failures = 0;

static void check_true(const char *name, bool condition) {
    if (!condition) {
        printf("FAIL %s\n", name);
        failures++;
    }
}

static void check_status(const char *name, status_t actual, status_t expected) {
    if (actual != expected) {
        printf("FAIL %s: nhận %d, cần %d\n", name, (int)actual, (int)expected);
        failures++;
    }
}

static void check_int(const char *name, long long actual, long long expected) {
    if (actual != expected) {
        printf("FAIL %s: nhận %lld, cần %lld\n", name, actual, expected);
        failures++;
    }
}

static void check_text(const char *name, const char *actual, const char *expected) {
    if (strcmp(actual, expected) != 0) {
        printf("FAIL %s: nhận \"%s\", cần \"%s\"\n", name, actual, expected);
        failures++;
    }
}

// ---------- Dữ liệu mẫu ----------

static void run_sql(sqlite3 *db, const char *sql) {
    char *error = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &error) != SQLITE_OK) {
        printf("SQL lỗi: %s\n  %s\n", error, sql);
        exit(1);
    }
}

static void run_sql_format(sqlite3 *db, const char *format, ...) __attribute__((format(printf, 2, 3)));

static void run_sql_format(sqlite3 *db, const char *format, ...) {
    char sql[4096];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(sql, sizeof(sql), format, arguments);
    va_end(arguments);
    run_sql(db, sql);
}

static char *read_whole_file(const char *path) {
    FILE *file = fopen(path, "r");
    if (file == NULL) return NULL;
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    char *text = malloc((size_t)size + 1);
    size_t length = fread(text, 1, (size_t)size, file);
    text[length] = '\0';
    fclose(file);
    return text;
}

// Thêm một chuyến HAN -> (destination) khởi hành sau hours_from_now giờ, kèm giá và 3 ghế phổ thông (1A..1C),
// 2 ghế thương gia (B1, B2). Trả flight id.
static int add_flight(sqlite3 *db, const char *flight_no, const char *destination, long hours_from_now,
                      const char *status, int economy_price, int business_price) {
    long depart = (long)time(NULL) + hours_from_now * HOUR;
    run_sql_format(db, "INSERT INTO flights (airline_code, flight_no, origin, destination, depart_at, arrive_at, status) "
                       "VALUES ('VN', '%s', 'HAN', '%s', %ld, %ld, '%s')",
                   flight_no, destination, depart, depart + 2 * HOUR, status);
    int flight_id = (int)sqlite3_last_insert_rowid(db);
    run_sql_format(db, "INSERT INTO flight_fares VALUES (%d, 'ECONOMY', %d), (%d, 'BUSINESS', %d)",
                   flight_id, economy_price, flight_id, business_price);
    const char *seats[][2] = { { "1A", "ECONOMY" }, { "1B", "ECONOMY" }, { "1C", "ECONOMY" },
                               { "B1", "BUSINESS" }, { "B2", "BUSINESS" } };
    for (size_t i = 0; i < 5; i++) {
        run_sql_format(db, "INSERT INTO seats (flight_id, seat_no, seat_class) VALUES (%d, '%s', '%s')",
                       flight_id, seats[i][0], seats[i][1]);
    }
    return flight_id;
}

// Thêm một vé ISSUED trên chuyến flight_id, ghế seat_no, giá price. Đơn của đặt chỗ này đã PAID.
static void add_ticket(sqlite3 *db, int order_id, int passenger_id, int flight_id, const char *seat_no,
                       const char *seat_class, int price, const char *ticket_no) {
    run_sql_format(db, "UPDATE seats SET status = 'SOLD' WHERE flight_id = %d AND seat_no = '%s'", flight_id, seat_no);
    run_sql_format(db, "INSERT INTO order_items (order_id, passenger_id, flight_id, seat_id, seat_class, fare_price) "
                       "VALUES (%d, %d, %d, (SELECT id FROM seats WHERE flight_id = %d AND seat_no = '%s'), '%s', %d)",
                   order_id, passenger_id, flight_id, flight_id, seat_no, seat_class, price);
    run_sql_format(db, "INSERT INTO tickets (ticket_no, order_item_id, seat_id, issued_at, updated_at) "
                       "VALUES ('%s', last_insert_rowid(), (SELECT id FROM seats WHERE flight_id = %d AND seat_no = '%s'), 1, 1)",
                   ticket_no, flight_id, seat_no);
}

static int far_flight, near_flight, third_flight, other_route_flight, cancelled_flight, soon_flight;

static void create_fixture(void) {
    // Xóa cả file WAL: file WAL cũ còn sót sẽ bị SQLite đọc lẫn vào database mới
    remove(TEST_DB_PATH);
    remove(TEST_DB_PATH "-wal");
    remove(TEST_DB_PATH "-shm");
    sqlite3 *db = NULL;
    if (sqlite3_open(TEST_DB_PATH, &db) != SQLITE_OK) {
        printf("không tạo được %s\n", TEST_DB_PATH);
        exit(1);
    }
    char *schema = read_whole_file(SCHEMA_PATH);
    if (schema == NULL) {
        printf("không đọc được %s (chạy từ thư mục gốc dự án)\n", SCHEMA_PATH);
        exit(1);
    }
    run_sql(db, schema);
    free(schema);

    run_sql(db, "INSERT INTO users (username, email, password_hash, password_salt, created_at) VALUES "
                "('nguoi_dung', 'a@x.vn', x'00', x'00', 1), ('nguoi_khac', 'b@x.vn', x'00', x'00', 1)");
    run_sql(db, "INSERT INTO airlines VALUES ('VN', 'Vietnam Airlines')");
    run_sql(db, "INSERT INTO airports VALUES ('HAN', 'Noi Bai', 'Ha Noi'), ('SGN', 'Tan Son Nhat', 'TP HCM'), "
                "('DAD', 'Da Nang', 'Da Nang')");

    far_flight = add_flight(db, "VN100", "SGN", 48, "SCHEDULED", 1000000, 3000000);
    near_flight = add_flight(db, "VN101", "SGN", 5, "SCHEDULED", 1000000, 3000000);
    third_flight = add_flight(db, "VN102", "SGN", 72, "SCHEDULED", 1200000, 3000000);
    other_route_flight = add_flight(db, "VN103", "DAD", 72, "SCHEDULED", 900000, 2500000);
    cancelled_flight = add_flight(db, "VN104", "SGN", 10, "CANCELLED", 800000, 2000000);
    soon_flight = add_flight(db, "VN105", "SGN", 2, "SCHEDULED", 1000000, 3000000);

    // Đặt chỗ AAAAAA của ME (một hành khách), đặt chỗ BBBBBB của người khác
    run_sql(db, "INSERT INTO bookings (code, user_id, trip_type, contact_email, created_at) VALUES "
                "('AAAAAA', 1, 'ONE_WAY', 'a@x.vn', 100), ('BBBBBB', 2, 'ONE_WAY', 'b@x.vn', 100)");
    run_sql(db, "INSERT INTO passengers (booking_id, full_name, id_number) VALUES (1, 'Nguyen Van An', '079123456789'), "
                "(2, 'Tran Thi Binh', NULL)");
    run_sql(db, "INSERT INTO orders (booking_id, kind, status, amount, hold_expires_at, created_at, updated_at) VALUES "
                "(1, 'BOOKING', 'PAID', 1, 1, 1, 1), (2, 'BOOKING', 'PAID', 1, 1, 1, 1)");
    run_sql(db, "INSERT INTO payments (order_id, txn_ref, amount, status, created_at) VALUES "
                "(1, 'REF1', 1, 'SUCCESS', 1), (2, 'REF2', 1, 'SUCCESS', 1)");

    add_ticket(db, 1, 1, far_flight, "1A", "ECONOMY", 1000000, "0000000000001");      // hủy được, phí 500.000
    add_ticket(db, 1, 1, near_flight, "1A", "ECONOMY", 1000000, "0000000000002");     // còn 5 giờ: phổ thông không hủy được
    add_ticket(db, 1, 1, far_flight, "B1", "BUSINESS", 3000000, "0000000000003");     // thương gia: đổi miễn phí
    add_ticket(db, 1, 1, cancelled_flight, "1A", "ECONOMY", 800000, "0000000000004"); // hãng hủy chuyến
    add_ticket(db, 2, 2, far_flight, "B2", "BUSINESS", 3000000, "0000000000005");     // của người khác
    add_ticket(db, 1, 1, near_flight, "B1", "BUSINESS", 3000000, "0000000000006");    // thương gia còn 5 giờ: hủy được
    add_ticket(db, 1, 1, far_flight, "1C", "ECONOMY", 400000, "0000000000007");       // giá thấp hơn phí hoàn: hoàn 0
    add_ticket(db, 1, 1, far_flight, "1B", "ECONOMY", 1000000, "0000000000008");      // dùng cho đổi vé
    add_ticket(db, 1, 1, soon_flight, "1A", "ECONOMY", 1000000, "0000000000009");     // còn 2 giờ: không hủy, không đổi
    sqlite3_close(db);
}

// ---------- Truy vấn kiểm tra ----------

static long long query_int(const char *sql) {
    sqlite3 *db = db_get();
    sqlite3_stmt *stmt = NULL;
    long long value = -1;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK && sqlite3_step(stmt) == SQLITE_ROW) {
        value = sqlite3_column_int64(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return value;
}

static void query_text(const char *sql, char *out, size_t out_size) {
    sqlite3 *db = db_get();
    sqlite3_stmt *stmt = NULL;
    snprintf(out, out_size, "%s", "(không có dòng)");
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK && sqlite3_step(stmt) == SQLITE_ROW) {
        const unsigned char *text = sqlite3_column_text(stmt, 0);
        snprintf(out, out_size, "%s", text == NULL ? "(NULL)" : (const char *)text);
    }
    sqlite3_finalize(stmt);
}

// ---------- Các nhóm kiểm thử ----------

static void test_listing(void) {
    booking_summary_t bookings[8];
    size_t count = 0;
    check_status("BOOKINGS ME", booking_list(ME, bookings, 8, &count), STATUS_OK);
    check_int("BOOKINGS ME số dòng", (long long)count, 1);
    check_text("BOOKINGS mã", bookings[0].code, "AAAAAA");
    check_text("BOOKINGS loại", bookings[0].trip_type, "ONE_WAY");
    check_text("BOOKINGS from", bookings[0].origin, "HAN");
    check_text("BOOKINGS trạng thái đơn", bookings[0].latest_order_status, "PAID");
    check_int("BOOKINGS không có đơn chờ trả tiền", (long long)bookings[0].payable_order_id, 0);
    check_int("BOOKINGS số vé", (long long)bookings[0].ticket_count, 8);
    check_int("BOOKINGS chưa hủy vé nào", (long long)bookings[0].cancelled_ticket_count, 0);
    check_true("BOOKINGS giờ đi là chuyến sớm nhất (còn 2 giờ)", bookings[0].depart_at < (long long)time(NULL) + 3 * HOUR);

    check_status("BOOKINGS người khác", booking_list(OTHER_USER, bookings, 8, &count), STATUS_OK);
    check_text("BOOKINGS người khác chỉ thấy của mình", bookings[0].code, "BBBBBB");
    check_status("BOOKINGS người lạ", booking_list(99, bookings, 8, &count), STATUS_OK);
    check_int("BOOKINGS người lạ không có dòng", (long long)count, 0);

    ticket_info_t tickets[32];
    check_status("LIST_TICKETS", booking_list_tickets(ME, "AAAAAA", tickets, 32, &count), STATUS_OK);
    check_int("LIST_TICKETS số vé", (long long)count, 8);
    // Vé 1 còn hủy được; vé 2 phổ thông còn 5 giờ; vé 4 của chuyến hãng đã hủy thì không theo hạn 24 giờ
    for (size_t i = 0; i < count; i++) {
        if (strcmp(tickets[i].ticket_no, "0000000000001") == 0) check_true("LIST_TICKETS vé 1 hủy được", tickets[i].can_cancel);
        if (strcmp(tickets[i].ticket_no, "0000000000002") == 0) check_true("LIST_TICKETS vé 2 quá hạn hủy", !tickets[i].can_cancel);
        if (strcmp(tickets[i].ticket_no, "0000000000004") == 0) check_true("LIST_TICKETS vé 4 hãng hủy nên hủy được", tickets[i].can_cancel);
    }
    check_status("LIST_TICKETS của người khác", booking_list_tickets(ME, "BBBBBB", tickets, 32, &count), STATUS_TICKET_NOT_FOUND);
    check_status("LIST_TICKETS mã không có", booking_list_tickets(ME, "ZZZZZZ", tickets, 32, &count), STATUS_TICKET_NOT_FOUND);

    ticket_info_t ticket;
    check_status("TICKET_DETAIL", booking_get_ticket(ME, "0000000000001", &ticket), STATUS_OK);
    check_text("TICKET_DETAIL số vé", ticket.ticket_no, "0000000000001");
    check_text("TICKET_DETAIL mã đặt chỗ", ticket.booking_code, "AAAAAA");
    check_text("TICKET_DETAIL họ tên", ticket.full_name, "Nguyen Van An");
    check_text("TICKET_DETAIL giấy tờ", ticket.identity_number, "079123456789");
    check_text("TICKET_DETAIL hãng", ticket.airline_name, "Vietnam Airlines");
    check_text("TICKET_DETAIL số hiệu", ticket.flight_number, "VN100");
    check_text("TICKET_DETAIL ghế", ticket.seat_no, "1A");
    check_text("TICKET_DETAIL hạng", ticket.seat_class, "ECONOMY");
    check_text("TICKET_DETAIL trạng thái", ticket.status, "ISSUED");
    check_int("TICKET_DETAIL giá", ticket.price, 1000000);
    check_status("TICKET_DETAIL của người khác", booking_get_ticket(ME, "0000000000005", &ticket), STATUS_TICKET_NOT_FOUND);
    check_status("TICKET_DETAIL không có", booking_get_ticket(ME, "9999999999999", &ticket), STATUS_TICKET_NOT_FOUND);
}

static void test_cancel_quote(void) {
    cancel_quote_t quote;
    check_status("quote phổ thông còn 48 giờ", booking_cancel_quote(ME, "0000000000001", &quote), STATUS_OK);
    check_int("phí hoàn phổ thông", quote.fee, 500000);
    check_int("tiền hoàn phổ thông", quote.refund, 500000);

    check_status("quote phổ thông còn 5 giờ", booking_cancel_quote(ME, "0000000000002", &quote), STATUS_CANCEL_NOT_ALLOWED);

    check_status("quote thương gia còn 48 giờ", booking_cancel_quote(ME, "0000000000003", &quote), STATUS_OK);
    check_int("phí hoàn thương gia", quote.fee, 300000);
    check_int("tiền hoàn thương gia", quote.refund, 2700000);

    check_status("quote thương gia còn 5 giờ", booking_cancel_quote(ME, "0000000000006", &quote), STATUS_OK);
    check_int("phí hoàn thương gia còn 5 giờ", quote.fee, 300000);

    check_status("quote hãng hủy chuyến", booking_cancel_quote(ME, "0000000000004", &quote), STATUS_OK);
    check_int("phí hoàn khi hãng hủy", quote.fee, 0);
    check_int("hoàn đủ khi hãng hủy", quote.refund, 800000);

    check_status("quote phí lớn hơn giá vé", booking_cancel_quote(ME, "0000000000007", &quote), STATUS_OK);
    check_int("hoàn 0 khi phí lớn hơn giá", quote.refund, 0);

    check_status("quote còn 2 giờ", booking_cancel_quote(ME, "0000000000009", &quote), STATUS_CANCEL_NOT_ALLOWED);
    check_status("quote vé người khác", booking_cancel_quote(ME, "0000000000005", &quote), STATUS_TICKET_NOT_FOUND);
    check_status("quote không có vé", booking_cancel_quote(ME, "9999999999999", &quote), STATUS_TICKET_NOT_FOUND);
}

static void test_cancel(void) {
    cancel_result_t result;
    check_status("CANCEL_TICKET còn 5 giờ phổ thông", booking_cancel(ME, "0000000000002", &result), STATUS_CANCEL_NOT_ALLOWED);
    check_status("CANCEL_TICKET vé người khác", booking_cancel(ME, "0000000000005", &result), STATUS_TICKET_NOT_FOUND);
    char text[64];
    query_text("SELECT status FROM tickets WHERE ticket_no = '0000000000005'", text, sizeof(text));
    check_text("vé người khác vẫn ISSUED", text, "ISSUED");

    check_status("CANCEL_TICKET có tiền hoàn", booking_cancel(ME, "0000000000001", &result), STATUS_OK);
    check_text("trạng thái sau hủy", result.new_status, "CANCEL_REQUESTED");
    check_int("tiền hoàn", result.refund, 500000);
    query_text("SELECT status FROM tickets WHERE ticket_no = '0000000000001'", text, sizeof(text));
    check_text("vé trong database", text, "CANCEL_REQUESTED");
    query_text("SELECT status FROM seats WHERE flight_id = (SELECT id FROM flights WHERE flight_no = 'VN100') AND seat_no = '1A'",
               text, sizeof(text));
    check_text("ghế được nhả", text, "AVAILABLE");
    check_int("có một yêu cầu hoàn", query_int("SELECT COUNT(*) FROM refunds WHERE amount = 500000 AND fee = 500000 "
                                              "AND reason = 'USER_CANCEL' AND status = 'REQUESTED' AND payment_id = 1"), 1);
    check_int("chưa có thông báo REFUND khi VNPAY chưa trả lời",
              query_int("SELECT COUNT(*) FROM notifications WHERE user_id = 1 AND kind = 'REFUND'"), 0);
    check_status("CANCEL_TICKET lần hai", booking_cancel(ME, "0000000000001", &result), STATUS_TICKET_STATE_INVALID);
    check_int("lần hai không thêm yêu cầu hoàn", query_int("SELECT COUNT(*) FROM refunds"), 1);

    check_status("CANCEL_TICKET hoàn 0 đồng", booking_cancel(ME, "0000000000007", &result), STATUS_OK);
    check_text("hoàn 0 thì REFUNDED", result.new_status, "REFUNDED");
    check_int("hoàn 0 không ghi yêu cầu hoàn", query_int("SELECT COUNT(*) FROM refunds"), 1);

    check_status("CANCEL_TICKET hãng hủy", booking_cancel(ME, "0000000000004", &result), STATUS_OK);
    check_int("hãng hủy hoàn đủ", result.refund, 800000);
    check_int("lý do AIRLINE_CHANGE", query_int("SELECT COUNT(*) FROM refunds WHERE reason = 'AIRLINE_CHANGE' AND fee = 0"), 1);

    booking_summary_t bookings[8];
    size_t count = 0;
    check_status("BOOKINGS sau khi hủy", booking_list(ME, bookings, 8, &count), STATUS_OK);
    check_int("BOOKINGS số vé không đổi khi hủy", (long long)bookings[0].ticket_count, 8);
    check_int("BOOKINGS đếm vé đã hủy", (long long)bookings[0].cancelled_ticket_count, 3);
    run_sql(db_get(), "UPDATE tickets SET status = 'EXCHANGED' WHERE ticket_no = '0000000000007'");
    check_status("BOOKINGS khi có vé đã đổi", booking_list(ME, bookings, 8, &count), STATUS_OK);
    check_int("BOOKINGS không tính vé đã đổi", (long long)bookings[0].ticket_count, 7);
    check_int("BOOKINGS vé đã đổi không phải vé hủy", (long long)bookings[0].cancelled_ticket_count, 2);
    run_sql(db_get(), "UPDATE tickets SET status = 'REFUNDED' WHERE ticket_no = '0000000000007'");
}

static void test_change_quote(void) {
    change_quote_t quote;
    check_status("đổi phổ thông sang chuyến đắt hơn",
                 booking_change_quote(ME, "0000000000008", third_flight, "ECONOMY", &quote), STATUS_OK);
    check_int("phí đổi phổ thông", quote.fee, 350000);
    check_int("chênh lệch", quote.price_difference, 200000);
    check_int("tổng", quote.total, 550000);

    check_status("đổi lên thương gia", booking_change_quote(ME, "0000000000008", third_flight, "BUSINESS", &quote), STATUS_OK);
    check_int("tổng khi nâng hạng", quote.total, 350000 + 2000000);

    check_status("thương gia đổi cùng giá", booking_change_quote(ME, "0000000000003", third_flight, "BUSINESS", &quote), STATUS_OK);
    check_int("thương gia miễn phí đổi", quote.total, 0);

    check_status("giá thấp hơn không hoàn", booking_change_quote(ME, "0000000000008", near_flight, "ECONOMY", &quote), STATUS_OK);
    check_int("chuyến rẻ hơn hoặc bằng: chênh lệch 0", quote.price_difference, 0);
    check_int("chỉ trả phí đổi", quote.total, 350000);

    check_status("hạ hạng", booking_change_quote(ME, "0000000000003", third_flight, "ECONOMY", &quote), STATUS_CHANGE_CLASS_DOWNGRADE);
    check_status("khác tuyến", booking_change_quote(ME, "0000000000008", other_route_flight, "ECONOMY", &quote), STATUS_CHANGE_ROUTE_MISMATCH);
    check_status("cùng chuyến cùng hạng", booking_change_quote(ME, "0000000000008", far_flight, "ECONOMY", &quote), STATUS_INVALID_VALUE);
    check_status("chuyến không có", booking_change_quote(ME, "0000000000008", 9999, "ECONOMY", &quote), STATUS_FLIGHT_NOT_FOUND);
    check_status("chuyến mới còn dưới 3 giờ", booking_change_quote(ME, "0000000000008", soon_flight, "ECONOMY", &quote), STATUS_FLIGHT_NOT_BOOKABLE);
    check_status("vé còn 2 giờ", booking_change_quote(ME, "0000000000009", third_flight, "ECONOMY", &quote), STATUS_CHANGE_NOT_ALLOWED);
    check_status("vé người khác", booking_change_quote(ME, "0000000000005", third_flight, "BUSINESS", &quote), STATUS_TICKET_NOT_FOUND);
    check_status("vé phổ thông còn 5 giờ vẫn đổi được", booking_change_quote(ME, "0000000000002", third_flight, "ECONOMY", &quote), STATUS_OK);

    // Hãng hủy chuyến 0000000000004 (đã bị hủy ở test_cancel) nên thử bằng vé khác của chuyến đó ở test_airline_change
}

static void test_change(void) {
    change_result_t result;

    // Tổng > 0: giữ ghế, tạo đơn CHANGE chờ thanh toán
    check_status("CHANGE_TICKET phải trả tiền", booking_change(ME, "0000000000008", third_flight, "ECONOMY", "", &result), STATUS_OK);
    check_true("cần thanh toán", result.payment_required);
    check_int("số tiền đơn", result.amount, 550000);
    check_true("hạn giữ ghế ở tương lai", result.hold_expires_at > (long long)time(NULL));
    char text[64];
    query_text("SELECT status FROM orders WHERE kind = 'CHANGE' ORDER BY id DESC LIMIT 1", text, sizeof(text));
    check_text("đơn CHANGE ở HOLD", text, "HOLD");
    booking_summary_t bookings[8];
    size_t booking_count = 0;
    check_status("BOOKINGS khi có đơn chờ trả", booking_list(ME, bookings, 8, &booking_count), STATUS_OK);
    check_int("BOOKINGS trả mã đơn chờ trả tiền", (long long)bookings[0].payable_order_id,
              query_int("SELECT MAX(id) FROM orders WHERE kind = 'CHANGE'"));
    check_int("BOOKINGS trả số tiền đơn chờ trả", (long long)bookings[0].payable_amount, 550000);
    check_int("BOOKINGS trả hạn giữ ghế", (long long)bookings[0].payable_expires_at, result.hold_expires_at);
    run_sql(db_get(), "UPDATE orders SET status = 'PENDING_PAYMENT' WHERE kind = 'CHANGE' AND status = 'HOLD'");
    check_status("BOOKINGS khi đơn đã có link", booking_list(ME, bookings, 8, &booking_count), STATUS_OK);
    check_true("BOOKINGS: đơn PENDING_PAYMENT vẫn trả tiền được", bookings[0].payable_order_id != 0);
    run_sql(db_get(), "UPDATE orders SET status = 'HOLD' WHERE kind = 'CHANGE' AND status = 'PENDING_PAYMENT'");
    check_int("ghế mới đang giữ cho đơn", query_int("SELECT COUNT(*) FROM seats WHERE status = 'HELD' AND hold_order_id IS NOT NULL"), 1);
    query_text("SELECT status FROM tickets WHERE ticket_no = '0000000000008'", text, sizeof(text));
    check_text("vé cũ giữ nguyên khi chưa thanh toán", text, "ISSUED");
    check_int("dòng hàng trỏ về vé cũ", query_int("SELECT COUNT(*) FROM order_items WHERE replaces_ticket_id = "
                                                 "(SELECT id FROM tickets WHERE ticket_no = '0000000000008') AND change_fee = 350000"), 1);

    cancel_result_t cancel_result;
    check_status("đổi tiếp khi đã có đơn đổi", booking_change(ME, "0000000000008", third_flight, "ECONOMY", "", &result), STATUS_ORDER_STATE_INVALID);
    check_status("hủy khi đang có đơn đổi", booking_cancel(ME, "0000000000008", &cancel_result), STATUS_ORDER_STATE_INVALID);

    // Chọn ghế đã có người giữ thì lỗi 220 và không để lại gì (transaction được hủy)
    long long orders_before = query_int("SELECT COUNT(*) FROM orders");
    check_status("ghế đã bán", booking_change(ME, "0000000000003", third_flight, "BUSINESS", "ZZ", &result), STATUS_SEAT_UNAVAILABLE);
    check_int("lỗi thì không tạo đơn", query_int("SELECT COUNT(*) FROM orders"), orders_before);

    // Tổng = 0: đổi ngay
    check_status("CHANGE_TICKET miễn phí", booking_change(ME, "0000000000003", third_flight, "BUSINESS", "B2", &result), STATUS_OK);
    check_true("không cần thanh toán", !result.payment_required);
    check_int("số vé mới 13 chữ số", (long long)strlen(result.new_ticket_no), 13);
    query_text("SELECT status FROM tickets WHERE ticket_no = '0000000000003'", text, sizeof(text));
    check_text("vé cũ thành EXCHANGED", text, "EXCHANGED");
    check_int("vé cũ trỏ sang vé mới", query_int("SELECT COUNT(*) FROM tickets old JOIN tickets new ON new.id = old.exchanged_to "
                                                "WHERE old.ticket_no = '0000000000003' AND new.status = 'ISSUED'"), 1);
    query_text("SELECT s.status FROM seats s JOIN tickets t ON t.seat_id = s.id ORDER BY t.id DESC LIMIT 1", text, sizeof(text));
    check_text("ghế mới đã bán", text, "SOLD");
    query_text("SELECT status FROM seats WHERE flight_id = (SELECT id FROM flights WHERE flight_no = 'VN100') AND seat_no = 'B1'",
               text, sizeof(text));
    check_text("ghế cũ được nhả", text, "AVAILABLE");
    query_text("SELECT status FROM orders WHERE kind = 'CHANGE' AND amount = 0", text, sizeof(text));
    check_text("đơn đổi miễn phí là PAID", text, "PAID");

    ticket_info_t new_ticket;
    check_status("xem vé mới", booking_get_ticket(ME, result.new_ticket_no, &new_ticket), STATUS_OK);
    check_text("vé mới trên chuyến mới", new_ticket.flight_number, "VN102");
    check_text("vé mới đúng ghế chọn", new_ticket.seat_no, "B2");
    check_int("vé mới giữ giá chuyến mới", new_ticket.price, 3000000);
}

static void test_airline_change(void) {
    // Chuyến VN104 bị hãng hủy: thêm một vé trên chuyến đó để thử đổi (vé 0000000000004 đã hủy ở test_cancel)
    sqlite3 *db = db_get();
    run_sql(db, "UPDATE seats SET status = 'SOLD' WHERE flight_id = (SELECT id FROM flights WHERE flight_no = 'VN104') AND seat_no = '1B'");
    run_sql(db, "INSERT INTO order_items (order_id, passenger_id, flight_id, seat_id, seat_class, fare_price) VALUES "
                "(1, 1, (SELECT id FROM flights WHERE flight_no = 'VN104'), (SELECT id FROM seats WHERE flight_id = "
                "(SELECT id FROM flights WHERE flight_no = 'VN104') AND seat_no = '1B'), 'ECONOMY', 800000)");
    run_sql(db, "INSERT INTO tickets (ticket_no, order_item_id, seat_id, issued_at, updated_at) VALUES "
                "('0000000000010', last_insert_rowid(), (SELECT id FROM seats WHERE flight_id = "
                "(SELECT id FROM flights WHERE flight_no = 'VN104') AND seat_no = '1B'), 1, 1)");

    change_quote_t quote;
    check_status("đổi do hãng hủy", booking_change_quote(ME, "0000000000010", third_flight, "ECONOMY", &quote), STATUS_OK);
    check_int("không phí", quote.fee, 0);
    check_int("không thu chênh lệch dù chuyến mới đắt hơn", quote.price_difference, 0);
    check_int("tổng 0", quote.total, 0);

    change_result_t result;
    check_status("CHANGE_TICKET do hãng hủy", booking_change(ME, "0000000000010", third_flight, "ECONOMY", "", &result), STATUS_OK);
    check_true("đổi xong ngay", !result.payment_required);
}

static void test_update_contact(void) {
    check_status("UPDATE_CONTACT email sai", booking_update_contact(ME, "AAAAAA", "sai", "0912345678"), STATUS_INVALID_VALUE);
    check_status("UPDATE_CONTACT điện thoại ngắn", booking_update_contact(ME, "AAAAAA", "moi@x.vn", "12345"), STATUS_INVALID_VALUE);
    check_status("UPDATE_CONTACT mã sai độ dài", booking_update_contact(ME, "AAA", "moi@x.vn", "0912345678"), STATUS_INVALID_VALUE);
    check_status("UPDATE_CONTACT đặt chỗ của người khác", booking_update_contact(ME, "BBBBBB", "moi@x.vn", "0912345678"), STATUS_TICKET_NOT_FOUND);
    check_status("UPDATE_CONTACT không tồn tại", booking_update_contact(ME, "ZZZZZZ", "moi@x.vn", "0912345678"), STATUS_TICKET_NOT_FOUND);

    check_status("UPDATE_CONTACT hợp lệ", booking_update_contact(ME, "AAAAAA", "lienhe@x.vn", "+84987654321"), STATUS_OK);

    booking_summary_t bookings[8];
    size_t count = 0;
    check_status("BOOKINGS sau khi sửa liên hệ", booking_list(ME, bookings, 8, &count), STATUS_OK);
    check_text("BOOKINGS contact_email mới", bookings[0].contact_email, "lienhe@x.vn");
    check_text("BOOKINGS contact_phone mới", bookings[0].contact_phone, "+84987654321");
}

// Chuyến hãng đã đổi giờ vẫn bán; quyền hoàn 100% chỉ cho vé đặt trước lần đổi (business-rules.md mục 5).
// Trong mỗi trường hợp, vé 1 đặt lúc 1000, vé 2 đặt lúc 3000, hãng đổi giờ lúc 2000.
static void test_buy_after_airline_change(void) {
    enum { FEE = 500000, NEW_DELAY = 4 * HOUR };
    const struct { const char *flight_no; const char *status; const char *early_ticket; const char *late_ticket; } cases[] = {
        { "VN106", "RESCHEDULED", "0000000000011", "0000000000012" },
        { "VN107", "DELAYED", "0000000000013", "0000000000014" },
    };
    sqlite3 *db = db_get();
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int flight_id = add_flight(db, cases[i].flight_no, "SGN", 60 - (long)i, cases[i].status, 1000000, 3000000);
        flight_schedule_t flight;
        check_status("vẫn bán chuyến đã đổi giờ", flight_get_bookable(db, flight_id, &flight), STATUS_OK);

        flight_info_t found[8];
        size_t count = 0;
        check_status("SEARCH", flight_search("HAN", "SGN", flight.depart_at, 1, "ECONOMY", FLIGHT_SORT_DEPART, "", found, 8, &count),
                     STATUS_OK);
        check_true("SEARCH có chuyến đã đổi giờ", count > 0 && found[0].flight_id == flight_id);
        check_text("SEARCH trả trạng thái chuyến", count > 0 ? found[0].status : "", cases[i].status);
        flight_compare_row_t compared[8];
        check_status("COMPARE", flight_compare("HAN", "SGN", flight.depart_at, 1, "ECONOMY", compared, 8, &count), STATUS_OK);
        check_true("COMPARE tính chuyến đã đổi giờ", count == 1 && compared[0].earliest_depart_at == flight.depart_at);

        run_sql_format(db, "INSERT INTO flight_events (flight_id, kind, old_depart_at, new_depart_at, created_at) "
                           "VALUES (%d, '%s', 100000, %d, 2000)", flight_id, cases[i].status, 100000 + NEW_DELAY);
        const struct { const char *ticket_no; const char *seat_no; int ordered_at; } tickets[] = {
            { cases[i].early_ticket, "1A", 1000 }, { cases[i].late_ticket, "1B", 3000 },
        };
        for (size_t j = 0; j < 2; j++) {
            run_sql_format(db, "INSERT INTO orders (booking_id, kind, status, amount, hold_expires_at, created_at, updated_at) "
                               "VALUES (1, 'BOOKING', 'PAID', 1000000, 1, %d, 1)", tickets[j].ordered_at);
            add_ticket(db, (int)sqlite3_last_insert_rowid(db), 1, flight_id, tickets[j].seat_no, "ECONOMY", 1000000,
                       tickets[j].ticket_no);
        }

        cancel_quote_t cancel;
        change_quote_t change;
        check_status("đặt trước: hủy", booking_cancel_quote(ME, cases[i].early_ticket, &cancel), STATUS_OK);
        check_int("đặt trước: hoàn 100%", cancel.fee, 0);
        check_status("đặt trước: đổi", booking_change_quote(ME, cases[i].early_ticket, third_flight, "ECONOMY", &change), STATUS_OK);
        check_int("đặt trước: đổi miễn phí", change.total, 0);
        check_status("đặt sau: hủy", booking_cancel_quote(ME, cases[i].late_ticket, &cancel), STATUS_OK);
        check_int("đặt sau: mất phí như vé thường", cancel.fee, FEE);
        check_status("đặt sau: đổi", booking_change_quote(ME, cases[i].late_ticket, third_flight, "ECONOMY", &change), STATUS_OK);
        check_int("đặt sau: phí đổi và chênh lệch", change.total, 350000 + 200000);

        // Hãng đổi giờ lần nữa sau khi vé 2 được đặt
        run_sql_format(db, "INSERT INTO flight_events (flight_id, kind, old_depart_at, new_depart_at, created_at) "
                           "VALUES (%d, 'RESCHEDULED', 100000, 90000, 4000)", flight_id);
        check_status("đổi lần nữa: hủy", booking_cancel_quote(ME, cases[i].late_ticket, &cancel), STATUS_OK);
        check_int("đổi lần nữa: hoàn 100%", cancel.fee, 0);
    }
}

int main(void) {
    create_fixture();
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        return 1;
    }
    test_listing();
    test_update_contact();
    test_cancel_quote();
    test_change_quote();
    test_cancel();
    test_change();
    test_airline_change();
    test_buy_after_airline_change();

    if (failures == 0) {
        printf("test_tickets: tất cả đạt\n");
        return 0;
    }
    printf("test_tickets: %d lỗi\n", failures);
    return 1;
}
