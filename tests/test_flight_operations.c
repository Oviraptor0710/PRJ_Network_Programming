#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sqlite3.h>
#include "flight_operations.h"
#include "auth.h"
#include "db.h"
#include "register_user.h"

// Kiểm thử SET_FLIGHT_STATUS (docs/protocol.md mục 7.6) và tin PUSH (mục 8) trên database thật tạo từ db/schema.sql.
// Chạy từ thư mục gốc của dự án: make test

#define TEST_DB_PATH "build/test_flight_operations.db"
#define SCHEMA_PATH "db/schema.sql"

// Giờ Unix cố định cho cả bài test
enum { NOW = 1000, DEPART = 100000, ARRIVE = 107200 };

enum { BUYER = 1, OTHER_BUYER = 2, OFFLINE_BUYER = 3 };

static int failures = 0;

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

// Một vé ISSUED của `booking` trên `flight_id`, ngồi ghế `seat_id`.
static void add_ticket(sqlite3 *db, int id, int booking_id, int flight_id, const char *status) {
    char sql[1024];
    snprintf(sql, sizeof(sql),
        "INSERT INTO seats (id, flight_id, seat_no, seat_class, status) VALUES (%d, %d, '%dA', 'ECONOMY', 'SOLD');"
        "INSERT INTO passengers (id, booking_id, full_name) VALUES (%d, %d, 'Khach %d');"
        "INSERT INTO order_items (id, order_id, passenger_id, flight_id, seat_id, seat_class, fare_price) "
        "VALUES (%d, %d, %d, %d, %d, 'ECONOMY', 1000000);"
        "INSERT INTO tickets (id, ticket_no, order_item_id, seat_id, status, issued_at, updated_at) "
        "VALUES (%d, '%013d', %d, %d, '%s', 1, 1);",
        id, flight_id, id, id, booking_id, id, id, booking_id, id, flight_id, id, id, id, id, id, status);
    run_sql(db, sql);
}

// Chuyến 1 (VN213): người 1 có 4 vé trong 3 đặt chỗ, người 3 có 1 vé, người 1 còn một vé đã hủy (không tính).
// Chuyến 2 (VN999): người 2 có 1 vé. Chuyến 3: đã hủy sẵn. Chuyến 4: cùng số hiệu với chuyến 1, giờ đi muộn hơn.
// Chuyến 5: đã quá giờ đi. Chuyến 6: không có vé.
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
    run_sql(db, "INSERT INTO airlines (code, name) VALUES ('VN', 'Vietnam Airlines');"
                "INSERT INTO airports (code, name, city) VALUES ('HAN', 'Noi Bai', 'Ha Noi'), ('SGN', 'Tan Son Nhat', 'HCM');");
    char sql[1024];
    const struct { int id; const char *number; int depart; const char *status; } flights[] = {
        { 1, "VN213", DEPART, "SCHEDULED" }, { 2, "VN999", DEPART, "SCHEDULED" },
        { 3, "VN300", DEPART, "CANCELLED" }, { 4, "VN213", DEPART + 7200, "SCHEDULED" },
        { 5, "VN500", 500, "SCHEDULED" },    { 6, "VN600", DEPART, "SCHEDULED" },
    };
    for (size_t i = 0; i < sizeof(flights) / sizeof(flights[0]); i++) {
        int depart = flights[i].depart;
        snprintf(sql, sizeof(sql),
            "INSERT INTO flights (id, airline_code, flight_no, origin, destination, depart_at, arrive_at, status) "
            "VALUES (%d, 'VN', '%s', 'HAN', 'SGN', %d, %d, '%s')",
            flights[i].id, flights[i].number, depart, depart + (ARRIVE - DEPART), flights[i].status);
        run_sql(db, sql);
    }
    sqlite3_close(db);
}

