#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include "payment.h"
#include "booking.h"
#include "config.h"
#include "db.h"
#include "log.h"

#define VIETNAM_UTC_OFFSET_SECONDS (7 * 3600)   // VNPAY yêu cầu vnp_CreateDate và vnp_ExpireDate theo GMT+7
#define VNPAY_AMOUNT_FACTOR 100                 // vnp_Amount = số tiền VND × 100 (business-rules.md mục 1)
#define QUERY_SIZE 1900                         // phần tham số của link, chưa kể chữ ký
#define DATE_TIME_SIZE 15                       // yyyyMMddHHmmss
#define SIGNATURE_HEX_SIZE (2 * EVP_MAX_MD_SIZE + 1)
#define TXN_REF_SIZE 48

// ---------- Dựng link ----------

// Ghi giờ Unix thành yyyyMMddHHmmss theo giờ Việt Nam
static status_t format_vietnam_time(int64_t unix_time, char out[DATE_TIME_SIZE]) {
    time_t shifted = (time_t)(unix_time + VIETNAM_UTC_OFFSET_SECONDS);
    struct tm parts;
    if (gmtime_r(&shifted, &parts) == NULL || strftime(out, DATE_TIME_SIZE, "%Y%m%d%H%M%S", &parts) == 0) {
        return STATUS_INTERNAL_ERROR;
    }
    return STATUS_OK;
}

// Thêm "name=value&" vào query, với value mã hóa phần trăm (chữ và số, - _ . ~ giữ nguyên; khoảng trắng thành +),
// đúng cách mã hóa trong mã mẫu của VNPAY. Chữ ký tính trên đúng chuỗi này nên mã hóa phải ổn định.
static status_t append_parameter(char *query, size_t query_size, size_t *length, const char *name, const char *value) {
    static const char hex_digits[] = "0123456789ABCDEF";
    size_t used = *length;
    size_t name_length = strlen(name);
    // 1 ký tự cho dấu '&' trước (trừ tham số đầu), name, '=', và chỗ cho '\0'
    if (used + 1 + name_length + 1 + 1 > query_size) return STATUS_TRUNCATED;
    if (used > 0) query[used++] = '&';
    memcpy(query + used, name, name_length);
    used += name_length;
    query[used++] = '=';

    for (const unsigned char *c = (const unsigned char *)value; *c != '\0'; c++) {
        bool is_plain = (*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9')
                     || *c == '-' || *c == '_' || *c == '.' || *c == '~';
        size_t needed = is_plain || *c == ' ' ? 1 : 3;
        if (used + needed + 1 > query_size) return STATUS_TRUNCATED;
        if (is_plain) {
            query[used++] = (char)*c;
        }
        else if (*c == ' ') {
            query[used++] = '+';
        }
        else {
            query[used++] = '%';
            query[used++] = hex_digits[*c >> 4];
            query[used++] = hex_digits[*c & 15];
        }
    }
    query[used] = '\0';
    *length = used;
    return STATUS_OK;
}

// HMAC-SHA512 của data bằng khóa secret, viết dạng 128 ký tự hex thường
static status_t sign(const char *secret, const char *data, char hex[SIGNATURE_HEX_SIZE]) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digest_length = 0;
    if (HMAC(EVP_sha512(), secret, (int)strlen(secret), (const unsigned char *)data, strlen(data), digest,
             &digest_length) == NULL) {
        log_info("payment: OpenSSL không tính được HMAC-SHA512");
        return STATUS_INTERNAL_ERROR;
    }
    for (unsigned int i = 0; i < digest_length; i++) {
        snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    }
    return STATUS_OK;
}

status_t payment_build_url(const char *pay_url, const char *tmn_code, const char *hash_secret, const char *return_url,
                           const char *txn_ref, int64_t order_id, int64_t amount, int64_t created_at,
                           int64_t expires_at, const char *client_ip, char *url, size_t url_size) {
    char create_date[DATE_TIME_SIZE], expire_date[DATE_TIME_SIZE];
    status_t status = format_vietnam_time(created_at, create_date);
    if (status != STATUS_OK) return status;
    status = format_vietnam_time(expires_at, expire_date);
    if (status != STATUS_OK) return status;

    char amount_text[32], order_info[64];
    snprintf(amount_text, sizeof(amount_text), "%lld", (long long)(amount * VNPAY_AMOUNT_FACTOR));
    snprintf(order_info, sizeof(order_info), "Thanh toan don %lld", (long long)order_id);

    // VNPAY ký các tham số theo thứ tự tên tăng dần, nên bảng này đã xếp sẵn theo thứ tự đó
    const char *const parameters[][2] = {
        { "vnp_Amount", amount_text },
        { "vnp_Command", "pay" },
        { "vnp_CreateDate", create_date },
        { "vnp_CurrCode", "VND" },
        { "vnp_ExpireDate", expire_date },
        { "vnp_IpAddr", client_ip[0] == '\0' ? "127.0.0.1" : client_ip },
        { "vnp_Locale", "vn" },
        { "vnp_OrderInfo", order_info },
        { "vnp_OrderType", "other" },
        { "vnp_ReturnUrl", return_url },
        { "vnp_TmnCode", tmn_code },
        { "vnp_TxnRef", txn_ref },
        { "vnp_Version", "2.1.0" }
    };
    char query[QUERY_SIZE];
    size_t query_length = 0;
    query[0] = '\0';
    for (size_t i = 0; i < sizeof(parameters) / sizeof(parameters[0]); i++) {
        status = append_parameter(query, sizeof(query), &query_length, parameters[i][0], parameters[i][1]);
        if (status != STATUS_OK) return status;
    }

    char signature[SIGNATURE_HEX_SIZE];
    status = sign(hash_secret, query, signature);
    if (status != STATUS_OK) return status;

    int written = snprintf(url, url_size, "%s?%s&vnp_SecureHash=%s", pay_url, query, signature);
    if (written < 0 || (size_t)written >= url_size) return STATUS_TRUNCATED;
    return STATUS_OK;
}

