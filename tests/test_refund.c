#define _GNU_SOURCE   // strcasestr (mock_server.h)
#include <stdlib.h>
#include <string.h>
#include <openssl/hmac.h>
#include "fixture.h"
#include "mock_server.h"
#include "payment.h"

// Kiểm thử hoàn tiền qua API refund của VNPAY với máy chủ giả: dựng request, đọc phản hồi, và việc nền gửi yêu cầu
// (thành công, bị từ chối, sai chữ ký, lỗi mạng). Chạy từ thư mục gốc của dự án: make test

#define TEST_DB_PATH "build/test_refund.db"
#define TMN_CODE "TESTCODE"
#define HASH_SECRET "test-secret"

static void hmac_hex(const char *data, char hex[129]) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    HMAC(EVP_sha512(), HASH_SECRET, (int)strlen(HASH_SECRET), (const unsigned char *)data, strlen(data), digest, &length);
    for (unsigned int i = 0; i < length; i++) snprintf(hex + 2 * i, 3, "%02x", digest[i]);
}

// Phản hồi refund đã ký theo 13 trường của tài liệu VNPAY
static void signed_response(char *out, size_t size, const char *txn_ref, const char *response_code, bool tamper) {
    char input[1024];
    snprintf(input, sizeof(input), "resp1|refund|%s|Refund Success|%s|%s|||||14000001|02|00|Hoan tien", response_code,
             TMN_CODE, txn_ref);
    // Trường rỗng vẫn nằm trong chuỗi ký (BankCode, PayDate, Amount): dựng lại đúng thứ tự
    snprintf(input, sizeof(input), "resp1|refund|%s|Refund Success|%s|%s|100000000||20231115051320|14000001|02|00|Hoan tien",
             response_code, TMN_CODE, txn_ref);
    char hash[129];
    hmac_hex(input, hash);
    if (tamper) hash[0] = hash[0] == 'a' ? 'b' : 'a';
    snprintf(out, size,
             "{\"vnp_ResponseId\":\"resp1\",\"vnp_Command\":\"refund\",\"vnp_ResponseCode\":\"%s\","
             "\"vnp_Message\":\"Refund Success\",\"vnp_TmnCode\":\"%s\",\"vnp_TxnRef\":\"%s\",\"vnp_Amount\":100000000,"
             "\"vnp_PayDate\":\"20231115051320\",\"vnp_TransactionNo\":\"14000001\",\"vnp_TransactionType\":\"02\","
             "\"vnp_TransactionStatus\":\"00\",\"vnp_OrderInfo\":\"Hoan tien\",\"vnp_SecureHash\":\"%s\"}",
             response_code, TMN_CODE, txn_ref, hash);
}

static char bodies[8][2048];   // request nhận được, theo số đơn
static int request_counts[8];
static bool server_recovered = false;   // sau khi true, đơn 4 được trả lời đúng chữ ký

static void refund_reply(const char *request_body, char *reply, size_t reply_size) {
    const char *key = strstr(request_body, "\"vnp_TxnRef\":\"");
    int order = key == NULL ? 0 : atoi(key + 14);
    if (order >= 1 && order <= 7) {
        snprintf(bodies[order], sizeof(bodies[order]), "%s", request_body);
        request_counts[order]++;
    }
    char txn_ref[32];
    snprintf(txn_ref, sizeof(txn_ref), "%d-1700000000", order);
    switch (order) {
    case 1: case 3: signed_response(reply, reply_size, txn_ref, "00", false); break;
    case 2: signed_response(reply, reply_size, txn_ref, "95", false); break;
    case 4: signed_response(reply, reply_size, txn_ref, "00", !server_recovered); break;   // sai chữ ký cho đến khi recovered
    case 5: signed_response(reply, reply_size, txn_ref, "94", false); break;   // đã nhận trước đó
    default: signed_response(reply, reply_size, txn_ref, "99", false); break;  // lỗi chưa kết luận
    }
}

