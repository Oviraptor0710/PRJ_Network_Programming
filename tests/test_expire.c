#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sqlite3.h>
#include "booking.h"
#include "db.h"

// Kiểm thử việc nền hết hạn đơn và nhả ghế (booking_expire_orders) trên database thật tạo từ db/schema.sql.
// Chạy từ thư mục gốc của dự án: make test

#define TEST_DB_PATH "build/test_expire.db"
#define SCHEMA_PATH "db/schema.sql"

enum { ME = 1 };
// Mỗi đơn giữ đúng một ghế cùng số thứ tự (đơn n giữ ghế n)
enum { ORDER_HOLD_PAST = 1, ORDER_HOLD_FUTURE = 2, ORDER_PENDING_PAST = 3, ORDER_VERIFY_PAST = 4,
       ORDER_VERIFY_FUTURE = 5, ORDER_PAID = 6 };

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

// Đơn có một hành khách, một dòng hàng và một ghế. verify_deadline = 0: để trống.
static void add_order(sqlite3 *db, int id, const char *status, long hold_expires_at, long verify_deadline,
                      const char *seat_status) {
    char sql[1024];
    char deadline[32];
    char hold_order[32];
    if (verify_deadline > 0) snprintf(deadline, sizeof(deadline), "%ld", verify_deadline);
    else snprintf(deadline, sizeof(deadline), "NULL");
    if (strcmp(seat_status, "HELD") == 0) snprintf(hold_order, sizeof(hold_order), "%d", id);
    else snprintf(hold_order, sizeof(hold_order), "NULL");
    snprintf(sql, sizeof(sql),
             "INSERT INTO bookings (id, code, user_id, trip_type, contact_email, created_at) "
             "VALUES (%d, 'BK000%d', %d, 'ONE_WAY', 'a@x.vn', 1);"
             "INSERT INTO passengers (id, booking_id, full_name) VALUES (%d, %d, 'Khach %d');"
             "INSERT INTO orders (id, booking_id, kind, status, amount, hold_expires_at, verify_deadline, created_at, updated_at) "
             "VALUES (%d, %d, 'BOOKING', '%s', 1000000, %ld, %s, 1, 1);"
             "INSERT INTO seats (id, flight_id, seat_no, seat_class, status, hold_order_id) "
             "VALUES (%d, 1, '1%c', 'ECONOMY', '%s', %s);"
             "INSERT INTO order_items (order_id, passenger_id, flight_id, seat_id, seat_class, fare_price) "
             "VALUES (%d, %d, 1, %d, 'ECONOMY', 1000000)",
             id, id, ME, id, id, id, id, id, status, hold_expires_at, deadline, id, 'A' + id, seat_status,
             hold_order, id, id, id);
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
    long now = (long)time(NULL);
    char sql[256];
    snprintf(sql, sizeof(sql),
             "INSERT INTO flights (id, airline_code, flight_no, origin, destination, depart_at, arrive_at, status) "
             "VALUES (1, 'VN', 'VN100', 'HAN', 'SGN', %ld, %ld, 'SCHEDULED')", now + 86400, now + 93600);
    run_sql(db, sql);

    add_order(db, ORDER_HOLD_PAST, "HOLD", now - 10, 0, "HELD");
    add_order(db, ORDER_HOLD_FUTURE, "HOLD", now + 900, 0, "HELD");
    add_order(db, ORDER_PENDING_PAST, "PENDING_PAYMENT", now - 10, 0, "HELD");
    add_order(db, ORDER_VERIFY_PAST, "VERIFYING", now - 1000, now - 10, "HELD");
    add_order(db, ORDER_VERIFY_FUTURE, "VERIFYING", now - 10, now + 500, "HELD");
    add_order(db, ORDER_PAID, "PAID", now - 10, 0, "SOLD");
    sqlite3_close(db);
}

static long long query_int(const char *sql) {
    sqlite3 *db = db_get();
    sqlite3_stmt *stmt = NULL;
    sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    sqlite3_step(stmt);
    long long value = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    return value;
}

