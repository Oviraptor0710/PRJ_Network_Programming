#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sqlite3.h>
#include "booking.h"
#include "db.h"

// Kiểm thử chốt đơn sau khi biết kết quả thanh toán (booking_mark_paid, booking_close_unpaid) trên database thật
// tạo từ db/schema.sql. Chạy từ thư mục gốc của dự án: make test

#define TEST_DB_PATH "build/test_settle.db"
#define SCHEMA_PATH "db/schema.sql"
#define AMOUNT 1000000

// Mỗi đơn giữ đúng một ghế cùng số thứ tự (đơn n giữ ghế n, dòng hàng n)
enum { VERIFYING_PAID = 1, PENDING_PAID = 2, EXPIRED_ORDER = 3, OLD_PAID = 4, CHANGE_ORDER = 5, VERIFYING_FAILED = 6,
       PENDING_EXPIRED = 7, PAID_ORDER = 8, VERIFYING_ROLLBACK = 9, CHANGE_FAILED = 10, CHANGE_EXPIRED = 11 };

static int failures = 0;

static void check_true(const char *name, bool condition) {
    if (!condition) {
        printf("FAIL %s\n", name);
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

static void add_order(sqlite3 *db, int id, const char *kind, const char *status, const char *seat_status,
                      const char *replaces_ticket) {
    char hold[16];
    if (strcmp(seat_status, "HELD") == 0) snprintf(hold, sizeof(hold), "%d", id);
    else snprintf(hold, sizeof(hold), "NULL");
    char sql[2048];
    snprintf(sql, sizeof(sql),
             "INSERT INTO bookings (id, code, user_id, trip_type, contact_email, created_at) "
             "VALUES (%d, 'BK%04d', 1, 'ONE_WAY', 'a@x.vn', 1);"
             "INSERT INTO passengers (id, booking_id, full_name) VALUES (%d, %d, 'Khach %d');"
             "INSERT INTO orders (id, booking_id, kind, status, amount, hold_expires_at, created_at, updated_at) "
             "VALUES (%d, %d, '%s', '%s', %d, %ld, 1, 1);"
             "INSERT INTO seats (id, flight_id, seat_no, seat_class, status, hold_order_id) "
             "VALUES (%d, 1, '1%c', 'ECONOMY', '%s', %s);"
             "INSERT INTO order_items (id, order_id, passenger_id, flight_id, seat_id, seat_class, fare_price, replaces_ticket_id) "
             "VALUES (%d, %d, %d, 1, %d, 'ECONOMY', %d, %s)",
             id, id, id, id, id, id, id, kind, status, AMOUNT, (long)time(NULL) + 900, id, 'A' + id, seat_status, hold,
             id, id, id, id, AMOUNT, replaces_ticket);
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
                "('nguoi_dung', 'a@x.vn', x'00', x'00', 1)");
    run_sql(db, "INSERT INTO airlines VALUES ('VN', 'Vietnam Airlines')");
    run_sql(db, "INSERT INTO airports VALUES ('HAN', 'Noi Bai', 'Ha Noi'), ('SGN', 'Tan Son Nhat', 'TP HCM')");
    char sql[256];
    long now = (long)time(NULL);
    snprintf(sql, sizeof(sql),
             "INSERT INTO flights (id, airline_code, flight_no, origin, destination, depart_at, arrive_at, status) "
             "VALUES (1, 'VN', 'VN100', 'HAN', 'SGN', %ld, %ld, 'SCHEDULED')", now + 86400, now + 93600);
    run_sql(db, sql);

    add_order(db, VERIFYING_PAID, "BOOKING", "VERIFYING", "HELD", "NULL");
    add_order(db, PENDING_PAID, "BOOKING", "PENDING_PAYMENT", "HELD", "NULL");
    add_order(db, EXPIRED_ORDER, "BOOKING", "EXPIRED", "AVAILABLE", "NULL");
    add_order(db, OLD_PAID, "BOOKING", "PAID", "SOLD", "NULL");
    run_sql(db, "INSERT INTO tickets (id, ticket_no, order_item_id, seat_id, status, issued_at, updated_at) "
                "VALUES (1, '1111111111111', 4, 4, 'ISSUED', 1, 1)");
    add_order(db, CHANGE_ORDER, "CHANGE", "VERIFYING", "HELD", "1");
    add_order(db, VERIFYING_FAILED, "BOOKING", "VERIFYING", "HELD", "NULL");
    add_order(db, PENDING_EXPIRED, "BOOKING", "PENDING_PAYMENT", "HELD", "NULL");
    add_order(db, PAID_ORDER, "BOOKING", "PAID", "SOLD", "NULL");
    add_order(db, VERIFYING_ROLLBACK, "BOOKING", "VERIFYING", "HELD", "NULL");
    // Vé 2 (của đơn PAID_ORDER) đang có đơn đổi chờ trả phí
    run_sql(db, "INSERT INTO tickets (id, ticket_no, order_item_id, seat_id, status, issued_at, updated_at) "
                "VALUES (2, '2222222222222', 8, 8, 'ISSUED', 1, 1)");
    add_order(db, CHANGE_FAILED, "CHANGE", "VERIFYING", "HELD", "2");
    add_order(db, CHANGE_EXPIRED, "CHANGE", "VERIFYING", "HELD", "2");
    sqlite3_close(db);
}

static long long query_int(const char *sql) {
    sqlite3_stmt *stmt = NULL;
    sqlite3_prepare_v2(db_get(), sql, -1, &stmt, NULL);
    sqlite3_step(stmt);
    long long value = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    return value;
}

static void query_text(const char *sql, char *out, size_t out_size) {
    sqlite3_stmt *stmt = NULL;
    snprintf(out, out_size, "?");
    sqlite3_prepare_v2(db_get(), sql, -1, &stmt, NULL);
    if (sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_text(stmt, 0) != NULL) {
        snprintf(out, out_size, "%s", (const char *)sqlite3_column_text(stmt, 0));
    }
    sqlite3_finalize(stmt);
}

static void check_order_and_seat(const char *name, int id, const char *expected_order, const char *expected_seat) {
    char sql[128], state[32], label[96];
    snprintf(sql, sizeof(sql), "SELECT status FROM orders WHERE id = %d", id);
    query_text(sql, state, sizeof(state));
    snprintf(label, sizeof(label), "%s: trạng thái đơn", name);
    check_text(label, state, expected_order);
    snprintf(sql, sizeof(sql), "SELECT status FROM seats WHERE id = %d", id);
    query_text(sql, state, sizeof(state));
    snprintf(label, sizeof(label), "%s: trạng thái ghế", name);
    check_text(label, state, expected_seat);
}

static long long ticket_count(int order_item_id) {
    char sql[128];
    snprintf(sql, sizeof(sql), "SELECT COUNT(*) FROM tickets WHERE order_item_id = %d", order_item_id);
    return query_int(sql);
}

static void test_mark_paid(void) {
    settled_order_t settled;
    int64_t now = (int64_t)time(NULL);

    check_int("mark_paid đơn VERIFYING", booking_mark_paid(db_get(), VERIFYING_PAID, now, &settled), STATUS_OK);
    check_order_and_seat("VERIFYING đã trả", VERIFYING_PAID, "PAID", "SOLD");
    check_int("VERIFYING đã trả: một vé", ticket_count(VERIFYING_PAID), 1);
    check_int("kết quả: số vé", settled.ticket_count, 1);
    check_int("kết quả: chủ đơn", settled.user_id, 1);
    check_text("kết quả: mã đặt chỗ", settled.booking_code, "BK0001");
    char text[600];
    char sql[128];
    snprintf(sql, sizeof(sql), "SELECT kind FROM notifications WHERE id = %lld", (long long)settled.notification_id);
    query_text(sql, text, sizeof(text));
    check_text("thông báo TICKET được lưu", text, "TICKET");
    query_text("SELECT length(ticket_no) FROM tickets WHERE order_item_id = 1", text, sizeof(text));
    check_text("số vé có 13 chữ số", text, "13");

    check_int("mark_paid đơn PENDING_PAYMENT", booking_mark_paid(db_get(), PENDING_PAID, now, &settled), STATUS_OK);
    check_order_and_seat("PENDING_PAYMENT đã trả", PENDING_PAID, "PAID", "SOLD");

    check_int("mark_paid đơn EXPIRED bị từ chối", booking_mark_paid(db_get(), EXPIRED_ORDER, now, &settled),
              STATUS_ORDER_STATE_INVALID);
    check_order_and_seat("EXPIRED không đổi", EXPIRED_ORDER, "EXPIRED", "AVAILABLE");
    check_int("EXPIRED không có vé", ticket_count(EXPIRED_ORDER), 0);

    check_int("mark_paid lần hai bị từ chối", booking_mark_paid(db_get(), VERIFYING_PAID, now, &settled),
              STATUS_ORDER_STATE_INVALID);
    check_int("mark_paid lần hai không cấp thêm vé", ticket_count(VERIFYING_PAID), 1);

    // Đơn đổi vé: vé mới được cấp, vé cũ thành EXCHANGED trỏ tới vé mới, ghế cũ được nhả
    check_int("mark_paid đơn đổi vé", booking_mark_paid(db_get(), CHANGE_ORDER, now, &settled), STATUS_OK);
    check_order_and_seat("đơn đổi vé", CHANGE_ORDER, "PAID", "SOLD");
    check_int("đơn đổi vé: vé cũ EXCHANGED trỏ tới vé mới",
              query_int("SELECT COUNT(*) FROM tickets WHERE id = 1 AND status = 'EXCHANGED' "
                        "AND exchanged_to = (SELECT id FROM tickets WHERE order_item_id = 5)"), 1);
    query_text("SELECT status FROM seats WHERE id = 4", text, sizeof(text));
    check_text("đơn đổi vé: ghế cũ được nhả", text, "AVAILABLE");

    // Hoàn tác transaction thì đơn, ghế và vé trở lại như cũ
    run_sql(db_get(), "BEGIN IMMEDIATE");
    check_int("mark_paid trong transaction", booking_mark_paid(db_get(), VERIFYING_ROLLBACK, now, &settled), STATUS_OK);
    run_sql(db_get(), "ROLLBACK");
    check_order_and_seat("ROLLBACK hoàn tác mark_paid", VERIFYING_ROLLBACK, "VERIFYING", "HELD");
    check_int("ROLLBACK: không có vé", ticket_count(VERIFYING_ROLLBACK), 0);
}

static void test_close_unpaid(void) {
    settled_order_t settled;
    int64_t now = (int64_t)time(NULL);

    check_int("close_unpaid với trạng thái cuối sai", booking_close_unpaid(db_get(), VERIFYING_FAILED, "PAID", now, &settled),
              STATUS_INVALID_VALUE);
    check_order_and_seat("trạng thái cuối sai: đơn không đổi", VERIFYING_FAILED, "VERIFYING", "HELD");

    check_int("close_unpaid FAILED", booking_close_unpaid(db_get(), VERIFYING_FAILED, "FAILED", now, &settled), STATUS_OK);
    check_order_and_seat("đơn FAILED", VERIFYING_FAILED, "FAILED", "AVAILABLE");
    check_int("FAILED: không có vé", ticket_count(VERIFYING_FAILED), 0);
    check_int("FAILED: số vé trong kết quả", settled.ticket_count, 0);
    char text[600];
    char sql[128];
    snprintf(sql, sizeof(sql), "SELECT kind FROM notifications WHERE id = %lld", (long long)settled.notification_id);
    query_text(sql, text, sizeof(text));
    check_text("thông báo ORDER được lưu", text, "ORDER");
    check_true("lời nhắn nói thanh toán không thành công", strstr(settled.message, "không thành công") != NULL);

    check_int("close_unpaid EXPIRED", booking_close_unpaid(db_get(), PENDING_EXPIRED, "EXPIRED", now, &settled), STATUS_OK);
    check_order_and_seat("đơn EXPIRED", PENDING_EXPIRED, "EXPIRED", "AVAILABLE");
    check_true("lời nhắn nói đơn hết hạn", strstr(settled.message, "hết hạn") != NULL);
    check_true("đơn đặt mới: lời nhắn nói ghế đã được nhả", strstr(settled.message, "ghế đã được nhả") != NULL);

    // Đơn đổi vé không thành: vé cũ không đổi, và lời nhắn phải nói như vậy
    check_int("close_unpaid FAILED đơn đổi vé", booking_close_unpaid(db_get(), CHANGE_FAILED, "FAILED", now, &settled), STATUS_OK);
    check_order_and_seat("đơn đổi vé FAILED", CHANGE_FAILED, "FAILED", "AVAILABLE");
    check_true("đổi vé thất bại: lời nhắn", strstr(settled.message, "Đổi vé sang chuyến") != NULL
               && strstr(settled.message, "không thành công, vé cũ vẫn giữ nguyên") != NULL
               && strstr(settled.message, "mã đặt chỗ BK0010") != NULL);
    check_int("close_unpaid EXPIRED đơn đổi vé", booking_close_unpaid(db_get(), CHANGE_EXPIRED, "EXPIRED", now, &settled), STATUS_OK);
    check_true("đổi vé hết hạn: lời nhắn", strstr(settled.message, "hết hạn thanh toán, vé cũ vẫn giữ nguyên") != NULL);
    check_int("đổi vé không thành: vé cũ vẫn ISSUED",
              query_int("SELECT COUNT(*) FROM tickets WHERE id = 2 AND status = 'ISSUED'"), 1);

    check_int("close_unpaid đơn đã PAID bị từ chối", booking_close_unpaid(db_get(), PAID_ORDER, "FAILED", now, &settled),
              STATUS_ORDER_STATE_INVALID);
    check_order_and_seat("đơn PAID không đổi", PAID_ORDER, "PAID", "SOLD");
    check_int("close_unpaid lần hai bị từ chối", booking_close_unpaid(db_get(), VERIFYING_FAILED, "FAILED", now, &settled),
              STATUS_ORDER_STATE_INVALID);
}

int main(void) {
    create_fixture();
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        return 1;
    }
    test_mark_paid();
    test_close_unpaid();

    if (failures == 0) {
        printf("test_settle: tất cả đạt\n");
        return 0;
    }
    printf("test_settle: %d lỗi\n", failures);
    return 1;
}
