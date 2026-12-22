#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "payment.h"
#include "payment_internal.h"
#include "log.h"

// ---------- querydr (API truy vấn giao dịch của VNPAY) ----------
// Tài liệu: https://sandbox.vnpayment.vn/apis/docs/truy-van-hoan-tien/querydr&refund.html
// Request là JSON; vnp_SecureHash = HMAC-SHA512(khóa bí mật, các trường nối bằng "|" theo thứ tự cố định).

#define QUERY_VERSION "2.1.0"
#define QUERY_IP_ADDRESS "127.0.0.1"
#define HASH_INPUT_SIZE 1536
#define FIELD_SIZE 256

// ---------- Dựng request ----------

// txn_ref đi thẳng vào JSON và vnp_OrderInfo nên chỉ nhận ký tự an toàn, khỏi cần thoát ký tự
static bool is_safe_token(const char *text) {
    if (*text == '\0') return false;
    for (; *text != '\0'; text++) {
        if (!isalnum((unsigned char)*text) && *text != '-' && *text != '_') return false;
    }
    return true;
}

status_t payment_build_query_request(const char *tmn_code, const char *hash_secret, const char *request_id,
                                     const char *txn_ref, int64_t transaction_time, int64_t now,
                                     const char *ip_address, char *json, size_t json_size) {
    if (!is_safe_token(txn_ref) || !is_safe_token(tmn_code) || !is_safe_token(request_id)) {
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