static void test_request(void) {
    char json[1536];
    status_t status = payment_build_refund_request(TMN_CODE, HASH_SECRET, "RF7", "03", "12-1700000000", 500000,
                                                   "14000001", 1700000000, "airline-system", 1700000100, "127.0.0.1",
                                                   json, sizeof(json));
    check_int("dựng request", status, STATUS_OK);
    check_true("lệnh là refund", strstr(json, "\"vnp_Command\":\"refund\"") != NULL);
    check_true("loại hoàn một phần", strstr(json, "\"vnp_TransactionType\":\"03\"") != NULL);
    check_true("số tiền nhân 100", strstr(json, "\"vnp_Amount\":\"50000000\"") != NULL);
    check_true("giờ giao dịch theo GMT+7", strstr(json, "\"vnp_TransactionDate\":\"20231115051320\"") != NULL);

    char expected[129];
    hmac_hex("RF7|2.1.0|refund|" TMN_CODE "|03|12-1700000000|50000000|14000001|20231115051320|airline-system|"
             "20231115051500|127.0.0.1|Hoan tien giao dich 12-1700000000", expected);
    char want[160];
    snprintf(want, sizeof(want), "\"vnp_SecureHash\":\"%s\"", expected);
    check_true("chữ ký đúng thứ tự trường của VNPAY", strstr(json, want) != NULL);

    check_int("loại giao dịch lạ bị từ chối",
              payment_build_refund_request(TMN_CODE, HASH_SECRET, "RF7", "99", "12-1", 1, "1", 1, "x", 2, "127.0.0.1",
                                           json, sizeof(json)), STATUS_INVALID_VALUE);
    check_int("txn_ref có ký tự lạ bị từ chối",
              payment_build_refund_request(TMN_CODE, HASH_SECRET, "RF7", "02", "a\"b", 1, "1", 1, "x", 2, "127.0.0.1",
                                           json, sizeof(json)), STATUS_INVALID_VALUE);
}

static void check_refund(const char *name, int ticket, const char *refund_status, const char *ticket_status) {
    char sql[200], state[32], label[96];
    snprintf(sql, sizeof(sql), "SELECT status FROM refunds WHERE payment_id = %d", ticket);
    query_text(sql, state, sizeof(state));
    snprintf(label, sizeof(label), "%s: yêu cầu hoàn tiền", name);
    check_text(label, state, refund_status);
    if (ticket_status != NULL) {
        snprintf(sql, sizeof(sql), "SELECT status FROM tickets WHERE id = %d", ticket);
        query_text(sql, state, sizeof(state));
        snprintf(label, sizeof(label), "%s: vé", name);
        check_text(label, state, ticket_status);
    }
}

// Đơn n đã PAID, giao dịch n SUCCESS; vé n (nếu has_ticket) CANCEL_REQUESTED; yêu cầu hoàn tiền n REQUESTED
static void add_refund(sqlite3 *db, int n, bool has_ticket, int amount, const char *reason) {
    char sql[1024];
    fixture_add_order(db, n, "PAID", "SOLD", "SUCCESS");
    snprintf(sql, sizeof(sql), "UPDATE payments SET vnp_transaction_no = '14000001' WHERE order_id = %d", n);
    run_sql(db, sql);
    if (has_ticket) {
        snprintf(sql, sizeof(sql),
                 "INSERT INTO tickets (id, ticket_no, order_item_id, seat_id, status, issued_at, updated_at) "
                 "VALUES (%d, '%d%d%d%d%d%d%d%d%d%d%d%d%d', %d, %d, 'CANCEL_REQUESTED', 1, 1)",
                 n, n, n, n, n, n, n, n, n, n, n, n, n, n, n, n);
        run_sql(db, sql);
    }
    snprintf(sql, sizeof(sql),
             "INSERT INTO refunds (payment_id, ticket_id, amount, fee, reason, status, created_at, updated_at) "
             "VALUES (%d, %s, %d, 0, '%s', 'REQUESTED', 100, 100)", n, has_ticket ? "%d" : "NULL", amount, reason);
    if (has_ticket) {
        char with_ticket[1024];
        snprintf(with_ticket, sizeof(with_ticket), sql, n);
        run_sql(db, with_ticket);
    }
    else {
        run_sql(db, sql);
    }
}

