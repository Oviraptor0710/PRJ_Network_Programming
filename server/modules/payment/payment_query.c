#include <ctype.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <openssl/crypto.h>
#include "payment.h"
#include "payment_internal.h"
#include "config.h"
#include "https.h"
#include "log.h"

// ---------- querydr (API truy vấn giao dịch của VNPAY) ----------
// Tài liệu: https://sandbox.vnpayment.vn/apis/docs/truy-van-hoan-tien/querydr&refund.html
// Request là JSON; vnp_SecureHash = HMAC-SHA512(khóa bí mật, các trường nối bằng "|" theo thứ tự cố định).

#define QUERY_VERSION "2.1.0"
#define QUERY_IP_ADDRESS "127.0.0.1"
#define QUERY_TIMEOUT_SECONDS 5
#define QUERY_REQUEST_ID_SIZE 33          // vnp_RequestId tối đa 32 ký tự
#define REQUEST_JSON_SIZE 1536
#define RESPONSE_SIZE 4096
#define HASH_INPUT_SIZE 1536
#define FIELD_SIZE 256

// ---------- Dựng request ----------

bool payment_is_safe_token(const char *text) {
    if (*text == '\0') return false;
    for (; *text != '\0'; text++) {
        if (!isalnum((unsigned char)*text) && *text != '-' && *text != '_') return false;
    }
    return true;
}

status_t payment_build_query_request(const char *tmn_code, const char *hash_secret, const char *request_id,
                                     const char *txn_ref, int64_t transaction_time, int64_t now,
                                     const char *ip_address, char *json, size_t json_size) {
    if (!payment_is_safe_token(txn_ref) || !payment_is_safe_token(tmn_code) || !payment_is_safe_token(request_id)) {
        return STATUS_INVALID_VALUE;
    }
    char transaction_date[DATE_TIME_SIZE], create_date[DATE_TIME_SIZE];
    status_t status = payment_format_vietnam_time(transaction_time, transaction_date);
    if (status != STATUS_OK) return status;
    status = payment_format_vietnam_time(now, create_date);
    if (status != STATUS_OK) return status;

    char order_info[FIELD_SIZE];
    snprintf(order_info, sizeof(order_info), "Truy van ket qua giao dich %s", txn_ref);

    // Thứ tự theo tài liệu: RequestId|Version|Command|TmnCode|TxnRef|TransactionDate|CreateDate|IpAddr|OrderInfo
    char hash_input[HASH_INPUT_SIZE];
    int length = snprintf(hash_input, sizeof(hash_input), "%s|%s|%s|%s|%s|%s|%s|%s|%s", request_id, QUERY_VERSION,
                          "querydr", tmn_code, txn_ref, transaction_date, create_date, ip_address, order_info);
    if (length < 0 || (size_t)length >= sizeof(hash_input)) return STATUS_TRUNCATED;
    char signature[SIGNATURE_HEX_SIZE];
    status = payment_sign(hash_secret, hash_input, signature);
    if (status != STATUS_OK) return status;

    length = snprintf(json, json_size,
        "{\"vnp_RequestId\":\"%s\",\"vnp_Version\":\"%s\",\"vnp_Command\":\"querydr\","
        "\"vnp_TmnCode\":\"%s\",\"vnp_TxnRef\":\"%s\",\"vnp_OrderInfo\":\"%s\","
        "\"vnp_TransactionDate\":\"%s\",\"vnp_CreateDate\":\"%s\",\"vnp_IpAddr\":\"%s\","
        "\"vnp_SecureHash\":\"%s\"}",
        request_id, QUERY_VERSION, tmn_code, txn_ref, order_info, transaction_date, create_date, ip_address, signature);
    return length < 0 || (size_t)length >= json_size ? STATUS_TRUNCATED : STATUS_OK;
}

// ---------- Đọc phản hồi ----------

