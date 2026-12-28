#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sqlite3.h>
#include "db.h"
#include "notify.h"

// Kiểm thử NOTIFICATIONS và MARK_READ (docs/protocol.md mục 7.5) trên database thật tạo từ db/schema.sql.
// Chạy từ thư mục gốc của dự án: make test

#define TEST_DB_PATH "build/test_notify.db"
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

// Thông báo 1 (cũ nhất) .. 3 của ME, 4 của OTHER_USER. Thông báo 2 đã đọc.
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
    run_sql(db, "INSERT INTO notifications (id, user_id, kind, message, created_at, read_at) VALUES "
                "(1, 1, 'ORDER', 'Đơn 55 đã thanh toán', 100, NULL),"
                "(2, 1, 'TICKET', 'Đã cấp vé', 200, 250),"
                "(3, 1, 'FLIGHT', 'Chuyến VJ123 trễ', 300, NULL),"
                "(4, 2, 'REFUND', 'Đã hoàn tiền', 400, NULL)");
    sqlite3_close(db);
}

static long long read_at_of(int notification_id) {
    sqlite3 *db = db_get();
    sqlite3_stmt *stmt = NULL;
    sqlite3_prepare_v2(db, "SELECT COALESCE(read_at, -1) FROM notifications WHERE id = ?1", -1, &stmt, NULL);
    sqlite3_bind_int(stmt, 1, notification_id);
    sqlite3_step(stmt);
    long long value = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    return value;
}

static void test_list(void) {
    notification_info_t rows[10];
    size_t count = 0;
    check_status("list: tất cả", notify_list(ME, false, rows, 10, &count), STATUS_OK);
    check_int("list: số dòng", (long long)count, 3);
    check_int("list: mới nhất trước", rows[0].notification_id, 3);
    check_text("list: loại", rows[0].kind, "FLIGHT");
    check_int("list: giờ tạo", rows[0].created_at, 300);
    check_true("list: tin chưa đọc", !rows[0].is_read);
    check_text("list: nội dung", rows[0].message, "Chuyến VJ123 trễ");
    check_int("list: tin cũ nhất", rows[2].notification_id, 1);
    check_true("list: tin đã đọc", rows[1].is_read);

    check_status("list: chỉ chưa đọc", notify_list(ME, true, rows, 10, &count), STATUS_OK);
    check_int("list: chưa đọc có 2 dòng", (long long)count, 2);
    check_int("list: chưa đọc, mới nhất", rows[0].notification_id, 3);
    check_int("list: chưa đọc, cũ hơn", rows[1].notification_id, 1);

    check_status("list: giới hạn dòng", notify_list(ME, false, rows, 2, &count), STATUS_OK);
    check_int("list: giới hạn còn 2 dòng", (long long)count, 2);

    check_status("list: người khác", notify_list(OTHER_USER, false, rows, 10, &count), STATUS_OK);
    check_int("list: người khác chỉ thấy tin của mình", (long long)count, 1);
    check_int("list: tin của người khác", rows[0].notification_id, 4);

    check_status("list: người dùng chưa có tin", notify_list(99, false, rows, 10, &count), STATUS_OK);
    check_int("list: rỗng", (long long)count, 0);
}

static void test_mark_read(void) {
    check_status("read: tin chưa đọc", notify_mark_read(ME, 1, 1000), STATUS_OK);
    check_int("read: ghi giờ đọc", read_at_of(1), 1000);
    check_status("read: đọc lại", notify_mark_read(ME, 1, 2000), STATUS_OK);
    check_int("read: giữ giờ đọc đầu tiên", read_at_of(1), 1000);
    check_status("read: tin đã đọc từ trước", notify_mark_read(ME, 2, 3000), STATUS_OK);
    check_int("read: giữ giờ đọc cũ", read_at_of(2), 250);
    check_status("read: tin của người khác", notify_mark_read(ME, 4, 1000), STATUS_NOTIFICATION_NOT_FOUND);
    check_int("read: tin của người khác không đổi", read_at_of(4), -1);
    check_status("read: không tồn tại", notify_mark_read(ME, 999, 1000), STATUS_NOTIFICATION_NOT_FOUND);

    notification_info_t rows[10];
    size_t count = 0;
    notify_list(ME, true, rows, 10, &count);
    check_int("read: còn 1 tin chưa đọc", (long long)count, 1);
    check_int("read: tin chưa đọc còn lại", rows[0].notification_id, 3);
}

