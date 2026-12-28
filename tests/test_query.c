#define _GNU_SOURCE   // strcasestr
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <openssl/hmac.h>
#include <sqlite3.h>
#include "booking.h"
#include "db.h"
#include "payment.h"
#include "mock_server.h"

// Kiểm thử request và phản hồi querydr, và việc nền đối soát đơn VERIFYING. Máy chủ VNPAY được thay bằng máy chủ giả
// (tests/mock_server.h) chạy trên 127.0.0.1. Chạy từ thư mục gốc của dự án: make test

#define TEST_DB_PATH "build/test_query.db"
#define SCHEMA_PATH "db/schema.sql"
#define TMN_CODE "TESTCODE"
#define HASH_SECRET "test-secret"
#define AMOUNT 1000000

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

// ---------- Chữ ký (tính độc lập với code cần kiểm thử, trực tiếp bằng OpenSSL) ----------

static void hmac_hex(const char *data, char hex[129]) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    HMAC(EVP_sha512(), HASH_SECRET, (int)strlen(HASH_SECRET), (const unsigned char *)data, strlen(data), digest,
         &length);
    for (unsigned int i = 0; i < length; i++) snprintf(hex + 2 * i, 3, "%02x", digest[i]);
}

// Phản hồi querydr đã ký. Trường rỗng không có trong JSON nhưng vẫn là chuỗi rỗng trong chuỗi ký.
// tamper: đổi một ký tự của chữ ký để mô phỏng phản hồi giả.
static void signed_response(char *out, size_t size, const char *txn_ref, const char *amount, const char *response_code,
                            const char *transaction_status, bool tamper) {
    const char *names[] = { "vnp_ResponseId", "vnp_Command", "vnp_ResponseCode", "vnp_Message", "vnp_TmnCode",
        "vnp_TxnRef", "vnp_Amount", "vnp_BankCode", "vnp_PayDate", "vnp_TransactionNo", "vnp_TransactionType",
        "vnp_TransactionStatus", "vnp_OrderInfo", "vnp_PromotionCode", "vnp_PromotionAmount" };
    bool found = strcmp(response_code, "91") != 0;
    const char *values[] = { "resp1", "querydr", response_code, found ? "QueryDR Success" : "Not found", TMN_CODE,
        txn_ref, found ? amount : "", found ? "NCB" : "", found ? "20231115051320" : "", found ? "14000001" : "",
        found ? "01" : "", found ? transaction_status : "", "Truy van", "", "" };
    char input[1024] = "";
    for (int i = 0; i < 15; i++) {
        if (i > 0) strcat(input, "|");
        strcat(input, values[i]);
    }
    char hash[129];
    hmac_hex(input, hash);
    if (tamper) hash[0] = hash[0] == 'a' ? 'b' : 'a';

    size_t used = (size_t)snprintf(out, size, "{");
    for (int i = 0; i < 15; i++) {
        if (values[i][0] == '\0') continue;
        bool is_number = strcmp(names[i], "vnp_Amount") == 0;
        used += (size_t)snprintf(out + used, size - used, is_number ? "\"%s\":%s," : "\"%s\":\"%s\",", names[i], values[i]);
    }
    snprintf(out + used, size - used, "\"vnp_SecureHash\":\"%s\"}", hash);
}

// ---------- Kiểm thử request và phản hồi querydr ----------

