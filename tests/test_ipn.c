#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/hmac.h>
#include "fixture.h"
#include "http.h"
#include "payment.h"

// Kiểm thử IPN và Return URL của VNPAY (chữ ký, số tiền, lặp, đến muộn) và việc tách request-line của máy chủ HTTP.
// Chạy từ thư mục gốc của dự án: make test

#define TEST_DB_PATH "build/test_ipn.db"
#define TMN_CODE "TESTCODE"
#define HASH_SECRET "test-secret"

// ---------- Dựng query đã ký (độc lập với code cần kiểm thử) ----------

static void encode_value(const char *value, char *out) {
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *c = (const unsigned char *)value; *c != '\0'; c++) {
        if (isalnum(*c) || *c == '-' || *c == '_' || *c == '.' || *c == '~') *out++ = (char)*c;
        else if (*c == ' ') *out++ = '+';
        else {
            *out++ = '%';
            *out++ = hex[*c >> 4];
            *out++ = hex[*c & 15];
        }
    }
    *out = '\0';
}

static void hmac_hex(const char *data, char hex[129]) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    HMAC(EVP_sha512(), HASH_SECRET, (int)strlen(HASH_SECRET), (const unsigned char *)data, strlen(data), digest, &length);
    for (unsigned int i = 0; i < length; i++) snprintf(hex + 2 * i, 3, "%02x", digest[i]);
}

// Tham số theo thứ tự tên tăng dần như VNPAY gửi. tamper: đổi một ký tự chữ ký.
static void make_query(char *out, size_t size, const char *tmn_code, const char *txn_ref, const char *amount,
                       const char *response_code, const char *transaction_status, bool tamper) {
    const char *names[] = { "vnp_Amount", "vnp_BankCode", "vnp_CardType", "vnp_OrderInfo", "vnp_PayDate",
                            "vnp_ResponseCode", "vnp_TmnCode", "vnp_TransactionNo", "vnp_TransactionStatus", "vnp_TxnRef" };
    const char *values[] = { amount, "NCB", "ATM", "Thanh toan don 1", "20231115051320", response_code, tmn_code,
                             "14000001", transaction_status, txn_ref };
    char signed_text[1024] = "";
    for (int i = 0; i < 10; i++) {
        char encoded[256];
        encode_value(values[i], encoded);
        char pair[320];
        snprintf(pair, sizeof(pair), "%s%s=%s", i == 0 ? "" : "&", names[i], encoded);
        strcat(signed_text, pair);
    }
    char hash[129];
    hmac_hex(signed_text, hash);
    if (tamper) hash[0] = hash[0] == 'a' ? 'b' : 'a';
    snprintf(out, size, "%s&vnp_SecureHash=%s&vnp_SecureHashType=HmacSHA512", signed_text, hash);
}

static void call_ipn(const char *query, char *rsp_code) {
    http_response_t *response = malloc(sizeof(*response));
    payment_http_handler("/vnpay/ipn", query, response);
    check_int("IPN trả HTTP 200", response->status, 200);
    check_true("IPN trả JSON", strstr(response->content_type, "json") != NULL);
    const char *key = strstr(response->body, "\"RspCode\":\"");
    snprintf(rsp_code, 4, "%.2s", key == NULL ? "??" : key + 11);
    free(response);
}

