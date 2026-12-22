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

// Các trường tham gia chữ ký phản hồi refund, theo thứ tự tài liệu VNPAY (không có hai trường khuyến mãi như querydr)
static const char *const REFUND_RESPONSE_FIELDS[] = {
    "vnp_ResponseId", "vnp_Command", "vnp_ResponseCode", "vnp_Message", "vnp_TmnCode", "vnp_TxnRef", "vnp_Amount",
    "vnp_BankCode", "vnp_PayDate", "vnp_TransactionNo", "vnp_TransactionType", "vnp_TransactionStatus",
    "vnp_OrderInfo",
};
#define REFUND_RESPONSE_FIELD_COUNT (sizeof(REFUND_RESPONSE_FIELDS) / sizeof(REFUND_RESPONSE_FIELDS[0]))

static bool response_signature_matches(const char *hash_secret, const char *json) {
    char hash_input[HASH_INPUT_SIZE];
    size_t used = 0;
    for (size_t i = 0; i < REFUND_RESPONSE_FIELD_COUNT; i++) {
        char value[FIELD_SIZE] = "";
        payment_json_field(json, REFUND_RESPONSE_FIELDS[i], value, sizeof(value));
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

typedef enum {
    REFUND_RESULT_SUCCESS,     // 00
    REFUND_RESULT_REJECTED,    // VNPAY từ chối dứt khoát (không có giao dịch, sai số tiền, không cho hoàn)
    REFUND_RESULT_DUPLICATE,   // 94: VNPAY đã nhận yêu cầu này trước đó, chưa biết kết quả
    REFUND_RESULT_RETRY        // lỗi mạng, sai chữ ký, mã lỗi cấu hình: gửi lại sau
} refund_result_t;

static refund_result_t classify_response(const char *hash_secret, const char *json, char code[8]) {
    code[0] = '\0';
    if (!response_signature_matches(hash_secret, json)) {
        log_info("payment: phản hồi refund sai chữ ký, bỏ qua");
        return REFUND_RESULT_RETRY;
    }
    payment_json_field(json, "vnp_ResponseCode", code, 8);
    if (strcmp(code, "00") == 0) return REFUND_RESULT_SUCCESS;
    if (strcmp(code, "94") == 0) return REFUND_RESULT_DUPLICATE;
    if (strcmp(code, "91") == 0 || strcmp(code, "93") == 0 || strcmp(code, "95") == 0) return REFUND_RESULT_REJECTED;
    log_info("payment: refund trả mã %s, coi là chưa kết luận", code);
    return REFUND_RESULT_RETRY;
}

// ---------- Database ----------

static status_t begin_write(sqlite3 *db) {
    int rc = sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        log_info("payment: BEGIN IMMEDIATE (hoàn tiền): %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}

static status_t end_write(sqlite3 *db, status_t status) {
    if (status == STATUS_OK) {
        int rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
        if (rc != SQLITE_OK) {
            log_info("payment: COMMIT (hoàn tiền): %s", sqlite3_errmsg(db));
            status = db_status_from_sqlite(rc);
        }
    }
    if (status != STATUS_OK) sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
    return status;
}

// Chạy một câu lệnh ghi đã bind xong; trả số dòng bị đổi qua *changes (nếu không NULL)
static status_t run_update(sqlite3 *db, sqlite3_stmt *stmt, int *changes) {
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("payment: step hoàn tiền: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    if (changes != NULL) *changes = sqlite3_changes(db);
    return STATUS_OK;
}

static status_t prepare(sqlite3 *db, const char *sql, sqlite3_stmt **stmt) {
    int rc = sqlite3_prepare_v2(db, sql, -1, stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("payment: prepare hoàn tiền: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}

static status_t find_requested(sqlite3 *db, int64_t now, refund_job_t jobs[], size_t *count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = prepare(db,
        "SELECT r.id, r.payment_id, COALESCE(r.ticket_id, 0), r.amount, p.txn_ref, COALESCE(p.vnp_transaction_no, ''), "
        "p.created_at, p.amount FROM refunds r JOIN payments p ON p.id = r.payment_id "
        "WHERE r.status = 'REQUESTED' AND (r.updated_at = r.created_at OR r.updated_at <= ?1 - ?2) "
        "ORDER BY r.id LIMIT ?3", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, now);
    sqlite3_bind_int(stmt, 2, RETRY_SECONDS);
    sqlite3_bind_int(stmt, 3, MAX_REFUNDS_PER_RUN);

    *count = 0;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        refund_job_t *job = &jobs[(*count)++];
        job->refund_id = sqlite3_column_int64(stmt, 0);
        job->payment_id = sqlite3_column_int64(stmt, 1);
        job->ticket_id = sqlite3_column_int64(stmt, 2);
        job->amount = sqlite3_column_int64(stmt, 3);
        snprintf(job->txn_ref, sizeof(job->txn_ref), "%s", (const char *)sqlite3_column_text(stmt, 4));
        snprintf(job->transaction_no, sizeof(job->transaction_no), "%s", (const char *)sqlite3_column_text(stmt, 5));
        job->payment_created_at = sqlite3_column_int64(stmt, 6);
        job->payment_amount = sqlite3_column_int64(stmt, 7);
        snprintf(job->request_id, sizeof(job->request_id), "RF%lld", (long long)job->refund_id);
    }
    status = rc == SQLITE_DONE ? STATUS_OK : db_status_from_sqlite(rc);
    if (rc != SQLITE_DONE) log_info("payment: step find_requested: %s", sqlite3_errmsg(db));
    sqlite3_finalize(stmt);
    return status;
}

// REQUESTED -> SENT và vé CANCEL_REQUESTED -> REFUNDING. *claimed = false nếu nơi khác đã nhận việc này.
static status_t claim(sqlite3 *db, const refund_job_t *job, int64_t now, bool *claimed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = prepare(db,
        "UPDATE refunds SET status = 'SENT', request_id = ?2, updated_at = ?3 WHERE id = ?1 AND status = 'REQUESTED'",
        &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, job->refund_id);
    sqlite3_bind_text(stmt, 2, job->request_id, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 3, now);
    int changes = 0;
    status = run_update(db, stmt, &changes);
    if (status != STATUS_OK) return status;
    *claimed = changes == 1;
    if (!*claimed || job->ticket_id == 0) return STATUS_OK;

    status = prepare(db, "UPDATE tickets SET status = 'REFUNDING', updated_at = ?2 WHERE id = ?1 AND status = 'CANCEL_REQUESTED'",
                     &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, job->ticket_id);
    sqlite3_bind_int64(stmt, 2, now);
    return run_update(db, stmt, NULL);
}

// Lỗi mạng: trả về REQUESTED và vé về CANCEL_REQUESTED, ghi updated_at để lần sau chờ RETRY_SECONDS
static status_t release_claim(sqlite3 *db, const refund_job_t *job, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = prepare(db, "UPDATE refunds SET status = 'REQUESTED', updated_at = ?2 WHERE id = ?1 AND status = 'SENT'",
                              &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, job->refund_id);
    sqlite3_bind_int64(stmt, 2, now);
    status = run_update(db, stmt, NULL);
    if (status != STATUS_OK || job->ticket_id == 0) return status;

    status = prepare(db, "UPDATE tickets SET status = 'CANCEL_REQUESTED', updated_at = ?2 WHERE id = ?1 AND status = 'REFUNDING'",
                     &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, job->ticket_id);
    sqlite3_bind_int64(stmt, 2, now);
    return run_update(db, stmt, NULL);
}

typedef struct {
    int64_t user_id;
    int64_t notification_id;
    char ticket_no[TICKET_NUMBER_SIZE];   // rỗng khi hoàn cả giao dịch
    char message[NOTIFICATION_MESSAGE_SIZE];
} finished_refund_t;

// Chủ của giao dịch (qua đơn và đặt chỗ) và số vé (nếu có)
static status_t load_owner(sqlite3 *db, const refund_job_t *job, finished_refund_t *finished) {
    sqlite3_stmt *stmt = NULL;
    status_t status = prepare(db,
        "SELECT b.user_id, COALESCE((SELECT ticket_no FROM tickets WHERE id = ?2), '') "
        "FROM payments p JOIN orders o ON o.id = p.order_id JOIN bookings b ON b.id = o.booking_id WHERE p.id = ?1",
        &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, job->payment_id);
    sqlite3_bind_int64(stmt, 2, job->ticket_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        finished->user_id = sqlite3_column_int64(stmt, 0);
        snprintf(finished->ticket_no, sizeof(finished->ticket_no), "%s", (const char *)sqlite3_column_text(stmt, 1));
    }
    else {
        log_info("payment: không tìm thấy chủ của giao dịch %lld", (long long)job->payment_id);
        status = rc == SQLITE_DONE ? STATUS_INTERNAL_ERROR : db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// Ghi kết quả cuối: refunds, vé, thông báo REFUND. *changed = false nếu đã có kết quả từ trước.
static status_t finish(sqlite3 *db, const refund_job_t *job, bool is_success, const char *code, int64_t now,
                       finished_refund_t *finished, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = prepare(db,
        "UPDATE refunds SET status = ?2, response_code = ?3, updated_at = ?4 WHERE id = ?1 AND status = 'SENT'", &stmt);
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, job->refund_id);
    sqlite3_bind_text(stmt, 2, is_success ? "SUCCESS" : "REJECTED", -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, code, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 4, now);
    int changes = 0;
    status = run_update(db, stmt, &changes);
    if (status != STATUS_OK) return status;
    *changed = changes == 1;
    if (!*changed) return STATUS_OK;

    if (job->ticket_id != 0) {
        status = prepare(db, "UPDATE tickets SET status = ?2, updated_at = ?3 WHERE id = ?1 AND status = 'REFUNDING'", &stmt);
        if (status != STATUS_OK) return status;
        sqlite3_bind_int64(stmt, 1, job->ticket_id);
        sqlite3_bind_text(stmt, 2, is_success ? "REFUNDED" : "REFUND_REJECTED", -1, SQLITE_STATIC);
        sqlite3_bind_int64(stmt, 3, now);
        status = run_update(db, stmt, NULL);
        if (status != STATUS_OK) return status;
    }

    status = load_owner(db, job, finished);
    if (status != STATUS_OK) return status;
    if (finished->ticket_no[0] != '\0') {
        snprintf(finished->message, sizeof(finished->message), is_success
                 ? "Vé %s đã được hoàn %lld đ về phương thức thanh toán"
                 : "Yêu cầu hoàn tiền vé %s (%lld đ) bị VNPAY từ chối", finished->ticket_no, (long long)job->amount);
    }
    else {
        snprintf(finished->message, sizeof(finished->message), is_success
                 ? "Giao dịch %s đã được hoàn %lld đ do thanh toán đến sau khi đơn hết hạn"
                 : "Yêu cầu hoàn tiền giao dịch %s (%lld đ) bị VNPAY từ chối", job->txn_ref, (long long)job->amount);
    }
    return notify_create(db, finished->user_id, "REFUND", finished->message, 0, now, &finished->notification_id);
}

// ---------- Việc nền ----------

static void send_one(sqlite3 *db, const refund_job_t *job, const char *tmn_code, const char *hash_secret) {
    int64_t now = (int64_t)time(NULL);
    bool claimed = false;
    if (begin_write(db) != STATUS_OK) return;
    status_t status = end_write(db, claim(db, job, now, &claimed));
    if (status != STATUS_OK || !claimed) return;

    const char *type = job->amount == job->payment_amount ? "02" : "03";
    char request[REQUEST_JSON_SIZE];
    status = payment_build_refund_request(tmn_code, hash_secret, job->request_id, type, job->txn_ref, job->amount,
                                          job->transaction_no, job->payment_created_at, REFUND_CREATE_BY, now,
                                          REFUND_IP_ADDRESS, request, sizeof(request));
    refund_result_t result = REFUND_RESULT_RETRY;
    char code[8] = "";
    if (status == STATUS_OK) {
        char response[RESPONSE_SIZE];
        status = https_post(config_vnpay_refund_url(), "application/json", request, REFUND_TIMEOUT_SECONDS, response,
                            sizeof(response));
        if (status == STATUS_OK) result = classify_response(hash_secret, response, code);
        else log_info("payment: gọi refund cho %s lỗi (mã %d)", job->txn_ref, (int)status);
    }
    else {
        log_info("payment: không dựng được request refund cho %s (mã %d)", job->txn_ref, (int)status);
    }

    now = (int64_t)time(NULL);
    if (result == REFUND_RESULT_DUPLICATE) {
        log_info("payment: VNPAY báo đã nhận yêu cầu hoàn tiền %lld (mã 94), giữ SENT chờ kiểm tra thủ công",
                 (long long)job->refund_id);
        return;
    }
    if (result == REFUND_RESULT_RETRY) {
        if (begin_write(db) == STATUS_OK) end_write(db, release_claim(db, job, now));
        return;
    }

    finished_refund_t finished;
    bool changed = false;
    bool is_success = result == REFUND_RESULT_SUCCESS;
    if (begin_write(db) != STATUS_OK) return;   // yêu cầu vẫn SENT; ghi lại kết quả ở lần chạy sau là việc thủ công
    status = end_write(db, finish(db, job, is_success, code, now, &finished, &changed));
    if (status != STATUS_OK) {
        log_info("payment: ĐÃ GỬI hoàn tiền %lld (mã %s) nhưng không ghi được kết quả (mã %d)",
                 (long long)job->refund_id, code, (int)status);
        return;
    }
    if (!changed) return;
    log_info("payment: hoàn tiền %lld -> %s", (long long)job->refund_id, is_success ? "SUCCESS" : "REJECTED");
    if (finished.ticket_no[0] != '\0') {
        push_refund(finished.user_id, finished.ticket_no, is_success ? "REFUNDED" : "REFUND_REJECTED", job->amount,
                    finished.notification_id);
    }
}

void payment_send_refunds(void) {
    const char *tmn_code = config_vnpay_tmn_code();
    const char *hash_secret = config_vnpay_hash_secret();
    if (tmn_code == NULL || hash_secret == NULL) return;   // chưa cấu hình VNPAY: yêu cầu nằm lại hàng đợi
    sqlite3 *db = db_get();
    if (db == NULL) return;

    refund_job_t jobs[MAX_REFUNDS_PER_RUN];
    size_t count = 0;
    if (find_requested(db, (int64_t)time(NULL), jobs, &count) != STATUS_OK) return;
    for (size_t i = 0; i < count; i++) send_one(db, &jobs[i], tmn_code, hash_secret);
}
