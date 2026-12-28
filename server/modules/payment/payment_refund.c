#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "payment.h"
#include "payment_internal.h"
#include "payment_repo.h"
#include "booking.h"
#include "config.h"
#include "db.h"
#include "https.h"
#include "log.h"
#include "notify.h"
#include "push.h"

// ---------- Hoàn tiền qua API refund của VNPAY (docs/business-rules.md mục 4.4, 5) ----------
//
// Hủy vé (CANCEL_TICKET) chỉ ghi dòng refunds REQUESTED và đặt vé CANCEL_REQUESTED, rồi trả lời client ngay. Việc nền ở đây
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

// ---------- Dựng request và đọc phản hồi ----------

status_t payment_build_refund_request(const char *tmn_code, const char *hash_secret, const char *request_id,
                                      const char *transaction_type, const char *txn_ref, int64_t amount,
                                      const char *transaction_no, int64_t transaction_time, const char *create_by,
                                      int64_t now, const char *ip_address, char *json, size_t json_size) {
    if (!payment_is_safe_token(txn_ref) || !payment_is_safe_token(tmn_code) || !payment_is_safe_token(request_id)
        || !payment_is_safe_token(create_by) || (transaction_no[0] != '\0' && !payment_is_safe_token(transaction_no))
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

typedef enum {
    REFUND_RESULT_SUCCESS,     // 00
    REFUND_RESULT_REJECTED,    // VNPAY từ chối dứt khoát (không có giao dịch, sai số tiền, không cho hoàn)
    REFUND_RESULT_DUPLICATE,   // 94: VNPAY đã nhận yêu cầu này trước đó, chưa biết kết quả
    REFUND_RESULT_RETRY        // lỗi mạng, sai chữ ký, mã lỗi cấu hình: gửi lại sau
} refund_result_t;

static refund_result_t classify_response(const char *hash_secret, const char *json, char code[8]) {
    code[0] = '\0';
    if (!payment_response_is_signed(hash_secret, json, REFUND_RESPONSE_FIELDS, REFUND_RESPONSE_FIELD_COUNT)) {
        // Mã và lời báo chỉ để tìm lỗi: phản hồi không đúng chữ ký thì không được dùng để đổi trạng thái khoản hoàn
        char unverified_code[8] = "", message[FIELD_SIZE] = "";
        payment_json_field(json, "vnp_ResponseCode", unverified_code, sizeof(unverified_code));
        payment_json_field(json, "vnp_Message", message, sizeof(message));
        for (char *c = message; *c != '\0'; c++) {
            if ((unsigned char)*c < 0x20) *c = ' ';      // lời báo từ bên ngoài không được tạo thêm dòng log
        }
        bool is_unsigned = strstr(json, "\"vnp_SecureHash\"") == NULL;
        log_info(is_unsigned ? "payment: VNPAY báo lỗi refund và không ký phản hồi (mã %s: %s), sẽ gửi lại"
                             : "payment: phản hồi refund sai chữ ký (mã %s: %s), sẽ gửi lại", unverified_code, message);
        return REFUND_RESULT_RETRY;
    }
    payment_json_field(json, "vnp_ResponseCode", code, 8);
    if (strcmp(code, "00") == 0) return REFUND_RESULT_SUCCESS;
    if (strcmp(code, "94") == 0) return REFUND_RESULT_DUPLICATE;
    if (strcmp(code, "91") == 0 || strcmp(code, "93") == 0 || strcmp(code, "95") == 0) return REFUND_RESULT_REJECTED;
    log_info("payment: refund trả mã %s, coi là chưa kết luận", code);
    return REFUND_RESULT_RETRY;
}

// ---------- Đổi trạng thái, trong transaction của người gọi ----------

// REQUESTED -> SENT và vé CANCEL_REQUESTED -> REFUNDING. *claimed = false nếu nơi khác đã nhận việc này.
static status_t claim(sqlite3 *db, const refund_job_t *job, const char *request_id, int64_t now, bool *claimed) {
    status_t status = payment_repo_claim_refund(db, job->refund_id, request_id, now, claimed);
    if (status != STATUS_OK || !*claimed || job->ticket_id == 0) return status;
    return booking_set_refund_status(db, job->ticket_id, "CANCEL_REQUESTED", "REFUNDING", now);
}

// Chưa có kết luận: trả về REQUESTED và vé về CANCEL_REQUESTED, lần sau chờ RETRY_SECONDS rồi gửi lại
static status_t release_claim(sqlite3 *db, const refund_job_t *job, int64_t now) {
    bool changed = false;
    status_t status = payment_repo_finish_refund(db, job->refund_id, "REQUESTED", "", now, &changed);
    if (status != STATUS_OK || !changed || job->ticket_id == 0) return status;
    return booking_set_refund_status(db, job->ticket_id, "REFUNDING", "CANCEL_REQUESTED", now);
}

// Ghi kết quả cuối: refunds, vé, thông báo REFUND. *changed = false nếu đã có kết quả từ trước.
static status_t finish(sqlite3 *db, const refund_job_t *job, bool is_success, const char *code, int64_t now,
                       int64_t *notification_id, bool *changed) {
    status_t status = payment_repo_finish_refund(db, job->refund_id, is_success ? "SUCCESS" : "REJECTED", code, now, changed);
    if (status != STATUS_OK || !*changed) return status;

    char message[NOTIFICATION_MESSAGE_SIZE];
    if (job->ticket_id != 0) {
        status = booking_set_refund_status(db, job->ticket_id, "REFUNDING", is_success ? "REFUNDED" : "REFUND_REJECTED", now);
        if (status != STATUS_OK) return status;
        snprintf(message, sizeof(message), is_success
                 ? "Vé %s đã được hoàn %lld đ về phương thức thanh toán"
                 : "Yêu cầu hoàn tiền vé %s (%lld đ) bị VNPAY từ chối", job->ticket_no, (long long)job->amount);
    }
    else {
        snprintf(message, sizeof(message), is_success
                 ? "Giao dịch %s (mã đặt chỗ %s) đã được hoàn %lld đ do thanh toán đến sau khi đơn hết hạn"
                 : "Yêu cầu hoàn tiền giao dịch %s (mã đặt chỗ %s, %lld đ) bị VNPAY từ chối", job->txn_ref, job->booking_code, (long long)job->amount);
    }
    return notify_create(db, job->user_id, "REFUND", message, 0, job->ticket_id, now, notification_id);
}

// ---------- Việc nền ----------

static void send_one(sqlite3 *db, const refund_job_t *job, const char *tmn_code, const char *hash_secret) {
    int64_t now = (int64_t)time(NULL);
    bool claimed = false;
    // Mã yêu cầu theo số thứ tự hoàn tiền: gửi lại vẫn cùng mã, nên VNPAY không hoàn hai lần
    char request_id[VNPAY_REQUEST_ID_SIZE];
    snprintf(request_id, sizeof(request_id), "RF%lld", (long long)job->refund_id);
    if (db_begin_write(db) != STATUS_OK) return;
    status_t status = db_end_write(db, claim(db, job, request_id, now, &claimed));
    if (status != STATUS_OK || !claimed) return;

    const char *type = job->amount == job->payment_amount ? "02" : "03";
    char request[REQUEST_JSON_SIZE];
    status = payment_build_refund_request(tmn_code, hash_secret, request_id, type, job->txn_ref, job->amount,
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
        if (db_begin_write(db) == STATUS_OK) db_end_write(db, release_claim(db, job, now));
        return;
    }

    int64_t notification_id = 0;
    bool changed = false;
    bool is_success = result == REFUND_RESULT_SUCCESS;
    if (db_begin_write(db) != STATUS_OK) return;   // yêu cầu vẫn SENT; ghi lại kết quả ở lần chạy sau là việc thủ công
    status = db_end_write(db, finish(db, job, is_success, code, now, &notification_id, &changed));
    if (status != STATUS_OK) {
        log_info("payment: ĐÃ GỬI hoàn tiền %lld (mã %s) nhưng không ghi được kết quả (mã %d)",
                 (long long)job->refund_id, code, (int)status);
        return;
    }
    if (!changed) return;
    log_info("payment: hoàn tiền %lld -> %s", (long long)job->refund_id, is_success ? "SUCCESS" : "REJECTED");
    if (job->ticket_id != 0) {
        push_refund(job->user_id, job->ticket_no, is_success ? "REFUNDED" : "REFUND_REJECTED", job->amount,
                    notification_id);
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
    if (payment_repo_list_requested_refunds(db, (int64_t)time(NULL) - RETRY_SECONDS, jobs, MAX_REFUNDS_PER_RUN, &count) != STATUS_OK) return;
    for (size_t i = 0; i < count; i++) send_one(db, &jobs[i], tmn_code, hash_secret);
}