static void order_status(int order_id, char *out, size_t out_size) {
    order_info_t order;
    if (booking_get_order(ME, order_id, &order) != STATUS_OK) {
        snprintf(out, out_size, "?");
        return;
    }
    snprintf(out, out_size, "%s", order.status);
}

static void seat_status(int seat_id, char *out, size_t out_size) {
    sqlite3_stmt *stmt = NULL;
    sqlite3_prepare_v2(db_get(), "SELECT status FROM seats WHERE id = ?1", -1, &stmt, NULL);
    sqlite3_bind_int(stmt, 1, seat_id);
    snprintf(out, out_size, "?");
    if (sqlite3_step(stmt) == SQLITE_ROW) snprintf(out, out_size, "%s", (const char *)sqlite3_column_text(stmt, 0));
    sqlite3_finalize(stmt);
}

static void check_order_and_seat(const char *name, int id, const char *expected_order, const char *expected_seat) {
    char state[32];
    char label[96];
    order_status(id, state, sizeof(state));
    snprintf(label, sizeof(label), "%s: trạng thái đơn", name);
    check_text(label, state, expected_order);
    seat_status(id, state, sizeof(state));
    snprintf(label, sizeof(label), "%s: trạng thái ghế", name);
    check_text(label, state, expected_seat);
}

int main(void) {
    create_fixture();
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        return 1;
    }

    booking_expire_orders();

    check_order_and_seat("HOLD quá hạn", ORDER_HOLD_PAST, "EXPIRED", "AVAILABLE");
    check_order_and_seat("HOLD còn hạn", ORDER_HOLD_FUTURE, "HOLD", "HELD");
    check_order_and_seat("PENDING_PAYMENT quá hạn vẫn giữ ghế", ORDER_PENDING_PAST, "VERIFYING", "HELD");
    check_order_and_seat("VERIFYING quá hạn xác minh", ORDER_VERIFY_PAST, "EXPIRED", "AVAILABLE");
    check_order_and_seat("VERIFYING còn hạn xác minh", ORDER_VERIFY_FUTURE, "VERIFYING", "HELD");
    check_order_and_seat("PAID không đổi", ORDER_PAID, "PAID", "SOLD");

    long long deadline = query_int("SELECT verify_deadline FROM orders WHERE id = 3");
    long long now = (long long)time(NULL);
    check_true("hạn xác minh đặt sau hold_seconds", deadline > now + 800 && deadline <= now + 900);
    check_int("hold_order_id được xóa khi nhả ghế",
              query_int("SELECT COUNT(*) FROM seats WHERE id IN (1, 4) AND hold_order_id IS NOT NULL"), 0);
    check_int("hai thông báo ORDER cho hai đơn EXPIRED",
              query_int("SELECT COUNT(*) FROM notifications WHERE user_id = 1 AND kind = 'ORDER'"), 2);

    // Chạy lại không đổi gì thêm (idempotent)
    booking_expire_orders();
    check_int("chạy lại không thêm thông báo",
              query_int("SELECT COUNT(*) FROM notifications WHERE kind = 'ORDER'"), 2);
    check_order_and_seat("chạy lại: PENDING_PAYMENT cũ", ORDER_PENDING_PAST, "VERIFYING", "HELD");

    // Hết hạn xác minh thì đơn VERIFYING chuyển EXPIRED ở lần quét sau
    run_sql(db_get(), "UPDATE orders SET verify_deadline = 1 WHERE id = 3");
    booking_expire_orders();
    check_order_and_seat("VERIFYING từ PENDING_PAYMENT hết hạn xác minh", ORDER_PENDING_PAST, "EXPIRED", "AVAILABLE");

    if (failures == 0) {
        printf("test_expire: tất cả đạt\n");
        return 0;
    }
    printf("test_expire: %d lỗi\n", failures);
    return 1;
}