static void test_query_request_and_response(void) {
    char json[1536];
    status_t status = payment_build_query_request(TMN_CODE, HASH_SECRET, "req1", "12-1700000000", 1700000000,
                                                  1700000100, "127.0.0.1", json, sizeof(json));
    check_int("dựng request", status, STATUS_OK);
    check_true("giờ giao dịch theo GMT+7", strstr(json, "\"vnp_TransactionDate\":\"20231115051320\"") != NULL);
    check_true("giờ gọi theo GMT+7", strstr(json, "\"vnp_CreateDate\":\"20231115051500\"") != NULL);
    check_true("lệnh là querydr", strstr(json, "\"vnp_Command\":\"querydr\"") != NULL);

    char expected[129];
    hmac_hex("req1|2.1.0|querydr|" TMN_CODE "|12-1700000000|20231115051320|20231115051500|127.0.0.1|"
             "Truy van ket qua giao dich 12-1700000000", expected);
    char want[160];
    snprintf(want, sizeof(want), "\"vnp_SecureHash\":\"%s\"", expected);
    check_true("chữ ký request đúng thứ tự trường của VNPAY", strstr(json, want) != NULL);

    check_int("txn_ref có ký tự lạ bị từ chối",
              payment_build_query_request(TMN_CODE, HASH_SECRET, "req1", "a\"b", 1, 2, "127.0.0.1", json, sizeof(json)),
              STATUS_INVALID_VALUE);

    payment_query_result_t result;
    char reply[1024];
    struct { const char *name; const char *amount; const char *code; const char *txn_status; bool tamper;
             status_t status; payment_query_outcome_t outcome; } cases[] = {
        { "đã trả",            "100000000", "00", "00", false, STATUS_OK, PAYMENT_QUERY_PAID },
        { "giao dịch lỗi",     "100000000", "00", "02", false, STATUS_OK, PAYMENT_QUERY_FAILED },
        { "chưa hoàn tất",     "100000000", "00", "01", false, STATUS_OK, PAYMENT_QUERY_PENDING },
        { "giao dịch đảo",     "100000000", "00", "04", false, STATUS_OK, PAYMENT_QUERY_PENDING },
        { "không tìm thấy",    "",          "91", "",   false, STATUS_OK, PAYMENT_QUERY_NOT_FOUND },
        { "sai chữ ký",        "100000000", "00", "00", true,  STATUS_GATEWAY_UNAVAILABLE, PAYMENT_QUERY_PENDING },
        { "sai số tiền",       "100000001", "00", "00", false, STATUS_GATEWAY_UNAVAILABLE, PAYMENT_QUERY_PENDING },
        { "lỗi truy vấn 97",   "",          "97", "",   false, STATUS_GATEWAY_UNAVAILABLE, PAYMENT_QUERY_PENDING },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        signed_response(reply, sizeof(reply), "12-1700000000", cases[i].amount, cases[i].code, cases[i].txn_status,
                        cases[i].tamper);
        char label[96];
        snprintf(label, sizeof(label), "phản hồi %s: trạng thái", cases[i].name);
        status = payment_parse_query_response(HASH_SECRET, reply, "12-1700000000", AMOUNT, &result);
        check_int(label, status, cases[i].status);
        if (cases[i].status == STATUS_OK) {
            snprintf(label, sizeof(label), "phản hồi %s: kết luận", cases[i].name);
            check_int(label, result.outcome, cases[i].outcome);
        }
    }
    signed_response(reply, sizeof(reply), "99-1", "100000000", "00", "00", false);
    check_int("phản hồi của giao dịch khác bị từ chối",
              payment_parse_query_response(HASH_SECRET, reply, "12-1700000000", AMOUNT, &result), STATUS_GATEWAY_UNAVAILABLE);

    signed_response(reply, sizeof(reply), "12-1700000000", "100000000", "00", "00", false);
    status = payment_parse_query_response(HASH_SECRET, reply, "12-1700000000", AMOUNT, &result);
    check_text("đọc mã giao dịch VNPAY", result.transaction_no, "14000001");
    check_text("đọc mã ngân hàng", result.bank_code, "NCB");
    check_text("đọc trạng thái giao dịch", result.status_code, "00");
}

// ---------- Kiểm thử việc nền đối soát ----------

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

