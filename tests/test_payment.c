#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sqlite3.h>
#include "booking.h"
#include "db.h"
#include "payment.h"

// Kiểm thử ORDER và PAY (docs/protocol.md mục 7.3) trên database thật tạo từ db/schema.sql.
// Chạy từ thư mục gốc của dự án: make test

#define TEST_DB_PATH "build/test_payment.db"
#define SCHEMA_PATH "db/schema.sql"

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

static void run_sql(sqlite3 *db, const char *sql) {
    char *error = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &error) != SQLITE_OK) {
        printf("SQL lỗi: %s\n  %s\n", error, sql);
        exit(1);
    }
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

// Đơn trong fixture. Mỗi đơn thuộc một đặt chỗ riêng; đặt chỗ 1..6 của ME, đặt chỗ 7 của OTHER_USER.
enum { ORDER_HOLD = 1, ORDER_PENDING = 2, ORDER_PAID = 3, ORDER_EXPIRED = 4, ORDER_PAST_HOLD = 5, ORDER_VERIFYING = 6,
       ORDER_OTHER = 7, ORDER_CHANGE = 8 };

static void add_order(sqlite3 *db, int order_id, int user_id, const char *kind, const char *status, int amount,
                      long hold_expires_at) {
    char sql[512];
    snprintf(sql, sizeof(sql),
             "INSERT INTO bookings (id, code, user_id, trip_type, contact_email, created_at) "
             "VALUES (%d, 'BK000%d', %d, 'ONE_WAY', 'a@x.vn', 1);"
             "INSERT INTO orders (id, booking_id, kind, status, amount, hold_expires_at, created_at, updated_at) "
             "VALUES (%d, %d, '%s', '%s', %d, %ld, 1, 1)",
             order_id, order_id, user_id, order_id, order_id, kind, status, amount, hold_expires_at);
    run_sql(db, sql);
}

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

    long now = (long)time(NULL);
    add_order(db, ORDER_HOLD, ME, "BOOKING", "HOLD", 2500000, now + 900);
    add_order(db, ORDER_PENDING, ME, "BOOKING", "PENDING_PAYMENT", 1000000, now + 900);
    add_order(db, ORDER_PAID, ME, "BOOKING", "PAID", 1000000, now + 900);
    add_order(db, ORDER_EXPIRED, ME, "BOOKING", "EXPIRED", 1000000, now - 10);
    run_sql(db, "UPDATE orders SET updated_at = hold_expires_at WHERE id = 4");   // hết hạn chứ không phải khách tự hủy
    add_order(db, ORDER_PAST_HOLD, ME, "BOOKING", "HOLD", 1000000, now - 10);
    add_order(db, ORDER_VERIFYING, ME, "BOOKING", "VERIFYING", 1000000, now - 10);
    add_order(db, ORDER_OTHER, OTHER_USER, "BOOKING", "HOLD", 1000000, now + 900);
    add_order(db, ORDER_CHANGE, ME, "CHANGE", "HOLD", 350000, now + 900);
    // Đơn ORDER_PENDING đã có giao dịch từ lần PAY trước
    run_sql(db, "INSERT INTO payments (order_id, txn_ref, amount, status, created_at) "
                "VALUES (2, '2-1700000000', 1000000, 'PENDING', 1700000000)");
    sqlite3_close(db);
}

static long long count_rows(const char *sql) {
    sqlite3 *db = db_get();
    sqlite3_stmt *stmt = NULL;
    sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    sqlite3_step(stmt);
    long long count = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    return count;
}

static void order_status(int order_id, char *out, size_t out_size) {
    order_info_t order;
    if (booking_get_order(ME, order_id, &order) != STATUS_OK) {
        snprintf(out, out_size, "?");
        return;
    }
    snprintf(out, out_size, "%s", order.status);
}

// ---------- ORDER ----------