// Lấy giá trị của "name" trong JSON phẳng một tầng: chuỗi "..." hoặc số. Không giải mã \uXXXX (VNPAY trả ASCII).
// Trả false nếu không có khóa. Giá trị dài quá out_size thì bị cắt.
bool payment_json_field(const char *json, const char *name, char *out, size_t out_size) {
    char key[64];
    snprintf(key, sizeof(key), "\"%s\"", name);
    const char *cursor = strstr(json, key);
    if (cursor == NULL) return false;
    cursor += strlen(key);
    while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') cursor++;
    if (*cursor != ':') return false;
    cursor++;
    while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') cursor++;

    size_t used = 0;
    if (*cursor == '"') {
        cursor++;
        while (*cursor != '\0' && *cursor != '"') {
            if (*cursor == '\\' && (cursor[1] == '"' || cursor[1] == '\\')) cursor++;   // bỏ dấu gạch chéo của chuỗi thoát (dấu nháy kép, gạch chéo ngược)
            if (used + 1 < out_size) out[used++] = *cursor;
            cursor++;
        }
        if (*cursor != '"') return false;   // chuỗi không đóng: JSON hỏng
    }
    else {
        while (*cursor != '\0' && *cursor != ',' && *cursor != '}' && !isspace((unsigned char)*cursor)) {
            if (used + 1 < out_size) out[used++] = *cursor;
            cursor++;
        }
    }
    out[used] = '\0';
    return true;
}

bool payment_response_is_signed(const char *hash_secret, const char *json, const char *const fields[], size_t field_count) {
    char hash_input[HASH_INPUT_SIZE];
    size_t used = 0;
    for (size_t i = 0; i < field_count; i++) {
        char value[FIELD_SIZE] = "";
        payment_json_field(json, fields[i], value, sizeof(value));
        int written = snprintf(hash_input + used, sizeof(hash_input) - used, "%s%s", i == 0 ? "" : "|", value);
        if (written < 0 || (size_t)written >= sizeof(hash_input) - used) return false;
        used += (size_t)written;
    }
    char expected[SIGNATURE_HEX_SIZE];
    if (payment_sign(hash_secret, hash_input, expected) != STATUS_OK) return false;

    char received[SIGNATURE_HEX_SIZE] = "";
    if (!payment_json_field(json, "vnp_SecureHash", received, sizeof(received))) return false;
    for (char *c = received; *c != '\0'; c++) *c = (char)tolower((unsigned char)*c);
    size_t length = strlen(expected);
    return strlen(received) == length && CRYPTO_memcmp(expected, received, length) == 0;
}

// Các trường tham gia chữ ký phản hồi, theo thứ tự tài liệu VNPAY. Trường không có được coi là chuỗi rỗng.
static const char *const RESPONSE_HASH_FIELDS[] = {
    "vnp_ResponseId", "vnp_Command", "vnp_ResponseCode", "vnp_Message", "vnp_TmnCode", "vnp_TxnRef", "vnp_Amount",
    "vnp_BankCode", "vnp_PayDate", "vnp_TransactionNo", "vnp_TransactionType", "vnp_TransactionStatus",
    "vnp_OrderInfo", "vnp_PromotionCode", "vnp_PromotionAmount",
};
#define RESPONSE_HASH_FIELD_COUNT (sizeof(RESPONSE_HASH_FIELDS) / sizeof(RESPONSE_HASH_FIELDS[0]))