static void check_ipn(const char *name, const char *query, const char *expected_code) {
    char code[4];
    call_ipn(query, code);
    char label[96];
    snprintf(label, sizeof(label), "IPN %s: RspCode", name);
    check_text(label, code, expected_code);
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

static void test_ipn(void) {
    fixture_create(TEST_DB_PATH);
    sqlite3 *setup = NULL;
    sqlite3_open(TEST_DB_PATH, &setup);
    fixture_add_order(setup, 1, "PENDING_PAYMENT", "HELD", "PENDING");   // trả tiền thành công
    fixture_add_order(setup, 2, "PENDING_PAYMENT", "HELD", "PENDING");   // thanh toán thất bại, và thử chữ ký sai
    fixture_add_order(setup, 3, "EXPIRED", "AVAILABLE", "PENDING");      // IPN đến sau khi hết hạn
    fixture_add_order(setup, 4, "VERIFYING", "HELD", "PENDING");         // IPN đến khi đang đối soát
    sqlite3_close(setup);
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        exit(1);
    }
    setenv("VNPAY_TMN_CODE", TMN_CODE, 1);
    setenv("VNPAY_HASH_SECRET", HASH_SECRET, 1);

    char query[1536];
    make_query(query, sizeof(query), TMN_CODE, "2-1700000000", "100000000", "00", "00", true);
    check_ipn("sai chữ ký", query, "97");
    check_order("sai chữ ký không đổi gì", 2, "PENDING_PAYMENT", "HELD", "PENDING");

    make_query(query, sizeof(query), "OTHER", "2-1700000000", "100000000", "00", "00", false);
    check_ipn("sai merchant", query, "99");
    check_order("sai merchant không đổi gì", 2, "PENDING_PAYMENT", "HELD", "PENDING");

    make_query(query, sizeof(query), TMN_CODE, "999-1", "100000000", "00", "00", false);
    check_ipn("không có giao dịch", query, "01");

    make_query(query, sizeof(query), TMN_CODE, "1-1700000000", "100000001", "00", "00", false);
    check_ipn("sai số tiền", query, "04");
    check_order("sai số tiền không đổi gì", 1, "PENDING_PAYMENT", "HELD", "PENDING");

    // Thành công: cấp vé, ghi giao dịch, xếp email
    make_query(query, sizeof(query), TMN_CODE, "1-1700000000", "100000000", "00", "00", false);
    check_ipn("thành công", query, "00");
    check_order("thành công", 1, "PAID", "SOLD", "SUCCESS");
    check_int("thành công: một vé ISSUED", query_int("SELECT COUNT(*) FROM tickets WHERE order_item_id = 1 AND status = 'ISSUED'"), 1);
    check_true("thành công: ghi giờ IPN đầu tiên", query_int("SELECT ipn_received_at FROM payments WHERE order_id = 1") > 0);
    char text[64];
    query_text("SELECT vnp_transaction_no || '/' || bank_code || '/' || response_code FROM payments WHERE order_id = 1",
               text, sizeof(text));
    check_text("thành công: mã giao dịch, ngân hàng, mã phản hồi", text, "14000001/NCB/00");
    check_int("thành công: thông báo TICKET", query_int("SELECT COUNT(*) FROM notifications WHERE kind = 'TICKET'"), 1);
    check_int("thành công: một email trong hàng đợi", query_int("SELECT COUNT(*) FROM email_outbox WHERE to_email = 'a@x.vn' AND status = 'PENDING'"), 1);
    query_text("SELECT body FROM email_outbox LIMIT 1", text, sizeof(text));
    check_true("email có mã đặt chỗ", strstr(text, "BK0001") != NULL);

    // IPN lặp: không cấp vé lần hai
    check_ipn("lặp lại", query, "02");
    check_int("lặp lại: vẫn một vé", query_int("SELECT COUNT(*) FROM tickets"), 1);
    check_int("lặp lại: vẫn một email", query_int("SELECT COUNT(*) FROM email_outbox"), 1);
    check_int("lặp lại: vẫn một thông báo", query_int("SELECT COUNT(*) FROM notifications"), 1);

    // Thất bại: FAILED và nhả ghế
    make_query(query, sizeof(query), TMN_CODE, "2-1700000000", "100000000", "24", "02", false);
    check_ipn("thất bại", query, "00");
    check_order("thất bại", 2, "FAILED", "AVAILABLE", "FAILED");
    check_int("thất bại: không có vé", query_int("SELECT COUNT(*) FROM tickets WHERE order_item_id = 2"), 0);
    check_ipn("thất bại lặp lại", query, "02");

    // Đến muộn: tiền được ghi nhận, không cấp vé, có yêu cầu hoàn tiền toàn bộ
    make_query(query, sizeof(query), TMN_CODE, "3-1700000000", "100000000", "00", "00", false);
    check_ipn("đến muộn", query, "00");
    check_order("đến muộn", 3, "EXPIRED", "AVAILABLE", "SUCCESS");
    check_int("đến muộn: không cấp vé", query_int("SELECT COUNT(*) FROM tickets WHERE order_item_id = 3"), 0);
    check_int("đến muộn: yêu cầu hoàn tiền toàn bộ", query_int(
        "SELECT COUNT(*) FROM refunds WHERE reason = 'LATE_PAYMENT' AND status = 'REQUESTED' AND ticket_id IS NULL "
        "AND amount = 1000000 AND payment_id = (SELECT id FROM payments WHERE order_id = 3)"), 1);

    // Đơn đang VERIFYING vẫn chốt được bằng IPN
    make_query(query, sizeof(query), TMN_CODE, "4-1700000000", "100000000", "00", "00", false);
    check_ipn("khi đang đối soát", query, "00");
    check_order("khi đang đối soát", 4, "PAID", "SOLD", "SUCCESS");

    // Chưa cấu hình VNPAY: không xử lý
    unsetenv("VNPAY_HASH_SECRET");
    check_ipn("chưa cấu hình", query, "99");
    setenv("VNPAY_HASH_SECRET", HASH_SECRET, 1);
}