// Đơn n có một hành khách, một dòng hàng, ghế n. Đơn VERIFYING có một dòng payments PENDING mã "<n>-<giờ>".
static void add_order(sqlite3 *db, int id, const char *kind, const char *status, const char *seat_status,
                      bool with_payment, int replaces_ticket) {
    char sql[2048];
    char hold[16];
    if (strcmp(seat_status, "HELD") == 0) snprintf(hold, sizeof(hold), "%d", id);
    else snprintf(hold, sizeof(hold), "NULL");
    snprintf(sql, sizeof(sql),
             "INSERT INTO bookings (id, code, user_id, trip_type, contact_email, created_at) "
             "VALUES (%d, 'BK000%d', 1, 'ONE_WAY', 'a@x.vn', 1);"
             "INSERT INTO passengers (id, booking_id, full_name) VALUES (%d, %d, 'Khach %d');"
             "INSERT INTO orders (id, booking_id, kind, status, amount, hold_expires_at, verify_deadline, created_at, updated_at) "
             "VALUES (%d, %d, '%s', '%s', %d, 1, %ld, 1, 1);"
             "INSERT INTO seats (id, flight_id, seat_no, seat_class, status, hold_order_id) "
             "VALUES (%d, 1, '1%c', 'ECONOMY', '%s', %s);"
             "INSERT INTO order_items (id, order_id, passenger_id, flight_id, seat_id, seat_class, fare_price, replaces_ticket_id) "
             "VALUES (%d, %d, %d, 1, %d, 'ECONOMY', %d, %s)",
             id, id, id, id, id, id, id, kind, status, AMOUNT, (long)time(NULL) + 900,
             id, 'A' + id, seat_status, hold,
             id, id, id, id, AMOUNT, replaces_ticket == 0 ? "NULL" : "1");
    run_sql(db, sql);
    if (with_payment) {
        snprintf(sql, sizeof(sql), "INSERT INTO payments (order_id, txn_ref, amount, status, created_at) "
                 "VALUES (%d, '%d-1700000000', %d, 'PENDING', 1700000000)", id, id, AMOUNT);
        run_sql(db, sql);
    }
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

    // 1 đã trả, 2 giao dịch lỗi, 3 VNPAY không có giao dịch, 4 chưa hoàn tất, 5 sai chữ ký, 6 sai số tiền
    for (int id = 1; id <= 6; id++) add_order(db, id, "BOOKING", "VERIFYING", "HELD", true, 0);
    // 7: đơn cũ đã PAID có vé 1 (ghế 7 đã bán); 8: đơn CHANGE đang VERIFYING thay vé 1
    add_order(db, 7, "BOOKING", "PAID", "SOLD", false, 0);
    run_sql(db, "INSERT INTO tickets (id, ticket_no, order_item_id, seat_id, status, issued_at, updated_at) "
                "VALUES (1, '1111111111111', 7, 7, 'ISSUED', 1, 1)");
    add_order(db, 8, "CHANGE", "VERIFYING", "HELD", true, 1);
    sqlite3_close(db);
}