// ---------- Bảng payments ----------

// Tìm giao dịch PENDING của đơn. Trả STATUS_NOT_FOUND nếu chưa có.
static status_t find_pending_payment(sqlite3 *db, int64_t order_id, char txn_ref[TXN_REF_SIZE], int64_t *created_at) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "SELECT txn_ref, created_at FROM payments WHERE order_id = ?1 AND status = 'PENDING' "
                               "ORDER BY id DESC LIMIT 1", -1, &stmt, NULL) != SQLITE_OK) {
        log_info("payment: prepare find_pending_payment: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, order_id);
    int rc = sqlite3_step(stmt);
    status_t status = STATUS_OK;
    if (rc == SQLITE_ROW) {
        snprintf(txn_ref, TXN_REF_SIZE, "%s", (const char *)sqlite3_column_text(stmt, 0));
        *created_at = sqlite3_column_int64(stmt, 1);
    }
    else if (rc == SQLITE_DONE) {
        status = STATUS_NOT_FOUND;
    }
    else {
        log_info("payment: step find_pending_payment: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    sqlite3_finalize(stmt);
    return status;
}

static status_t insert_payment(sqlite3 *db, int64_t order_id, const char *txn_ref, int64_t amount, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO payments (order_id, txn_ref, amount, status, created_at) "
                               "VALUES (?1, ?2, ?3, 'PENDING', ?4)", -1, &stmt, NULL) != SQLITE_OK) {
        log_info("payment: prepare insert_payment: %s", sqlite3_errmsg(db));
        return STATUS_INTERNAL_ERROR;
    }
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_text(stmt, 2, txn_ref, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, amount);
    sqlite3_bind_int64(stmt, 4, now);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) return STATUS_OK;
    log_info("payment: step insert_payment: %s", sqlite3_errmsg(db));
    return db_status_from_sqlite(rc);
}

// ---------- PAY ----------

// Trong transaction: chuyển đơn sang PENDING_PAYMENT và ghi giao dịch, hoặc lấy lại giao dịch cũ.
static status_t prepare_payment(sqlite3 *db, int64_t user_id, int64_t order_id, int64_t now, order_info_t *order,
                                char txn_ref[TXN_REF_SIZE], int64_t *created_at) {
    bool became_pending;
    status_t status = booking_begin_payment(db, user_id, order_id, now, order, &became_pending);
    if (status != STATUS_OK) return status;

    if (!became_pending) {
        status = find_pending_payment(db, order_id, txn_ref, created_at);
        if (status != STATUS_NOT_FOUND) return status;
        // Đơn PENDING_PAYMENT mà không có giao dịch: dữ liệu lệch, tạo giao dịch mới thay vì bắt người dùng chịu lỗi
        log_info("payment: đơn %lld đang PENDING_PAYMENT nhưng không có giao dịch", (long long)order_id);
    }
    snprintf(txn_ref, TXN_REF_SIZE, "%lld-%lld", (long long)order_id, (long long)now);
    *created_at = now;
    return insert_payment(db, order_id, txn_ref, order->amount, now);
}

status_t payment_create_link(int64_t user_id, int64_t order_id, const char *client_ip, payment_link_t *link) {
    const char *tmn_code = config_vnpay_tmn_code();
    const char *hash_secret = config_vnpay_hash_secret();
    const char *return_url = config_vnpay_return_url();
    if (tmn_code == NULL || hash_secret == NULL || return_url == NULL) {
        log_info("payment: thiếu VNPAY_TMN_CODE, VNPAY_HASH_SECRET hoặc VNPAY_RETURN_URL trong môi trường");
        return STATUS_GATEWAY_UNAVAILABLE;
    }
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    // BEGIN IMMEDIATE: hai lần PAY cùng lúc cho một đơn chạy lần lượt, chỉ một lần tạo giao dịch
    int rc = sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
    if (rc != SQLITE_OK) {
        log_info("payment: BEGIN IMMEDIATE: %s", sqlite3_errmsg(db));
        return db_status_from_sqlite(rc);
    }
    order_info_t order;
    char txn_ref[TXN_REF_SIZE];
    int64_t created_at;
    status_t status = prepare_payment(db, user_id, order_id, (int64_t)time(NULL), &order, txn_ref, &created_at);
    if (status == STATUS_OK) {
        rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
        if (rc != SQLITE_OK) {
            log_info("payment: COMMIT: %s", sqlite3_errmsg(db));
            status = db_status_from_sqlite(rc);
        }
    }
    if (status != STATUS_OK) {
        sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
        return status;
    }

    status = payment_build_url(config_vnpay_pay_url(), tmn_code, hash_secret, return_url, txn_ref, order.order_id,
                               order.amount, created_at, order.hold_expires_at, client_ip, link->url,
                               sizeof(link->url));
    if (status != STATUS_OK) return status;
    link->expires_at = order.hold_expires_at;
    return STATUS_OK;
}
