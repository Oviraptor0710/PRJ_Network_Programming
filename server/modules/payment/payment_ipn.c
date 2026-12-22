#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <openssl/crypto.h>
#include <sqlite3.h>
#include "payment.h"
#include "payment_internal.h"
#include "booking.h"
#include "config.h"
#include "db.h"
#include "log.h"
#include "push.h"

// ---------- IPN và Return URL của VNPAY (docs/business-rules.md mục 3.4, docs/vnpay-readiness.md) ----------
//
// IPN (Instant Payment Notification) là lời gọi GET từ máy chủ VNPAY tới server, mang kết quả thanh toán và chữ ký
// vnp_SecureHash. Đây là nguồn sự thật chính để cấp vé: kiểm tra chữ ký, merchant, mã giao dịch, số tiền, rồi ghi
// nhận đúng một lần (lặp lại chỉ nhận RspCode 02). Return URL chỉ là trang cho trình duyệt của khách, KHÔNG đổi
// trạng thái đơn hay cấp vé.

#define MAX_PARAMETERS 48
#define NAME_SIZE 48
#define VALUE_SIZE 256
#define SIGNED_QUERY_SIZE 4096

typedef struct {
    char name[NAME_SIZE];
    char value[VALUE_SIZE];
} parameter_t;

typedef struct {
    parameter_t items[MAX_PARAMETERS];
    size_t count;
} parameters_t;

// ---------- Đọc query ----------

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Giải mã phần trăm ('+' thành khoảng trắng) đoạn text[0..length) vào out. Trả false nếu '%' sai hoặc không vừa.
static bool decode_component(const char *text, size_t length, char *out, size_t out_size) {
    size_t used = 0;
    for (size_t i = 0; i < length; i++) {
        char c = text[i];
        if (c == '%') {
            if (i + 2 >= length) return false;   // thiếu hai chữ số hex sau '%'
            int high = hex_value(text[i + 1]);
            int low = hex_value(text[i + 2]);
            if (high < 0 || low < 0) return false;
            c = (char)(high * 16 + low);
            i += 2;
        }
        else if (c == '+') {
            c = ' ';
        }
        if (used + 1 >= out_size) return false;
        out[used++] = c;
    }
    out[used] = '\0';
    return true;
}

// Tách "a=b&c=d" thành các tham số đã giải mã. Trả false nếu sai cú pháp hoặc quá nhiều/quá dài.
static bool parse_query(const char *query, parameters_t *parameters) {
    parameters->count = 0;
    const char *cursor = query;
    while (*cursor != '\0') {
        size_t pair_length = strcspn(cursor, "&");
        if (pair_length > 0) {
            if (parameters->count >= MAX_PARAMETERS) return false;
            const char *equals = memchr(cursor, '=', pair_length);
            if (equals == NULL) return false;
            parameter_t *item = &parameters->items[parameters->count];
            if (!decode_component(cursor, (size_t)(equals - cursor), item->name, sizeof(item->name))) return false;
            size_t value_length = pair_length - (size_t)(equals - cursor) - 1;
            if (!decode_component(equals + 1, value_length, item->value, sizeof(item->value))) return false;
            parameters->count++;
        }
        cursor += pair_length;
        if (*cursor == '&') cursor++;
    }
    return true;
}

// Giá trị của tham số name, hoặc chuỗi rỗng nếu không có
static const char *parameter_value(const parameters_t *parameters, const char *name) {
    for (size_t i = 0; i < parameters->count; i++) {
        if (strcmp(parameters->items[i].name, name) == 0) return parameters->items[i].value;
    }
    return "";
}

static int compare_parameters(const void *left, const void *right) {
    return strcmp(((const parameter_t *)left)->name, ((const parameter_t *)right)->name);
}

// ---------- Chữ ký ----------