// Người dùng thật (qua auth_register) để user_id và email khớp với phiên đăng nhập; vé thêm sau.
static void create_users_and_tickets(void) {
    int64_t id;
    check_status("fixture: người 1", register_user("nguoimot", "mot@x.vn", "matkhau123", &id), STATUS_OK);
    check_status("fixture: người 2", register_user("nguoihai", "hai@x.vn", "matkhau123", &id), STATUS_OK);
    check_status("fixture: người 3", register_user("nguoiba", "ba@x.vn", "matkhau123", &id), STATUS_OK);

    // Email liên hệ khác email tài khoản. Người 1 có thêm đặt chỗ 4 (email liên hệ khác) và 5 (trùng đặt chỗ 1, khác hoa thường)
    const struct { int user; const char *contact_email; } bookings[] = {
        { BUYER, "lienhe1@x.vn" }, { OTHER_BUYER, "lienhe2@x.vn" }, { OFFLINE_BUYER, "lienhe3@x.vn" },
        { BUYER, "nguoithan@x.vn" }, { BUYER, "LienHe1@x.vn" },
    };
    sqlite3 *db = db_get();
    for (int i = 0; i < (int)(sizeof(bookings) / sizeof(bookings[0])); i++) {
        int booking_id = i + 1;
        char sql[512];
        snprintf(sql, sizeof(sql),
            "INSERT INTO bookings (id, code, user_id, trip_type, contact_email, created_at) "
            "VALUES (%d, 'ABCD0%d', %d, 'ONE_WAY', '%s', 1);"
            "INSERT INTO orders (id, booking_id, kind, status, amount, hold_expires_at, created_at, updated_at) "
            "VALUES (%d, %d, 'BOOKING', 'PAID', 1000000, 1, 1, 1)", booking_id, booking_id, bookings[i].user,
            bookings[i].contact_email, booking_id, booking_id);
        run_sql(db, sql);
    }
    add_ticket(db, 1, BUYER, 1, "ISSUED");
    add_ticket(db, 2, BUYER, 1, "ISSUED");
    add_ticket(db, 3, BUYER, 1, "REFUNDED");
    add_ticket(db, 4, OFFLINE_BUYER, 1, "ISSUED");
    add_ticket(db, 5, OTHER_BUYER, 2, "ISSUED");
    add_ticket(db, 6, 4, 1, "ISSUED");
    add_ticket(db, 7, 5, 1, "ISSUED");
}

static long long query_int(const char *sql) {
    sqlite3 *db = db_get();
    sqlite3_stmt *stmt = NULL;
    sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    long long value = sqlite3_step(stmt) == SQLITE_ROW ? sqlite3_column_int64(stmt, 0) : -999;
    sqlite3_finalize(stmt);
    return value;
}

static void query_text(const char *sql, char *out, size_t out_size) {
    sqlite3 *db = db_get();
    sqlite3_stmt *stmt = NULL;
    sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    const char *text = sqlite3_step(stmt) == SQLITE_ROW ? (const char *)sqlite3_column_text(stmt, 0) : NULL;
    snprintf(out, out_size, "%s", text == NULL ? "(null)" : text);
    sqlite3_finalize(stmt);
}

// Đọc những gì đã được đẩy vào socket, không chờ
static void read_pushed(int socket, char *out, size_t out_size) {
    ssize_t length = recv(socket, out, out_size - 1, MSG_DONTWAIT);
    out[length < 0 ? 0 : length] = '\0';
}