status_t payment_parse_query_response(const char *hash_secret, const char *json, const char *expected_txn_ref,
                                      int64_t expected_amount, payment_query_result_t *result) {
    if (!payment_response_is_signed(hash_secret, json, RESPONSE_HASH_FIELDS, RESPONSE_HASH_FIELD_COUNT)) {
        // Mã chỉ để tìm lỗi: phản hồi không đúng chữ ký thì không được dùng để đổi trạng thái đơn
        char code[8] = "";
        payment_json_field(json, "vnp_ResponseCode", code, sizeof(code));
        // VNPAY báo lỗi hệ thống (mã 99) thì không ký phản hồi: đừng để log chỉ nhầm sang khóa bí mật
        bool is_unsigned = strstr(json, "\"vnp_SecureHash\"") == NULL;
        log_info(is_unsigned ? "payment: querydr báo lỗi và không ký phản hồi (mã %s), sẽ hỏi lại"
                             : "payment: phản hồi querydr không đúng chữ ký (mã %s), bỏ qua", code);
        return STATUS_GATEWAY_UNAVAILABLE;
    }
    char response_code[FIELD_SIZE] = "";
    payment_json_field(json, "vnp_ResponseCode", response_code, sizeof(response_code));

    memset(result, 0, sizeof(*result));
    if (strcmp(response_code, "91") == 0) {
        result->outcome = PAYMENT_QUERY_NOT_FOUND;
        return STATUS_OK;
    }
    if (strcmp(response_code, "00") != 0) {
        log_info("payment: querydr trả mã lỗi truy vấn %s", response_code);
        return STATUS_GATEWAY_UNAVAILABLE;
    }

    // Đúng mã giao dịch và đúng số tiền (docs/business-rules.md mục 3.4, quy tắc 3)
    char txn_ref[FIELD_SIZE] = "", amount_text[FIELD_SIZE] = "";
    payment_json_field(json, "vnp_TxnRef", txn_ref, sizeof(txn_ref));
    payment_json_field(json, "vnp_Amount", amount_text, sizeof(amount_text));
    char *end = NULL;
    long long amount = strtoll(amount_text, &end, 10);
    if (strcmp(txn_ref, expected_txn_ref) != 0 || amount_text[0] == '\0' || *end != '\0'
        || amount != (long long)expected_amount * VNPAY_AMOUNT_FACTOR) {
        log_info("payment: phản hồi querydr không khớp giao dịch %s (mã %s, số tiền %s)", expected_txn_ref, txn_ref,
                 amount_text);
        return STATUS_GATEWAY_UNAVAILABLE;
    }

    payment_json_field(json, "vnp_TransactionNo", result->transaction_no, sizeof(result->transaction_no));
    payment_json_field(json, "vnp_BankCode", result->bank_code, sizeof(result->bank_code));
    payment_json_field(json, "vnp_TransactionStatus", result->status_code, sizeof(result->status_code));

    // 00 thành công; 02 lỗi, không thu tiền. Mọi mã khác (01 chưa hoàn tất, 04 đảo: có thể đã trừ tiền, 07 nghi gian
    // lận, mã lạ...) chưa đủ chắc để nhả ghế hoặc cấp vé nên giữ nguyên chờ lần hỏi sau.
    if (strcmp(result->status_code, "00") == 0) result->outcome = PAYMENT_QUERY_PAID;
    else if (strcmp(result->status_code, "02") == 0) result->outcome = PAYMENT_QUERY_FAILED;
    else result->outcome = PAYMENT_QUERY_PENDING;
    return STATUS_OK;
}

// ---------- Gọi VNPAY ----------

status_t payment_query(const char *txn_ref, int64_t created_at, int64_t amount, payment_query_result_t *result) {
    const char *tmn_code = config_vnpay_tmn_code();
    const char *hash_secret = config_vnpay_hash_secret();
    if (tmn_code == NULL || hash_secret == NULL) {
        log_info("payment: chưa cấu hình VNPAY_TMN_CODE hoặc VNPAY_HASH_SECRET, chưa hỏi được querydr");
        return STATUS_GATEWAY_UNAVAILABLE;
    }

    // vnp_RequestId không được trùng trong ngày: giờ Unix + bộ đếm của tiến trình
    static atomic_uint counter;
    int64_t now = (int64_t)time(NULL);
    char request_id[QUERY_REQUEST_ID_SIZE];
    snprintf(request_id, sizeof(request_id), "%lld%u", (long long)now, atomic_fetch_add(&counter, 1U));

    char request[REQUEST_JSON_SIZE];
    status_t status = payment_build_query_request(tmn_code, hash_secret, request_id, txn_ref, created_at, now,
                                                  QUERY_IP_ADDRESS, request, sizeof(request));
    if (status != STATUS_OK) return status;

    char response[RESPONSE_SIZE];
    status = https_post(config_vnpay_query_url(), "application/json", request, QUERY_TIMEOUT_SECONDS, response,
                        sizeof(response));
    if (status != STATUS_OK) {
        log_info("payment: gọi querydr cho %s lỗi (mã %d)", txn_ref, (int)status);
        return status == STATUS_TRUNCATED || status == STATUS_OUT_OF_MEMORY ? STATUS_INTERNAL_ERROR
                                                                              : STATUS_GATEWAY_UNAVAILABLE;
    }
    return payment_parse_query_response(hash_secret, response, txn_ref, amount, result);
}