// Đúng khi vnp_SecureHash khớp HMAC-SHA512 của các tham số vnp_* (trừ hai tham số chữ ký) xếp theo tên, mã hóa như
// lúc dựng link. Dùng CRYPTO_memcmp để so sánh trong thời gian không phụ thuộc nội dung.
static bool signature_is_valid(const parameters_t *parameters, const char *hash_secret) {
    parameter_t sorted[MAX_PARAMETERS];
    size_t count = 0;
    for (size_t i = 0; i < parameters->count; i++) {
        const char *name = parameters->items[i].name;
        if (strncmp(name, "vnp_", 4) != 0) continue;
        if (strcmp(name, "vnp_SecureHash") == 0 || strcmp(name, "vnp_SecureHashType") == 0) continue;
        sorted[count++] = parameters->items[i];
    }
    qsort(sorted, count, sizeof(sorted[0]), compare_parameters);

    char signed_query[SIGNED_QUERY_SIZE];
    size_t length = 0;
    signed_query[0] = '\0';
    for (size_t i = 0; i < count; i++) {
        // VNPAY bỏ qua tham số có giá trị rỗng khi ký
        if (sorted[i].value[0] == '\0') continue;
        if (payment_append_parameter(signed_query, sizeof(signed_query), &length, sorted[i].name, sorted[i].value)
            != STATUS_OK) {
            return false;
        }
    }
    char expected[SIGNATURE_HEX_SIZE];
    if (payment_sign(hash_secret, signed_query, expected) != STATUS_OK) return false;

    char received[SIGNATURE_HEX_SIZE];
    snprintf(received, sizeof(received), "%s", parameter_value(parameters, "vnp_SecureHash"));
    for (char *c = received; *c != '\0'; c++) *c = (char)tolower((unsigned char)*c);
    size_t expected_length = strlen(expected);
    return strlen(received) == expected_length && CRYPTO_memcmp(expected, received, expected_length) == 0;
}

// ---------- Ghi nhận ----------

typedef struct {
    int64_t payment_id;
    int64_t order_id;
    int64_t amount;
    char status[12];   // PENDING, SUCCESS hoặc FAILED
} payment_row_t;