static void test_delay_with_online_user(int buyer_peer) {
    int tickets = -1, pushed = -1;
    check_status("delay: thành công",
                 flight_operations_set_status(1, FLIGHT_OPERATIONS_DELAY, DEPART + 3600, "Thời tiết xấu | bão", NOW, &tickets, &pushed),
                 STATUS_OK);
    check_int("delay: số vé bị ảnh hưởng (không tính vé đã hoàn)", tickets, 5);
    check_int("delay: chỉ người 1 đang online", pushed, 1);

    check_int("delay: giờ đi mới", query_int("SELECT depart_at FROM flights WHERE id = 1"), DEPART + 3600);
    check_int("delay: giờ đến dời cùng khoảng", query_int("SELECT arrive_at FROM flights WHERE id = 1"), ARRIVE + 3600);
    char text[256];
    query_text("SELECT status FROM flights WHERE id = 1", text, sizeof(text));
    check_text("delay: trạng thái chuyến", text, "DELAYED");

    check_int("delay: ghi flight_events", query_int("SELECT COUNT(*) FROM flight_events WHERE flight_id = 1 "
                                                    "AND kind = 'DELAYED' AND old_depart_at = 100000 "
                                                    "AND new_depart_at = 103600"), 1);
    check_int("delay: người 1 có 1 thông báo (không phải mỗi vé một tin)",
              query_int("SELECT COUNT(*) FROM notifications WHERE user_id = 1 AND kind = 'FLIGHT' AND flight_id = 1"), 1);
    check_int("delay: người 3 offline vẫn có thông báo",
              query_int("SELECT COUNT(*) FROM notifications WHERE user_id = 3 AND kind = 'FLIGHT'"), 1);
    check_int("delay: người 2 không có vé chuyến 1 nên không có thông báo",
              query_int("SELECT COUNT(*) FROM notifications WHERE user_id = 2"), 0);
    // Email tới email liên hệ của từng đặt chỗ, không phải email tài khoản; trùng email thì chỉ một thư
    query_text("SELECT group_concat(to_email, ',') FROM (SELECT lower(to_email) AS to_email FROM email_outbox "
               "WHERE status = 'PENDING' ORDER BY id)", text, sizeof(text));
    check_text("delay: email tới các email liên hệ, cả người offline", text, "lienhe1@x.vn,nguoithan@x.vn,lienhe3@x.vn");

    char line[512];
    read_pushed(buyer_peer, line, sizeof(line));
    check_text("delay: tin PUSH|FLIGHT", line, "PUSH|FLIGHT|1|VN213|DELAY|100000|103600|1|Thời tiết xấu %7C bão\n");
}

static void test_validation(void) {
    int tickets, pushed;
    check_status("delay: giờ sớm hơn", flight_operations_set_status(6, FLIGHT_OPERATIONS_DELAY, DEPART - 1, "x", NOW, &tickets, &pushed),
                 STATUS_INVALID_VALUE);
    check_status("delay: cùng giờ", flight_operations_set_status(6, FLIGHT_OPERATIONS_DELAY, DEPART, "x", NOW, &tickets, &pushed),
                 STATUS_INVALID_VALUE);
    check_status("reschedule: cùng giờ", flight_operations_set_status(6, FLIGHT_OPERATIONS_RESCHEDULE, DEPART, "x", NOW, &tickets, &pushed),
                 STATUS_INVALID_VALUE);
    check_status("reschedule: giờ đã qua", flight_operations_set_status(6, FLIGHT_OPERATIONS_RESCHEDULE, NOW, "x", NOW, &tickets, &pushed),
                 STATUS_INVALID_VALUE);
    check_status("không có chuyến", flight_operations_set_status(999, FLIGHT_OPERATIONS_CANCEL, 0, "x", NOW, &tickets, &pushed),
                 STATUS_FLIGHT_NOT_FOUND);
    check_status("chuyến đã hủy", flight_operations_set_status(3, FLIGHT_OPERATIONS_CANCEL, 0, "x", NOW, &tickets, &pushed),
                 STATUS_FLIGHT_NOT_BOOKABLE);
    check_status("chuyến đã quá giờ đi", flight_operations_set_status(5, FLIGHT_OPERATIONS_DELAY, 5000, "x", NOW + 600, &tickets, &pushed),
                 STATUS_FLIGHT_NOT_BOOKABLE);
    check_int("lỗi: không ghi flight_events cho chuyến 6", query_int("SELECT COUNT(*) FROM flight_events WHERE flight_id = 6"), 0);
}