static void test_get_order(void) {
    order_info_t order;
    check_status("order: đơn đặt mới", booking_get_order(ME, ORDER_HOLD, &order), STATUS_OK);
    check_int("order: mã đơn", order.order_id, ORDER_HOLD);
    check_text("order: loại", order.kind, "BOOKING");
    check_text("order: trạng thái", order.status, "HOLD");
    check_int("order: số tiền", order.amount, 2500000);
    check_text("order: mã đặt chỗ", order.booking_code, "BK0001");
    check_true("order: hạn giữ ghế", order.hold_expires_at > (long long)time(NULL));

    check_status("order: đơn đổi vé", booking_get_order(ME, ORDER_CHANGE, &order), STATUS_OK);
    check_text("order: loại CHANGE", order.kind, "CHANGE");

    check_status("order: đơn người khác", booking_get_order(ME, ORDER_OTHER, &order), STATUS_ORDER_NOT_FOUND);
    check_status("order: không tồn tại", booking_get_order(ME, 9999, &order), STATUS_ORDER_NOT_FOUND);
}

// ---------- Chữ ký ----------

// Giá trị tính độc lập bằng Python (hmac + hashlib.sha512) trên đúng chuỗi tham số bên dưới
static void test_build_url(void) {
    char url[PAYMENT_URL_SIZE];
    status_t status = payment_build_url("https://pay.test/vpc", "TMN123", "SECRET", "https://example.com/vnpay/return",
                                        "55-1797300100", 55, 2500000, 1797300100, 1797301000, "1.2.3.4", url,
                                        sizeof(url));
    check_status("url: dựng được", status, STATUS_OK);
    check_text("url: nội dung",
        url,
        "https://pay.test/vpc?vnp_Amount=250000000&vnp_Command=pay&vnp_CreateDate=20261215090140&vnp_CurrCode=VND"
        "&vnp_ExpireDate=20261215091640&vnp_IpAddr=1.2.3.4&vnp_Locale=vn&vnp_OrderInfo=Thanh+toan+don+55"
        "&vnp_OrderType=other&vnp_ReturnUrl=https%3A%2F%2Fexample.com%2Fvnpay%2Freturn&vnp_TmnCode=TMN123"
        "&vnp_TxnRef=55-1797300100&vnp_Version=2.1.0"
        "&vnp_SecureHash=f10f8b867cde4bbec6923c364b730d59385edcbf09c2d7d53fa255991bada79447386c505ab72a60123ebf739e84fc0"
        "cced091f3c1461ea617b02ee71f170b10");

    char tiny[64];
    status = payment_build_url("https://pay.test/vpc", "TMN123", "SECRET", "https://example.com/vnpay/return",
                               "55-1797300100", 55, 2500000, 1797300100, 1797301000, "", tiny, sizeof(tiny));
    check_status("url: buffer nhỏ", status, STATUS_TRUNCATED);
}

// ---------- PAY ----------