static void test_send_refunds(void) {
    fixture_create(TEST_DB_PATH);
    sqlite3 *setup = NULL;
    sqlite3_open(TEST_DB_PATH, &setup);
    add_refund(setup, 1, true, 500000, "USER_CANCEL");        // hoàn một phần, thành công
    add_refund(setup, 2, true, 1000000, "AIRLINE_CHANGE");     // hoàn toàn phần, VNPAY từ chối
    add_refund(setup, 3, false, 1000000, "LATE_PAYMENT");      // tiền đến muộn, không có vé, thành công
    add_refund(setup, 4, true, 500000, "USER_CANCEL");         // sai chữ ký: thử lại sau
    add_refund(setup, 5, true, 500000, "USER_CANCEL");         // 94: đã nhận trước đó, chờ kiểm tra thủ công
    sqlite3_close(setup);
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        exit(1);
    }

    // Chưa cấu hình VNPAY: yêu cầu nằm lại hàng đợi
    unsetenv("VNPAY_TMN_CODE");
    unsetenv("VNPAY_HASH_SECRET");
    payment_send_refunds();
    check_refund("chưa cấu hình", 1, "REQUESTED", "CANCEL_REQUESTED");

    mock_t mock;
    mock_start(&mock, false, refund_reply);
    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/merchant_webapi/api/transaction", mock.port);
    setenv("VNPAY_TMN_CODE", TMN_CODE, 1);
    setenv("VNPAY_HASH_SECRET", HASH_SECRET, 1);
    setenv("VNPAY_REFUND_URL", url, 1);

    payment_send_refunds();

    check_refund("thành công", 1, "SUCCESS", "REFUNDED");
    check_true("thành công: gửi hoàn một phần", strstr(bodies[1], "\"vnp_TransactionType\":\"03\"") != NULL);
    check_true("thành công: số tiền 500000 nhân 100", strstr(bodies[1], "\"vnp_Amount\":\"50000000\"") != NULL);
    check_true("thành công: mã giao dịch VNPAY", strstr(bodies[1], "\"vnp_TransactionNo\":\"14000001\"") != NULL);
    check_int("thành công: thông báo REFUND", query_int("SELECT COUNT(*) FROM notifications WHERE kind = 'REFUND' AND message LIKE '%đã được hoàn%'"), 2);

    check_refund("bị từ chối", 2, "REJECTED", "REFUND_REJECTED");
    check_true("bị từ chối: gửi hoàn toàn phần", strstr(bodies[2], "\"vnp_TransactionType\":\"02\"") != NULL);
    char code[16];
    query_text("SELECT response_code FROM refunds WHERE payment_id = 2", code, sizeof(code));
    check_text("bị từ chối: ghi mã VNPAY", code, "95");

    check_refund("hoàn tiền đến muộn", 3, "SUCCESS", NULL);
    check_int("hoàn tiền đến muộn: thông báo nhắc giao dịch", query_int(
        "SELECT COUNT(*) FROM notifications WHERE message LIKE '%3-1700000000%'"), 1);

    check_refund("sai chữ ký", 4, "REQUESTED", "CANCEL_REQUESTED");
    check_refund("đã nhận trước đó (94)", 5, "SENT", "REFUNDING");

    // Chạy lại ngay: yêu cầu lỗi chưa đến hạn thử lại, yêu cầu đã chốt không gửi lại
    int before = request_counts[4] + request_counts[1] + request_counts[5];
    payment_send_refunds();
    check_int("chạy lại: không gửi lại ngay", request_counts[4] + request_counts[1] + request_counts[5], before);

    // Đến hạn thử lại, máy chủ trả lỗi HTTP: vẫn REQUESTED, vé về CANCEL_REQUESTED
    run_sql(db_get(), "UPDATE refunds SET updated_at = 100 WHERE payment_id = 4");
    mock.http_status = 500;
    int attempts = request_counts[4];
    payment_send_refunds();
    check_int("thử lại sau lỗi: đã gửi lại", request_counts[4], attempts + 1);
    check_refund("lỗi HTTP", 4, "REQUESTED", "CANCEL_REQUESTED");

    // Máy chủ khỏe lại và trả đúng: hoàn tiền thành công
    run_sql(db_get(), "UPDATE refunds SET updated_at = 100 WHERE payment_id = 4");
    mock.http_status = 200;
    server_recovered = true;
    payment_send_refunds();
    check_refund("thử lại thành công", 4, "SUCCESS", "REFUNDED");

    mock_stop(&mock);
}

int main(void) {
    test_request();
    test_send_refunds();
    if (failures == 0) printf("test_refund: tất cả đạt\n");
    return failures == 0 ? 0 : 1;
}