// Trả STATUS_NOT_FOUND nếu không có giao dịch txn_ref
static status_t load_payment(sqlite3 *db, const char *txn_ref, payment_row_t *row) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, "SELECT id, order_id, amount, status FROM payments WHERE txn_ref = ?1", -1,
                                &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("payment: prepare load_payment: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    sqlite3_bind_text(stmt, 1, txn_ref, -1, SQLITE_STATIC);
    rc = sqlite3_step(stmt);
    status_t status = STATUS_OK;
    if (rc == SQLITE_ROW) {
        row->payment_id = sqlite3_column_int64(stmt, 0);
        row->order_id = sqlite3_column_int64(stmt, 1);
        row->amount = sqlite3_column_int64(stmt, 2);
        snprintf(row->status, sizeof(row->status), "%s", (const char *)sqlite3_column_text(stmt, 3));
    }
    else if (rc == SQLITE_DONE) {
        status = STATUS_NOT_FOUND;
    }
    else {
        log_info("payment: step load_payment: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

// Ghi kết quả vào dòng payments; ipn_received_at chỉ ghi lần đầu.
static status_t write_payment_result(sqlite3 *db, int64_t payment_id, const char *new_status,
                                     const parameters_t *parameters, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "UPDATE payments SET status = ?2, vnp_transaction_no = NULLIF(?3, ''), bank_code = NULLIF(?4, ''), "
        "response_code = NULLIF(?5, ''), paid_at = ?6, ipn_received_at = COALESCE(ipn_received_at, ?7) WHERE id = ?1",
        -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        log_info("payment: prepare write_payment_result: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    sqlite3_bind_int64(stmt, 1, payment_id);
    sqlite3_bind_text(stmt, 2, new_status, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, parameter_value(parameters, "vnp_TransactionNo"), -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 4, parameter_value(parameters, "vnp_BankCode"), -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 5, parameter_value(parameters, "vnp_ResponseCode"), -1, SQLITE_STATIC);
    if (strcmp(new_status, "SUCCESS") == 0) sqlite3_bind_int64(stmt, 6, now);
    else sqlite3_bind_null(stmt, 6);
    sqlite3_bind_int64(stmt, 7, now);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        log_info("payment: step write_payment_result: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    return STATUS_OK;
}

typedef enum {
    IPN_CONFIRMED,        // 00: đã ghi nhận
    IPN_NOT_FOUND,        // 01: không có giao dịch
    IPN_ALREADY_DONE,     // 02: đã ghi nhận trước đó
    IPN_BAD_AMOUNT,       // 04: số tiền sai
    IPN_UNKNOWN_ERROR     // 99: lỗi database, thử lại sau
} ipn_outcome_t;

// Trong transaction: ghi kết quả và chốt đơn. *settled_kind: "PAID", "FAILED" hoặc "" (không có gì để đẩy).
static status_t apply_ipn(sqlite3 *db, const payment_row_t *row, bool is_success, const parameters_t *parameters,
                          int64_t now, settled_order_t *settled, char settled_kind[8]) {
    settled_kind[0] = '\0';
    status_t status = write_payment_result(db, row->payment_id, is_success ? "SUCCESS" : "FAILED", parameters, now);
    if (status != STATUS_OK) return status;

    if (is_success) {
        status = booking_mark_paid(db, row->order_id, now, settled);
        if (status == STATUS_ORDER_STATE_INVALID) {
            // Tiền đã vào nhưng đơn không còn chờ thanh toán (hết hạn, hoặc thất bại): không cấp vé, hoàn tiền (quy tắc 5)
            log_info("payment: IPN thành công cho đơn %lld không còn chờ thanh toán, tạo yêu cầu hoàn tiền",
                     (long long)row->order_id);
            return payment_request_late_refund(db, row->payment_id, row->amount, now);
        }
        if (status == STATUS_OK) snprintf(settled_kind, 8, "PAID");
        return status;
    }
    status = booking_close_unpaid(db, row->order_id, "FAILED", now, settled);
    if (status == STATUS_ORDER_STATE_INVALID) return STATUS_OK;   // đơn đã được chốt nơi khác; giao dịch lỗi không cần gì thêm
    if (status == STATUS_OK) snprintf(settled_kind, 8, "FAILED");
    return status;
}

static ipn_outcome_t process_ipn(const parameters_t *parameters) {
    const char *txn_ref = parameter_value(parameters, "vnp_TxnRef");
    const char *amount_text = parameter_value(parameters, "vnp_Amount");
    bool is_success = strcmp(parameter_value(parameters, "vnp_ResponseCode"), "00") == 0
                   && strcmp(parameter_value(parameters, "vnp_TransactionStatus"), "00") == 0;

    sqlite3 *db = db_get();
    if (db == NULL) return IPN_UNKNOWN_ERROR;
    int rc = sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        log_info("payment: BEGIN IMMEDIATE (IPN): %s", sqlite3_errmsg(db));
        return IPN_UNKNOWN_ERROR;
    }

    ipn_outcome_t outcome = IPN_UNKNOWN_ERROR;
    settled_order_t settled;
    char settled_kind[8] = "";
    bool commit = false;

    payment_row_t row;
    status_t status = load_payment(db, txn_ref, &row);
    char *end = NULL;
    long long amount = strtoll(amount_text, &end, 10);
    if (status == STATUS_NOT_FOUND) {
        outcome = IPN_NOT_FOUND;
    }
    else if (status != STATUS_OK) {
        outcome = IPN_UNKNOWN_ERROR;
    }
    else if (amount_text[0] == '\0' || *end != '\0' || amount != (long long)row.amount * 100) {
        outcome = IPN_BAD_AMOUNT;
    }
    else if (strcmp(row.status, "SUCCESS") == 0 || (strcmp(row.status, "FAILED") == 0 && !is_success)) {
        outcome = IPN_ALREADY_DONE;   // IPN lặp: không cấp vé lần hai
    }
    else {
        // PENDING, hoặc FAILED do querydr kết luận nhầm rồi IPN báo trả tiền: ghi nhận (đơn không còn chờ -> hoàn tiền)
        status = apply_ipn(db, &row, is_success, parameters, (int64_t)time(NULL), &settled, settled_kind);
        if (status == STATUS_OK) {
            commit = true;
            outcome = IPN_CONFIRMED;
        }
    }

    if (commit) {
        rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
        if (rc != SQLITE_OK) {
            log_info("payment: COMMIT (IPN): %s", sqlite3_errmsg(db));
            commit = false;
            outcome = IPN_UNKNOWN_ERROR;
        }
    }
    if (!commit) sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);

    // Đẩy PUSH sau COMMIT (docs/project-plan.md mục 2, quy tắc 5)
    if (commit && settled_kind[0] != '\0') {
        log_info("payment: IPN chốt đơn %lld -> %s", (long long)settled.order_id, settled_kind);
        if (strcmp(settled_kind, "PAID") == 0) {
            push_ticket(settled.user_id, settled.booking_code, settled.order_id, settled.ticket_count,
                        settled.notification_id);
        }
        push_order(settled.user_id, settled.order_id, settled_kind, settled.notification_id, settled.message);
    }
    return outcome;
}

// ---------- Hai địa chỉ HTTP ----------

static void write_json(http_response_t *response, const char *code, const char *message) {
    response->status = 200;
    response->content_type = "application/json";
    snprintf(response->body, sizeof(response->body), "{\"RspCode\":\"%s\",\"Message\":\"%s\"}", code, message);
}

void payment_handle_ipn(const char *query, http_response_t *response) {
    const char *hash_secret = config_vnpay_hash_secret();
    const char *tmn_code = config_vnpay_tmn_code();
    if (hash_secret == NULL || tmn_code == NULL) {
        log_info("payment: IPN đến nhưng chưa cấu hình VNPAY_TMN_CODE hoặc VNPAY_HASH_SECRET");
        write_json(response, "99", "Merchant not configured");
        return;
    }
    parameters_t *parameters = malloc(sizeof(*parameters));
    if (parameters == NULL) {
        write_json(response, "99", "Unknown error");
        return;
    }
    if (!parse_query(query, parameters)) {
        log_info("payment: IPN sai cú pháp query");
        write_json(response, "99", "Invalid request");
        free(parameters);
        return;
    }
    if (!signature_is_valid(parameters, hash_secret)) {
        log_info("payment: IPN sai chữ ký, bỏ qua");
        write_json(response, "97", "Invalid signature");
        free(parameters);
        return;
    }
    if (strcmp(parameter_value(parameters, "vnp_TmnCode"), tmn_code) != 0) {
        log_info("payment: IPN không đúng merchant");
        write_json(response, "99", "Invalid merchant");
        free(parameters);
        return;
    }

    switch (process_ipn(parameters)) {
        case IPN_CONFIRMED: write_json(response, "00", "Confirm Success"); break;
        case IPN_NOT_FOUND: write_json(response, "01", "Order not found"); break;
        case IPN_ALREADY_DONE: write_json(response, "02", "Order already confirmed"); break;
        case IPN_BAD_AMOUNT: write_json(response, "04", "Invalid amount"); break;
        default: write_json(response, "99", "Unknown error"); break;
    }
    free(parameters);
}

void payment_render_return(const char *query, http_response_t *response) {
    response->status = 200;
    response->content_type = "text/html; charset=utf-8";

    const char *hash_secret = config_vnpay_hash_secret();
    parameters_t *parameters = malloc(sizeof(*parameters));
    const char *title;
    const char *detail;
    if (hash_secret == NULL || parameters == NULL || !parse_query(query, parameters)
        || !signature_is_valid(parameters, hash_secret)) {
        title = "Không xác minh được kết quả";
        detail = "Đường dẫn trả về không hợp lệ. Hãy mở ứng dụng để xem trạng thái đơn.";
    }
    else if (strcmp(parameter_value(parameters, "vnp_ResponseCode"), "00") == 0) {
        title = "Đã nhận thanh toán";
        detail = "Cảm ơn bạn. Vé sẽ được cấp khi hệ thống xác nhận với VNPAY; hãy quay lại ứng dụng để xem vé.";
    }
    else {
        title = "Thanh toán chưa hoàn tất";
        detail = "Giao dịch bị hủy hoặc không thành công. Hãy quay lại ứng dụng để xem trạng thái đơn.";
    }
    // Trang này chỉ để hiển thị: trạng thái đơn do IPN hoặc querydr quyết định, không do trình duyệt (plan mục 8)
    snprintf(response->body, sizeof(response->body),
             "<!doctype html><html lang=\"vi\"><head><meta charset=\"utf-8\"><title>%s</title></head>"
             "<body style=\"font-family:sans-serif;max-width:32em;margin:3em auto\"><h1>%s</h1><p>%s</p></body></html>",
             title, title, detail);
    free(parameters);
}

void payment_http_handler(const char *path, const char *query, http_response_t *response) {
    if (strcmp(path, "/vnpay/ipn") == 0) {
        payment_handle_ipn(query, response);
    }
    else if (strcmp(path, "/vnpay/return") == 0) {
        payment_render_return(query, response);
    }
    else {
        response->status = 404;
        response->content_type = "text/plain";
        snprintf(response->body, sizeof(response->body), "Not found");
    }
}