static void test_pay(void) {
    payment_link_t link;
    char state[ORDER_STATUS_SIZE];

    // Chưa cấu hình VNPAY thì báo 902 và không đổi gì
    unsetenv("VNPAY_TMN_CODE");
    check_status("pay: chưa cấu hình", payment_create_link(ME, ORDER_HOLD, "1.2.3.4", &link), STATUS_GATEWAY_UNAVAILABLE);
    order_status(ORDER_HOLD, state, sizeof(state));
    check_text("pay: chưa cấu hình vẫn HOLD", state, "HOLD");

    setenv("VNPAY_TMN_CODE", "TMN123", 1);
    setenv("VNPAY_HASH_SECRET", "SECRET", 1);
    setenv("VNPAY_RETURN_URL", "https://example.com/vnpay/return", 1);
    setenv("VNPAY_PAY_URL", "https://pay.test/vpc", 1);

    // Đơn HOLD: tạo link, chuyển PENDING_PAYMENT, ghi một giao dịch
    check_status("pay: đơn HOLD", payment_create_link(ME, ORDER_HOLD, "1.2.3.4", &link), STATUS_OK);
    check_true("pay: có chữ ký", strstr(link.url, "&vnp_SecureHash=") != NULL);
    check_true("pay: số tiền nhân 100", strstr(link.url, "vnp_Amount=250000000&") != NULL);
    check_true("pay: có IP", strstr(link.url, "vnp_IpAddr=1.2.3.4&") != NULL);
    order_status(ORDER_HOLD, state, sizeof(state));
    check_text("pay: sang PENDING_PAYMENT", state, "PENDING_PAYMENT");
    check_int("pay: một giao dịch", count_rows("SELECT COUNT(*) FROM payments WHERE order_id = 1 AND status = 'PENDING'"), 1);
    order_info_t order;
    booking_get_order(ME, ORDER_HOLD, &order);
    check_int("pay: hạn link = hạn giữ ghế", link.expires_at, order.hold_expires_at);

    // Gọi lại: đúng link cũ, không thêm giao dịch
    payment_link_t again;
    check_status("pay: gọi lại", payment_create_link(ME, ORDER_HOLD, "1.2.3.4", &again), STATUS_OK);
    check_text("pay: gọi lại trả link cũ", again.url, link.url);
    check_int("pay: vẫn một giao dịch", count_rows("SELECT COUNT(*) FROM payments WHERE order_id = 1"), 1);

    // Đơn đã PENDING_PAYMENT từ trước, link dựng lại từ giao dịch đã lưu
    check_status("pay: đơn đã PENDING", payment_create_link(ME, ORDER_PENDING, "", &link), STATUS_OK);
    check_true("pay: dùng lại mã giao dịch", strstr(link.url, "vnp_TxnRef=2-1700000000&") != NULL);
    check_true("pay: IP mặc định", strstr(link.url, "vnp_IpAddr=127.0.0.1&") != NULL);
    check_int("pay: không thêm giao dịch", count_rows("SELECT COUNT(*) FROM payments WHERE order_id = 2"), 1);

    // Đơn đổi vé trả thêm tiền cũng thanh toán được
    check_status("pay: đơn CHANGE", payment_create_link(ME, ORDER_CHANGE, "1.2.3.4", &link), STATUS_OK);
    check_true("pay: số tiền đơn CHANGE", strstr(link.url, "vnp_Amount=35000000&") != NULL);

    // Các trường hợp bị từ chối, và không đổi gì
    check_status("pay: đơn PAID", payment_create_link(ME, ORDER_PAID, "1.2.3.4", &link), STATUS_ORDER_STATE_INVALID);
    check_status("pay: đơn VERIFYING", payment_create_link(ME, ORDER_VERIFYING, "1.2.3.4", &link),
                 STATUS_ORDER_STATE_INVALID);
    check_status("pay: đơn EXPIRED", payment_create_link(ME, ORDER_EXPIRED, "1.2.3.4", &link), STATUS_ORDER_EXPIRED);
    check_status("pay: quá hạn giữ ghế", payment_create_link(ME, ORDER_PAST_HOLD, "1.2.3.4", &link), STATUS_ORDER_EXPIRED);
    order_status(ORDER_PAST_HOLD, state, sizeof(state));
    check_text("pay: quá hạn vẫn HOLD", state, "HOLD");
    check_status("pay: đơn người khác", payment_create_link(ME, ORDER_OTHER, "1.2.3.4", &link), STATUS_ORDER_NOT_FOUND);
    order_status(ORDER_OTHER, state, sizeof(state));
    check_int("pay: đơn người khác không có giao dịch", count_rows("SELECT COUNT(*) FROM payments WHERE order_id = 7"), 0);
    check_status("pay: không tồn tại", payment_create_link(ME, 9999, "1.2.3.4", &link), STATUS_ORDER_NOT_FOUND);
}