static void test_conflict_rolls_back(void) {
    int tickets, pushed;
    long long events_before = query_int("SELECT COUNT(*) FROM flight_events");
    long long notifications_before = query_int("SELECT COUNT(*) FROM notifications");
    // Chuyến 4 cùng số hiệu VN213 đã có giờ đi 107200
    check_status("trùng số hiệu và giờ đi",
                 flight_operations_set_status(1, FLIGHT_OPERATIONS_RESCHEDULE, DEPART + 7200, "x", NOW, &tickets, &pushed),
                 STATUS_INVALID_VALUE);
    check_int("trùng: không ghi thêm flight_events", query_int("SELECT COUNT(*) FROM flight_events"), events_before);
    check_int("trùng: không tạo thêm thông báo", query_int("SELECT COUNT(*) FROM notifications"), notifications_before);
    check_int("trùng: giờ đi giữ nguyên", query_int("SELECT depart_at FROM flights WHERE id = 1"), DEPART + 3600);
    check_int("trùng: đã ROLLBACK, không còn transaction mở", query_int("SELECT COUNT(*) FROM flights WHERE id = 1"), 1);
}

static void test_cancel_offline_user(void) {
    int tickets = -1, pushed = -1;
    check_status("cancel: thành công", flight_operations_set_status(2, FLIGHT_OPERATIONS_CANCEL, 0, "Hãng ngừng khai thác", NOW, &tickets, &pushed),
                 STATUS_OK);
    check_int("cancel: số vé", tickets, 1);
    check_int("cancel: người 2 offline nên không có tin đẩy", pushed, 0);
    char text[256];
    query_text("SELECT status FROM flights WHERE id = 2", text, sizeof(text));
    check_text("cancel: trạng thái chuyến", text, "CANCELLED");
    check_int("cancel: giờ đi mới trong flight_events là NULL",
              query_int("SELECT COUNT(*) FROM flight_events WHERE flight_id = 2 AND kind = 'CANCELLED' AND new_depart_at IS NULL"), 1);
    check_int("cancel: người 2 có thông báo để xem khi đăng nhập lại",
              query_int("SELECT COUNT(*) FROM notifications WHERE user_id = 2 AND kind = 'FLIGHT'"), 1);
    check_status("cancel: hủy lần hai", flight_operations_set_status(2, FLIGHT_OPERATIONS_CANCEL, 0, "x", NOW, &tickets, &pushed),
                 STATUS_FLIGHT_NOT_BOOKABLE);
}

static void test_flight_without_tickets(void) {
    int tickets = -1, pushed = -1;
    long long notifications_before = query_int("SELECT COUNT(*) FROM notifications");
    check_status("không có vé: đổi lịch", flight_operations_set_status(6, FLIGHT_OPERATIONS_RESCHEDULE, DEPART - 500, "Đổi lịch bay", NOW, &tickets, &pushed),
                 STATUS_OK);
    check_int("không có vé: 0 vé", tickets, 0);
    check_int("không có vé: không tạo thông báo", query_int("SELECT COUNT(*) FROM notifications"), notifications_before);
    char text[256];
    query_text("SELECT status FROM flights WHERE id = 6", text, sizeof(text));
    check_text("không có vé: trạng thái RESCHEDULED", text, "RESCHEDULED");
    check_int("không có vé: đổi sang giờ sớm hơn được", query_int("SELECT depart_at FROM flights WHERE id = 6"), DEPART - 500);
}

int main(void) {
    create_fixture();
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        return 1;
    }
    create_users_and_tickets();

    // Người 1 đăng nhập qua một cặp socket: buyer_peer là đầu "client" đọc tin đẩy
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
        printf("không tạo được socketpair\n");
        return 1;
    }
    conn_t conn;
    conn_init(&conn, pair[0]);
    session_user_t user;
    check_status("đăng nhập người 1", auth_login("nguoimot", "matkhau123", &conn, &user), STATUS_OK);

    test_delay_with_online_user(pair[1]);
    test_validation();
    test_conflict_rolls_back();
    test_cancel_offline_user();
    test_flight_without_tickets();

    if (failures == 0) {
        printf("test_flight_operations: tất cả đạt\n");
        return 0;
    }
    printf("test_flight_operations: %d lỗi\n", failures);
    return 1;
}
