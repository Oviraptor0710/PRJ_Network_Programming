#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sqlite3.h>
#include "auth.h"
#include "db.h"
#include "push.h"
#include "register_user.h"

// Kiểm thử các tin PUSH (docs/protocol.md mục 8): dòng gửi đi đúng định dạng, người offline không nhận.
// Người nhận đăng nhập thật qua auth_login trên một cặp socket. Chạy từ thư mục gốc của dự án: make test

#define TEST_DB_PATH "build/test_push.db"
#define SCHEMA_PATH "db/schema.sql"

enum { ONLINE_USER = 1, OFFLINE_USER = 2 };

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

static void check_text(const char *name, const char *actual, const char *expected) {
    if (strcmp(actual, expected) != 0) {
        printf("FAIL %s: nhận \"%s\", cần \"%s\"\n", name, actual, expected);
        failures++;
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

static void create_empty_database(void) {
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
    char *error = NULL;
    if (sqlite3_exec(db, schema, NULL, NULL, &error) != SQLITE_OK) {
        printf("SQL lỗi: %s\n", error);
        exit(1);
    }
    free(schema);
    sqlite3_close(db);
}

// Đọc những gì đã được đẩy vào socket, không chờ
static void read_pushed(int socket, char *out, size_t out_size) {
    ssize_t length = recv(socket, out, out_size - 1, MSG_DONTWAIT);
    out[length < 0 ? 0 : length] = '\0';
}

static void test_push_lines(int client_end) {
    char line[512];
    check_true("order: gửi được", push_order(ONLINE_USER, 55, "PAID", 7, "Đơn 55 đã thanh toán"));
    read_pushed(client_end, line, sizeof(line));
    check_text("order: dòng", line, "PUSH|ORDER|55|PAID|7|Đơn 55 đã thanh toán\n");

    check_true("order: nội dung có dấu | được thoát", push_order(ONLINE_USER, 56, "FAILED", 8, "Lỗi | thử lại"));
    read_pushed(client_end, line, sizeof(line));
    check_text("order: thoát ký tự", line, "PUSH|ORDER|56|FAILED|8|Lỗi %7C thử lại\n");

    check_true("ticket: gửi được", push_ticket(ONLINE_USER, "K7Q2MX", 55, 2, 9));
    read_pushed(client_end, line, sizeof(line));
    check_text("ticket: dòng", line, "PUSH|TICKET|K7Q2MX|55|2|9\n");

    check_true("flight: gửi được", push_flight(ONLINE_USER, 1, "VN213", "DELAY", 100000, 103600, 10, "Thời tiết xấu"));
    read_pushed(client_end, line, sizeof(line));
    check_text("flight: dòng", line, "PUSH|FLIGHT|1|VN213|DELAY|100000|103600|10|Thời tiết xấu\n");

    check_true("flight hủy: gửi được", push_flight(ONLINE_USER, 2, "VN999", "CANCEL", 100000, 0, 11, "Hủy"));
    read_pushed(client_end, line, sizeof(line));
    check_text("flight hủy: giờ đi mới để trống", line, "PUSH|FLIGHT|2|VN999|CANCEL|100000||11|Hủy\n");

    check_true("refund: gửi được", push_refund(ONLINE_USER, "1234567890123", "REFUNDED", 1350000, 12));
    read_pushed(client_end, line, sizeof(line));
    check_text("refund: dòng", line, "PUSH|REFUND|1234567890123|REFUNDED|1350000|12\n");
}

static void test_offline_user(int client_end) {
    char line[64];
    check_true("offline: không có phiên nên không gửi", !push_order(OFFLINE_USER, 1, "PAID", 1, "x"));
    check_true("offline: người đang online không nhận nhầm", recv(client_end, line, sizeof(line), MSG_DONTWAIT) < 0);
}

int main(void) {
    create_empty_database();
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        return 1;
    }
    int64_t user_id;
    check_status("đăng ký người online", register_user("nguoimot", "mot@x.vn", "matkhau123", &user_id), STATUS_OK);
    check_status("đăng ký người offline", register_user("nguoihai", "hai@x.vn", "matkhau123", &user_id), STATUS_OK);

    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
        printf("không tạo được socketpair\n");
        return 1;
    }
    conn_t conn;
    conn_init(&conn, pair[0]);
    session_user_t user;
    check_status("đăng nhập", auth_login("nguoimot", "matkhau123", &conn, &user), STATUS_OK);

    test_push_lines(pair[1]);
    test_offline_user(pair[1]);

    if (failures == 0) {
        printf("test_push: tất cả đạt\n");
        return 0;
    }
    printf("test_push: %d lỗi\n", failures);
    return 1;
}