// Khách tự hủy đơn chưa trả tiền. Chạy sau test_pay: ORDER_HOLD, ORDER_PENDING, ORDER_CHANGE đều đã có link.
static void test_cancel_order(void) {
    char state[ORDER_STATUS_SIZE];
    check_status("cancel_order: đơn người khác", booking_cancel_order(ME, ORDER_OTHER), STATUS_ORDER_NOT_FOUND);
    check_status("cancel_order: không tồn tại", booking_cancel_order(ME, 9999), STATUS_ORDER_NOT_FOUND);
    check_status("cancel_order: đơn PAID", booking_cancel_order(ME, ORDER_PAID), STATUS_ORDER_STATE_INVALID);
    check_status("cancel_order: đơn VERIFYING", booking_cancel_order(ME, ORDER_VERIFYING), STATUS_ORDER_STATE_INVALID);
    check_status("cancel_order: đơn EXPIRED", booking_cancel_order(ME, ORDER_EXPIRED), STATUS_ORDER_EXPIRED);
    check_status("cancel_order: quá hạn giữ ghế", booking_cancel_order(ME, ORDER_PAST_HOLD), STATUS_ORDER_EXPIRED);

    // Ghế 1 của đơn này được nhả, ghế 2 của đơn khác vẫn giữ
    run_sql(db_get(), "INSERT INTO airlines VALUES ('VN', 'Vietnam Airlines');"
                      "INSERT INTO airports VALUES ('HAN', 'Noi Bai', 'Ha Noi'), ('SGN', 'Tan Son Nhat', 'TP HCM');"
                      "INSERT INTO flights (id, airline_code, flight_no, origin, destination, depart_at, arrive_at, status) "
                      "VALUES (1, 'VN', 'VN100', 'HAN', 'SGN', 9999990000, 9999999999, 'SCHEDULED');"
                      "INSERT INTO seats (id, flight_id, seat_no, seat_class, status, hold_order_id) VALUES "
                      "(1, 1, '1A', 'ECONOMY', 'HELD', 2), (2, 1, '1B', 'ECONOMY', 'HELD', 8);"
                      "INSERT INTO passengers (id, booking_id, full_name) VALUES (901, 2, 'Khach A'), (902, 8, 'Khach B');"
                      "INSERT INTO order_items (order_id, passenger_id, flight_id, seat_id, seat_class, fare_price) VALUES "
                      "(2, 901, 1, 1, 'ECONOMY', 1000000), (8, 902, 1, 2, 'ECONOMY', 1000000)");
    check_status("cancel_order: đơn đã có link", booking_cancel_order(ME, ORDER_PENDING), STATUS_OK);
    order_status(ORDER_PENDING, state, sizeof(state));
    check_text("cancel_order: đơn thành EXPIRED", state, "EXPIRED");
    check_int("cancel_order: nhả ghế của đơn", count_rows("SELECT COUNT(*) FROM seats WHERE id = 1 AND status = 'AVAILABLE'"), 1);
    check_int("cancel_order: không đụng ghế đơn khác", count_rows("SELECT COUNT(*) FROM seats WHERE id = 2 AND status = 'HELD'"), 1);
    check_int("cancel_order: còn hỏi VNPAY sau hạn của link",
              count_rows("SELECT COUNT(*) FROM orders WHERE id = 2 AND verify_deadline > hold_expires_at"), 1);
    check_status("cancel_order: lần hai", booking_cancel_order(ME, ORDER_PENDING), STATUS_ORDER_EXPIRED);
    payment_link_t link;
    check_status("cancel_order: đơn đã hủy không trả tiền được", payment_create_link(ME, ORDER_PENDING, "", &link), STATUS_ORDER_EXPIRED);

    run_sql(db_get(), "UPDATE orders SET status = 'HOLD' WHERE id = 1");
    check_status("cancel_order: đơn chưa có link", booking_cancel_order(ME, ORDER_HOLD), STATUS_OK);
    check_int("cancel_order: chưa có link thì không hỏi VNPAY",
              count_rows("SELECT COUNT(*) FROM orders WHERE id = 1 AND status = 'EXPIRED' AND verify_deadline IS NULL"), 1);

    booking_summary_t bookings[16];
    size_t count = 0;
    check_status("BOOKINGS sau khi hủy đơn", booking_list(ME, bookings, 16, &count), STATUS_OK);
    int cancelled = 0;
    for (size_t i = 0; i < count; i++) cancelled += strcmp(bookings[i].latest_order_status, "CANCELLED") == 0;
    check_int("BOOKINGS: hai đơn khách tự hủy là CANCELLED, đơn hết hạn thì không", cancelled, 2);
}

int main(void) {
    create_fixture();
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        return 1;
    }
    test_get_order();
    test_build_url();
    test_pay();
    test_cancel_order();

    if (failures == 0) {
        printf("test_payment: tất cả đạt\n");
        return 0;
    }
    printf("test_payment: %d lỗi\n", failures);
    return 1;
}
