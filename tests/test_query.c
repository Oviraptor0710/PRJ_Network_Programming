#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <openssl/hmac.h>
#include "payment.h"

// Kiểm thử request và phản hồi querydr (chữ ký, mã giao dịch, số tiền). Chạy từ thư mục gốc của dự án: make test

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

int main(void) {
    test_query_request_and_response();

    if (failures == 0) {
        printf("test_query: tất cả đạt\n");
        return 0;
    }
    printf("test_query: %d lỗi\n", failures);
    return 1;
}
