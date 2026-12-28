// include guard
#ifndef TESTS_FIXTURE_H
#define TESTS_FIXTURE_H

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sqlite3.h>
#include "db.h"

// Phần dùng chung của các test cần database thật: kiểm tra giá trị, chạy SQL, tạo database mẫu từ db/schema.sql
// với một người dùng, một chuyến bay và hàm thêm đơn. Chạy từ thư mục gốc dự án (make test).

#define SCHEMA_PATH "db/schema.sql"
#define FIXTURE_AMOUNT 1000000

static int failures = 0;

__attribute__((unused)) static void check_true(const char *name, bool condition) {
    if (!condition) {
        printf("FAIL %s\n", name);
        failures++;
    }
}

__attribute__((unused)) static void check_int(const char *name, long long actual, long long expected) {
    if (actual != expected) {
        printf("FAIL %s: nhận %lld, cần %lld\n", name, actual, expected);
        failures++;
    }
}

__attribute__((unused)) static void check_text(const char *name, const char *actual, const char *expected) {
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

__attribute__((unused)) static long long query_int(const char *sql) {
    sqlite3_stmt *stmt = NULL;
    sqlite3_prepare_v2(db_get(), sql, -1, &stmt, NULL);
    sqlite3_step(stmt);
    long long value = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);
    return value;
}

__attribute__((unused)) static void query_text(const char *sql, char *out, size_t out_size) {
    sqlite3_stmt *stmt = NULL;
    snprintf(out, out_size, "?");
    sqlite3_prepare_v2(db_get(), sql, -1, &stmt, NULL);
    if (sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_text(stmt, 0) != NULL) {
        snprintf(out, out_size, "%s", (const char *)sqlite3_column_text(stmt, 0));
    }
    sqlite3_finalize(stmt);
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

// Tạo database mới ở path: người dùng 1 (a@x.vn), hãng VN, hai sân bay, chuyến 1 (bay sau 24 giờ).
static void fixture_create(const char *path) {
    // Xóa cả file WAL: file WAL cũ còn sót sẽ bị SQLite đọc lẫn vào database mới
    char extra_path[256];
    remove(path);
    snprintf(extra_path, sizeof(extra_path), "%s-wal", path);
    remove(extra_path);
    snprintf(extra_path, sizeof(extra_path), "%s-shm", path);
    remove(extra_path);
    sqlite3 *db = NULL;
    if (sqlite3_open(path, &db) != SQLITE_OK) {
        printf("không tạo được %s\n", path);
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
    sqlite3_close(db);
}

// Đơn id có một đặt chỗ, một hành khách, một ghế (id) và một dòng hàng; payment_status NULL: chưa có giao dịch,
// còn lại giao dịch có mã "<id>-1700000000" tiền FIXTURE_AMOUNT.
__attribute__((unused)) static void fixture_add_order(sqlite3 *db, int id, const char *order_status, const char *seat_status,
                              const char *payment_status) {
    char sql[2048], hold[16];
    if (strcmp(seat_status, "HELD") == 0) snprintf(hold, sizeof(hold), "%d", id);
    else snprintf(hold, sizeof(hold), "NULL");
    snprintf(sql, sizeof(sql),
             "INSERT INTO bookings (id, code, user_id, trip_type, contact_email, created_at) "
             "VALUES (%d, 'BK000%d', 1, 'ONE_WAY', 'a@x.vn', 1);"
             "INSERT INTO passengers (id, booking_id, full_name) VALUES (%d, %d, 'Khach %d');"
             "INSERT INTO orders (id, booking_id, kind, status, amount, hold_expires_at, created_at, updated_at) "
             "VALUES (%d, %d, 'BOOKING', '%s', %d, %ld, 1, 1);"
             "INSERT INTO seats (id, flight_id, seat_no, seat_class, status, hold_order_id) "
             "VALUES (%d, 1, '1%c', 'ECONOMY', '%s', %s);"
             "INSERT INTO order_items (id, order_id, passenger_id, flight_id, seat_id, seat_class, fare_price) "
             "VALUES (%d, %d, %d, 1, %d, 'ECONOMY', %d)",
             id, id, id, id, id, id, id, order_status, FIXTURE_AMOUNT, (long)time(NULL) + 900,
             id, 'A' + id, seat_status, hold,
             id, id, id, id, FIXTURE_AMOUNT);
    run_sql(db, sql);
    if (payment_status != NULL) {
        snprintf(sql, sizeof(sql), "INSERT INTO payments (order_id, txn_ref, amount, status, created_at) "
                 "VALUES (%d, '%d-1700000000', %d, '%s', 1700000000)", id, id, FIXTURE_AMOUNT, payment_status);
        run_sql(db, sql);
    }
}

#endif