static void test_return(void) {
    http_response_t *response = malloc(sizeof(*response));
    char query[1536];
    long long paid_before = query_int("SELECT COUNT(*) FROM orders WHERE status = 'PAID'");

    make_query(query, sizeof(query), TMN_CODE, "9-1", "100000000", "00", "00", false);
    payment_http_handler("/vnpay/return", query, response);
    check_int("Return: HTTP 200", response->status, 200);
    check_true("Return: là HTML", strstr(response->content_type, "text/html") != NULL);
    check_true("Return: báo đã nhận thanh toán", strstr(response->body, "Đã nhận thanh toán") != NULL);

    make_query(query, sizeof(query), TMN_CODE, "9-1", "100000000", "24", "02", false);
    payment_http_handler("/vnpay/return", query, response);
    check_true("Return: báo chưa hoàn tất", strstr(response->body, "chưa hoàn tất") != NULL);

    make_query(query, sizeof(query), TMN_CODE, "9-1", "100000000", "00", "00", true);
    payment_http_handler("/vnpay/return", query, response);
    check_true("Return: sai chữ ký không tin kết quả", strstr(response->body, "Không xác minh") != NULL);

    check_int("Return không đổi trạng thái đơn", query_int("SELECT COUNT(*) FROM orders WHERE status = 'PAID'"), paid_before);

    // Return hợp lệ và thành công: PENDING_PAYMENT -> VERIFYING, không cấp vé; các trường hợp khác giữ nguyên
    fixture_add_order(db_get(), 5, "PENDING_PAYMENT", "HELD", "PENDING");
    make_query(query, sizeof(query), TMN_CODE, "5-1700000000", "100000000", "00", "00", true);
    payment_http_handler("/vnpay/return", query, response);
    check_order("Return sai chữ ký", 5, "PENDING_PAYMENT", "HELD", "PENDING");
    make_query(query, sizeof(query), TMN_CODE, "5-1700000000", "100000000", "24", "02", false);
    payment_http_handler("/vnpay/return", query, response);
    check_order("Return báo hủy", 5, "PENDING_PAYMENT", "HELD", "PENDING");
    make_query(query, sizeof(query), TMN_CODE, "5-1700000000", "100000000", "00", "00", false);
    payment_http_handler("/vnpay/return", query, response);
    check_order("Return thành công", 5, "VERIFYING", "HELD", "PENDING");
    check_true("Return thành công: tự tải lại để chờ", strstr(response->body, "http-equiv=\"refresh\"") != NULL);
    check_true("Return thành công: trang đủ, không bị cắt", strstr(response->body, "</html>") != NULL);
    check_int("Return thành công: chưa cấp vé", query_int("SELECT COUNT(*) FROM tickets WHERE order_item_id = 5"), 0);
    check_true("Return thành công: có hạn xác minh", query_int("SELECT verify_deadline FROM orders WHERE id = 5") > 0);
    check_ipn("sau Return", query, "00");
    check_order("IPN sau Return", 5, "PAID", "SOLD", "SUCCESS");
    payment_http_handler("/vnpay/return", query, response);
    check_order("Return sau khi đã PAID", 5, "PAID", "SOLD", "SUCCESS");
    check_true("Return sau khi đã PAID: báo thành công", strstr(response->body, "Thanh toán thành công") != NULL);
    check_true("Return sau khi đã PAID: có số tiền", strstr(response->body, "1.000.000 đ") != NULL);
    check_true("Return sau khi đã PAID: thôi tự tải lại", strstr(response->body, "http-equiv=\"refresh\"") == NULL);

    payment_http_handler("/khong/co", "", response);
    check_int("đường dẫn lạ: 404", response->status, 404);
    free(response);
}

static void test_request_line(void) {
    char path[64], query[128];
    check_true("GET có query", http_parse_request_line("GET /vnpay/ipn?a=1&b=2 HTTP/1.1\r\nHost: x\r\n\r\n", path,
               sizeof(path), query, sizeof(query)));
    check_text("tách đường dẫn", path, "/vnpay/ipn");
    check_text("tách query", query, "a=1&b=2");
    check_true("GET không query", http_parse_request_line("GET /vnpay/return HTTP/1.0\r\n\r\n", path, sizeof(path),
               query, sizeof(query)));
    check_text("không query: đường dẫn", path, "/vnpay/return");
    check_text("không query: query rỗng", query, "");
    check_true("POST bị từ chối", !http_parse_request_line("POST /x HTTP/1.1\r\n\r\n", path, sizeof(path), query, sizeof(query)));
    check_true("thiếu phiên bản HTTP bị từ chối", !http_parse_request_line("GET /x\r\n\r\n", path, sizeof(path), query, sizeof(query)));
    check_true("target không bắt đầu bằng / bị từ chối", !http_parse_request_line("GET x HTTP/1.1\r\n\r\n", path, sizeof(path), query, sizeof(query)));
    check_true("query quá dài bị từ chối", !http_parse_request_line("GET /x?aaaaaaaaaaaaaaaaaaaaaaaa HTTP/1.1\r\n\r\n",
               path, sizeof(path), query, 8));
}

int main(void) {
    test_request_line();
    test_ipn();
    test_return();
    if (failures == 0) printf("test_ipn: tất cả đạt\n");
    return failures == 0 ? 0 : 1;
}