// Máy chủ giả trả lời theo số đơn nằm đầu vnp_TxnRef trong request
static void reconcile_reply(const char *request_body, char *reply, size_t reply_size) {
    const char *key = strstr(request_body, "\"vnp_TxnRef\":\"");
    int order = key == NULL ? 0 : atoi(key + 14);
    char txn_ref[32];
    snprintf(txn_ref, sizeof(txn_ref), "%d-1700000000", order);
    switch (order) {
    case 1: case 8: signed_response(reply, reply_size, txn_ref, "100000000", "00", "00", false); break;
    case 2: signed_response(reply, reply_size, txn_ref, "100000000", "00", "02", false); break;
    case 3: signed_response(reply, reply_size, txn_ref, "", "91", "", false); break;
    case 4: signed_response(reply, reply_size, txn_ref, "100000000", "00", "01", false); break;
    case 5: signed_response(reply, reply_size, txn_ref, "100000000", "00", "00", true); break;
    default: signed_response(reply, reply_size, txn_ref, "999", "00", "00", false); break;
    }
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

static void check_order(const char *name, int id, const char *order_status, const char *seat_status,
                        const char *payment_status) {
    char sql[160], state[32], label[96];
    snprintf(sql, sizeof(sql), "SELECT status FROM orders WHERE id = %d", id);
    query_text(sql, state, sizeof(state));
    snprintf(label, sizeof(label), "%s: đơn", name);
    check_text(label, state, order_status);
    snprintf(sql, sizeof(sql), "SELECT status FROM seats WHERE id = %d", id);
    query_text(sql, state, sizeof(state));
    snprintf(label, sizeof(label), "%s: ghế", name);
    check_text(label, state, seat_status);
    snprintf(sql, sizeof(sql), "SELECT status FROM payments WHERE order_id = %d", id);
    query_text(sql, state, sizeof(state));
    snprintf(label, sizeof(label), "%s: giao dịch", name);
    check_text(label, state, payment_status);
}

static void test_reconcile(void) {
    create_fixture();
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        exit(1);
    }
    mock_t mock;
    mock_start(&mock, false, reconcile_reply);
    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/merchant_webapi/api/transaction", mock.port);
    setenv("VNPAY_TMN_CODE", TMN_CODE, 1);
    setenv("VNPAY_HASH_SECRET", HASH_SECRET, 1);
    setenv("VNPAY_QUERY_URL", url, 1);

    payment_reconcile_orders();

    check_order("đã trả", 1, "PAID", "SOLD", "SUCCESS");
    check_int("đã trả: một vé ISSUED", query_int("SELECT COUNT(*) FROM tickets WHERE order_item_id = 1 AND status = 'ISSUED'"), 1);
    char text[64];
    query_text("SELECT vnp_transaction_no || '/' || bank_code || '/' || response_code FROM payments WHERE order_id = 1",
               text, sizeof(text));
    check_text("đã trả: ghi mã giao dịch VNPAY, ngân hàng, mã trạng thái", text, "14000001/NCB/00");
    check_true("đã trả: có paid_at", query_int("SELECT paid_at FROM payments WHERE order_id = 1") > 0);
    check_int("đã trả: thông báo TICKET", query_int("SELECT COUNT(*) FROM notifications WHERE kind = 'TICKET'"), 2);

    check_order("giao dịch lỗi", 2, "FAILED", "AVAILABLE", "FAILED");
    check_order("VNPAY không có giao dịch", 3, "EXPIRED", "AVAILABLE", "FAILED");
    check_order("chưa hoàn tất giữ nguyên", 4, "VERIFYING", "HELD", "PENDING");
    check_order("sai chữ ký giữ nguyên", 5, "VERIFYING", "HELD", "PENDING");
    check_order("sai số tiền giữ nguyên", 6, "VERIFYING", "HELD", "PENDING");

    // Đơn CHANGE: vé mới được cấp, vé cũ thành EXCHANGED trỏ tới vé mới, ghế cũ được nhả
    check_order("đơn đổi vé", 8, "PAID", "SOLD", "SUCCESS");
    check_int("đơn đổi vé: vé cũ EXCHANGED", query_int("SELECT COUNT(*) FROM tickets WHERE id = 1 AND status = 'EXCHANGED' "
              "AND exchanged_to = (SELECT id FROM tickets WHERE order_item_id = 8)"), 1);
    char seat_text[32];
    query_text("SELECT status FROM seats WHERE id = 7", seat_text, sizeof(seat_text));
    check_text("đơn đổi vé: ghế cũ được nhả", seat_text, "AVAILABLE");

    // Chạy lại không đổi gì thêm và không hỏi lại các đơn đã chốt
    long long tickets = query_int("SELECT COUNT(*) FROM tickets");
    long long notifications = query_int("SELECT COUNT(*) FROM notifications");
    payment_reconcile_orders();
    check_int("chạy lại: số vé không đổi", query_int("SELECT COUNT(*) FROM tickets"), tickets);
    check_int("chạy lại: số thông báo không đổi", query_int("SELECT COUNT(*) FROM notifications"), notifications);

    // Chưa cấu hình VNPAY: không làm gì, đơn giữ nguyên
    run_sql(db_get(), "UPDATE payments SET status = 'PENDING' WHERE order_id = 4");
    unsetenv("VNPAY_HASH_SECRET");
    run_sql(db_get(), "UPDATE orders SET status = 'VERIFYING' WHERE id = 4");
    payment_reconcile_orders();
    check_order("chưa cấu hình VNPAY", 4, "VERIFYING", "HELD", "PENDING");

    // Link chưa hết hạn mà VNPAY chưa có giao dịch: khách vẫn trả được nên không đóng đơn
    setenv("VNPAY_HASH_SECRET", HASH_SECRET, 1);
    run_sql(db_get(), "UPDATE orders SET status = 'VERIFYING', hold_expires_at = 9999999999 WHERE id = 3;"
                      "UPDATE seats SET status = 'HELD', hold_order_id = 3 WHERE id = 3;"
                      "UPDATE payments SET status = 'PENDING', queried_at = NULL WHERE order_id = 3");
    payment_reconcile_orders();
    check_order("không có giao dịch, link còn hạn", 3, "VERIFYING", "HELD", "PENDING");
    check_true("có ghi giờ hỏi", query_int("SELECT queried_at FROM payments WHERE order_id = 3") > 0);

    // Vừa hỏi xong thì chưa hỏi lại trong 60 giây, dù link đã hết hạn
    run_sql(db_get(), "UPDATE orders SET hold_expires_at = 1 WHERE id = 3");
    payment_reconcile_orders();
    check_order("chưa đến lượt hỏi lại", 3, "VERIFYING", "HELD", "PENDING");
    run_sql(db_get(), "UPDATE payments SET queried_at = 1 WHERE order_id = 3");
    payment_reconcile_orders();
    check_order("hỏi lại sau khi link hết hạn", 3, "EXPIRED", "AVAILABLE", "FAILED");

    // Khách tự hủy đơn đã có link: đơn không đổi nữa, nhưng lỡ đã trả thì được hoàn tiền; chưa trả thì chỉ đóng giao dịch
    run_sql(db_get(), "UPDATE orders SET status = 'EXPIRED', verify_deadline = 9999999999 WHERE id IN (1, 3);"
                      "UPDATE payments SET status = 'PENDING', queried_at = NULL WHERE order_id IN (1, 3)");
    tickets = query_int("SELECT COUNT(*) FROM tickets");
    payment_reconcile_orders();
    check_order("đã hủy, VNPAY báo chưa trả", 3, "EXPIRED", "AVAILABLE", "FAILED");
    query_text("SELECT o.status || '/' || p.status FROM orders o JOIN payments p ON p.order_id = o.id WHERE o.id = 1", text, sizeof(text));
    check_text("đã hủy, VNPAY báo đã trả: ghi nhận tiền", text, "EXPIRED/SUCCESS");
    check_int("đã hủy, VNPAY báo đã trả: hoàn toàn bộ", query_int("SELECT COUNT(*) FROM refunds WHERE reason = 'LATE_PAYMENT' "
              "AND status = 'REQUESTED' AND amount = 1000000"), 1);
    check_int("đã hủy: không cấp vé", query_int("SELECT COUNT(*) FROM tickets"), tickets);
    payment_reconcile_orders();
    check_int("đã hủy: không hoàn hai lần", query_int("SELECT COUNT(*) FROM refunds"), 1);
    run_sql(db_get(), "UPDATE orders SET verify_deadline = 1 WHERE id = 3;"
                      "UPDATE payments SET status = 'PENDING', queried_at = NULL WHERE order_id = 3");
    payment_reconcile_orders();
    check_order("đã hủy, quá verify_deadline thì thôi hỏi", 3, "EXPIRED", "AVAILABLE", "PENDING");

    // Giao dịch lỗi mạng: đơn giữ nguyên
    setenv("VNPAY_HASH_SECRET", HASH_SECRET, 1);
    mock.http_status = 503;
    run_sql(db_get(), "UPDATE orders SET status = 'VERIFYING' WHERE id = 4");
    run_sql(db_get(), "UPDATE payments SET queried_at = NULL WHERE order_id = 4");
    payment_reconcile_orders();
    check_order("VNPAY trả 503", 4, "VERIFYING", "HELD", "PENDING");
    mock_stop(&mock);
}

int main(void) {
    mkdir("build", 0755);
    test_query_request_and_response();
    test_reconcile();

    if (failures == 0) {
        printf("test_query: tất cả đạt\n");
        return 0;
    }
    printf("test_query: %d lỗi\n", failures);
    return 1;
}
