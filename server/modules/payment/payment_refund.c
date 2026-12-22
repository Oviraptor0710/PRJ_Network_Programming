#include <ctype.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <openssl/crypto.h>
#include <sqlite3.h>
#include "payment.h"
#include "payment_internal.h"
#include "config.h"
#include "db.h"
#include "https.h"
#include "log.h"
#include "notify.h"
#include "push.h"

// ---------- Hoàn tiền qua API refund của VNPAY (docs/business-rules.md mục 4.4, 5) ----------
//
// Hủy vé (CANCEL) chỉ ghi dòng refunds REQUESTED và đặt vé CANCEL_REQUESTED, rồi trả lời client ngay. Việc nền ở đây
// gửi yêu cầu sang VNPAY: không giữ transaction trong lúc gọi mạng. Trạng thái:
//   refunds: REQUESTED -> SENT (đã nhận việc, đang gọi VNPAY) -> SUCCESS hoặc REJECTED
//   tickets: CANCEL_REQUESTED -> REFUNDING -> REFUNDED hoặc REFUND_REJECTED
// Lỗi mạng trước khi có kết luận thì trả về REQUESTED để lần sau gửi lại.

#define REFUND_VERSION "2.1.0"
#define REFUND_IP_ADDRESS "127.0.0.1"
#define REFUND_CREATE_BY "airline-system"
#define REFUND_TIMEOUT_SECONDS 10
#define MAX_REFUNDS_PER_RUN 5
#define RETRY_SECONDS 60          // sau lỗi mạng, chờ chừng này giây mới gửi lại
#define VNPAY_REQUEST_ID_SIZE 33  // vnp_RequestId tối đa 32 ký tự
#define REQUEST_JSON_SIZE 1536
#define RESPONSE_SIZE 4096
#define HASH_INPUT_SIZE 1536
#define FIELD_SIZE 256
#define VNPAY_AMOUNT_FACTOR 100

typedef struct {
    int64_t refund_id;
    int64_t payment_id;
    int64_t ticket_id;          // 0: hoàn cả giao dịch (tiền đến muộn)
    int64_t amount;             // số tiền hoàn
    char txn_ref[TXN_REF_SIZE];
    char transaction_no[32];
    int64_t payment_created_at;
    int64_t payment_amount;
    char request_id[VNPAY_REQUEST_ID_SIZE];
} refund_job_t;

static bool is_safe_token(const char *text) {
    if (*text == '\0') return false;
    for (; *text != '\0'; text++) {
        if (!isalnum((unsigned char)*text) && *text != '-' && *text != '_') return false;
    }
    return true;
}

// ---------- Yêu cầu hoàn tiền muộn ----------

status_t payment_request_late_refund(sqlite3 *db, int64_t payment_id, int64_t amount, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "INSERT INTO refunds (payment_id, ticket_id, amount, fee, reason, status, created_at, updated_at) "
        "VALUES (?1, NULL, ?2, 0, 'LATE_PAYMENT', 'REQUESTED', ?3, ?3)", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("payment: prepare request_late_refund: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    sqlite3_bind_int64(stmt, 1, payment_id);
    sqlite3_bind_int64(stmt, 2, amount);
    sqlite3_bind_int64(stmt, 3, now);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("payment: step request_late_refund: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}

// ---------- Dựng request và đọc phản hồi ----------

status_t payment_build_refund_request(const char *tmn_code, const char *hash_secret, const char *request_id,
                                      const char *transaction_type, const char *txn_ref, int64_t amount,
                                      const char *transaction_no, int64_t transaction_time, const char *create_by,
                                      int64_t now, const char *ip_address, char *json, size_t json_size) {
    if (!is_safe_token(txn_ref) || !is_safe_token(tmn_code) || !is_safe_token(request_id)
        || !is_safe_token(create_by) || (transaction_no[0] != '\0' && !is_safe_token(transaction_no))
        || (strcmp(transaction_type, "02") != 0 && strcmp(transaction_type, "03") != 0)) {
        return STATUS_INVALID_VALUE;
    }
    char transaction_date[DATE_TIME_SIZE], create_date[DATE_TIME_SIZE];
    status_t status = payment_format_vietnam_time(transaction_time, transaction_date);
    if (status != STATUS_OK) return status;
    status = payment_format_vietnam_time(now, create_date);
    if (status != STATUS_OK) return status;

    char amount_text[32], order_info[FIELD_SIZE];
    snprintf(amount_text, sizeof(amount_text), "%lld", (long long)(amount * VNPAY_AMOUNT_FACTOR));
    snprintf(order_info, sizeof(order_info), "Hoan tien giao dich %s", txn_ref);

    // Thứ tự theo tài liệu: RequestId|Version|Command|TmnCode|TransactionType|TxnRef|Amount|TransactionNo|
    // TransactionDate|CreateBy|CreateDate|IpAddr|OrderInfo
    char hash_input[HASH_INPUT_SIZE];
    int length = snprintf(hash_input, sizeof(hash_input), "%s|%s|%s|%s|%s|%s|%s|%s|%s|%s|%s|%s|%s", request_id,
                          REFUND_VERSION, "refund", tmn_code, transaction_type, txn_ref, amount_text, transaction_no,
                          transaction_date, create_by, create_date, ip_address, order_info);
    if (length < 0 || (size_t)length >= sizeof(hash_input)) return STATUS_TRUNCATED;
    char signature[SIGNATURE_HEX_SIZE];
    status = payment_sign(hash_secret, hash_input, signature);
    if (status != STATUS_OK) return status;

    length = snprintf(json, json_size,
        "{\"vnp_RequestId\":\"%s\",\"vnp_Version\":\"%s\",\"vnp_Command\":\"refund\",\"vnp_TmnCode\":\"%s\","
        "\"vnp_TransactionType\":\"%s\",\"vnp_TxnRef\":\"%s\",\"vnp_Amount\":\"%s\",\"vnp_OrderInfo\":\"%s\","
        "\"vnp_TransactionNo\":\"%s\",\"vnp_TransactionDate\":\"%s\",\"vnp_CreateBy\":\"%s\","
        "\"vnp_CreateDate\":\"%s\",\"vnp_IpAddr\":\"%s\",\"vnp_SecureHash\":\"%s\"}",
        request_id, REFUND_VERSION, tmn_code, transaction_type, txn_ref, amount_text, order_info, transaction_no,
        transaction_date, create_by, create_date, ip_address, signature);
    return length < 0 || (size_t)length >= json_size ? STATUS_TRUNCATED : STATUS_OK;
}