// Đặt chỗ AAAAA1 của ME có vé trên chuyến 1 và 2, AAAAA2 của ME cũng trên chuyến 2, BBBBB1 của OTHER_USER trên chuyến 1
static void test_booking_code(void) {
    sqlite3 *db = db_get();
    run_sql(db, "PRAGMA foreign_keys = OFF;"
                "INSERT INTO bookings (id, code, user_id, trip_type, contact_email, created_at) VALUES "
                "(1, 'AAAAA1', 1, 'ROUND_TRIP', 'a@x.vn', 1), (2, 'AAAAA2', 1, 'ONE_WAY', 'a@x.vn', 1),"
                "(3, 'BBBBB1', 2, 'ONE_WAY', 'b@x.vn', 1);"
                "INSERT INTO orders (id, booking_id, kind, status, amount, hold_expires_at, created_at, updated_at) VALUES "
                "(1, 1, 'BOOKING', 'PAID', 1, 1, 1, 1), (2, 2, 'BOOKING', 'PAID', 1, 1, 1, 1), (3, 3, 'BOOKING', 'PAID', 1, 1, 1, 1);"
                "INSERT INTO order_items (id, order_id, passenger_id, flight_id, seat_id, seat_class, fare_price) VALUES "
                "(1, 1, 1, 1, 1, 'ECONOMY', 1), (2, 1, 1, 2, 2, 'ECONOMY', 1), (3, 2, 2, 2, 3, 'ECONOMY', 1), (4, 3, 3, 1, 4, 'ECONOMY', 1);"
                "INSERT INTO tickets (id, ticket_no, order_item_id, seat_id, issued_at, updated_at) VALUES "
                "(1, '7380000000001', 1, 1, 1, 1), (2, '7380000000002', 2, 2, 1, 1), (3, '7380000000003', 3, 3, 1, 1),"
                "(4, '7380000000004', 4, 4, 1, 1);"
                "DELETE FROM notifications");
    int64_t id = 0;
    check_status("mã: theo vé", notify_create(db, ME, "REFUND", "Vé đã được hoàn", 0, 3, 600, &id), STATUS_OK);
    check_status("mã: theo chuyến", notify_create(db, ME, "FLIGHT", "Chuyến 1 trễ", 1, 0, 500, &id), STATUS_OK);
    check_status("mã: hai đặt chỗ", notify_create(db, ME, "FLIGHT", "Chuyến 2 trễ", 2, 0, 400, &id), STATUS_OK);
    check_status("mã: theo nội dung", notify_create(db, ME, "ORDER", "Đặt chỗ (mã đặt chỗ AAAAA1) đã hết hạn", 0, 0, 300, &id), STATUS_OK);
    check_status("mã: của người khác", notify_create(db, ME, "ORDER", "Đặt chỗ (mã đặt chỗ BBBBB1) đã hết hạn", 0, 0, 200, &id), STATUS_OK);
    check_status("mã: không gắn gì", notify_create(db, ME, "ACCOUNT", "Đã đổi mật khẩu", 0, 0, 100, &id), STATUS_OK);
    run_sql(db, "PRAGMA foreign_keys = ON");

    notification_info_t rows[10];
    size_t count = 0;
    check_status("mã: đọc danh sách", notify_list(ME, false, rows, 10, &count), STATUS_OK);
    check_int("mã: không nhân đôi dòng", (long long)count, 6);
    if (count != 6) return;
    check_text("mã: theo vé", rows[0].booking_code, "AAAAA2");
    check_text("mã: theo chuyến, chỉ tính đặt chỗ của mình", rows[1].booking_code, "AAAAA1");
    check_text("mã: nhiều đặt chỗ trên chuyến thì để trống", rows[2].booking_code, "");
    check_text("mã: theo nội dung", rows[3].booking_code, "AAAAA1");
    check_text("mã: không lộ đặt chỗ của người khác", rows[4].booking_code, "");
    check_text("mã: không gắn gì", rows[5].booking_code, "");
}

int main(void) {
    create_fixture();
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        return 1;
    }
    test_list();
    test_mark_read();
    test_booking_code();

    if (failures == 0) {
        printf("test_notify: tất cả đạt\n");
        return 0;
    }
    printf("test_notify: %d lỗi\n", failures);
    return 1;
}
