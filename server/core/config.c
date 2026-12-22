#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"

#define DEFAULT_HOLD_SECONDS 900
#define DEFAULT_LOG_PATH "server.log"
#define DEFAULT_DB_PATH "build/flight.db"
#define DEFAULT_VNPAY_PAY_URL "https://sandbox.vnpayment.vn/paymentv2/vpcpay.html"
#define DEFAULT_VNPAY_QUERY_URL "https://sandbox.vnpayment.vn/merchant_webapi/api/transaction"

int config_hold_seconds(void) {
    const char *text = getenv("HOLD_SECONDS");
    if (text == NULL) return DEFAULT_HOLD_SECONDS;

    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < 1 || value > 86400) {
        return DEFAULT_HOLD_SECONDS;
    }
    return (int)value;
}

const char *config_log_path(void) {
    const char *path = getenv("LOG_FILE");
    if (path == NULL || path[0] == '\0') return DEFAULT_LOG_PATH;
    return path;
}

const char *config_db_path(void) {
    const char *path = getenv("DB_PATH");
    if (path == NULL || path[0] == '\0') return DEFAULT_DB_PATH;
    return path;
}

// Giá trị của biến môi trường, hoặc NULL nếu không có hay rỗng
static const char *env_or_null(const char *name) {
    const char *value = getenv(name);
    return (value == NULL || value[0] == '\0') ? NULL : value;
}

const char *config_vnpay_tmn_code(void) {
    return env_or_null("VNPAY_TMN_CODE");
}

const char *config_vnpay_hash_secret(void) {
    return env_or_null("VNPAY_HASH_SECRET");
}

const char *config_vnpay_return_url(void) {
    return env_or_null("VNPAY_RETURN_URL");
}

const char *config_vnpay_pay_url(void) {
    const char *url = env_or_null("VNPAY_PAY_URL");
    return url == NULL ? DEFAULT_VNPAY_PAY_URL : url;
}

const char *config_vnpay_query_url(void) {
    const char *url = env_or_null("VNPAY_QUERY_URL");
    return url == NULL ? DEFAULT_VNPAY_QUERY_URL : url;
}

const char *config_vnpay_refund_url(void) {
    const char *url = env_or_null("VNPAY_REFUND_URL");
    return url == NULL ? config_vnpay_query_url() : url;
}

// Đọc số nguyên trong [min, max] từ biến môi trường; không có hoặc sai thì trả fallback
static int env_int(const char *name, int min, int max, int fallback) {
    const char *text = getenv(name);
    if (text == NULL || text[0] == '\0') return fallback;
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < min || value > max) return fallback;
    return (int)value;
}

int config_http_port(void) {
    return env_int("HTTP_PORT", 0, 65535, 8080);
}

int config_discovery_port(void) {
    return env_int("DISCOVERY_PORT", 0, 65535, 5501);
}

const char *config_smtp_host(void) {
    return env_or_null("SMTP_HOST");
}

const char *config_smtp_username(void) {
    return env_or_null("SMTP_USERNAME");
}

const char *config_smtp_password(void) {
    return env_or_null("SMTP_APP_PASSWORD");
}

const char *config_smtp_from(void) {
    const char *from = env_or_null("SMTP_FROM");
    return from == NULL ? config_smtp_username() : from;
}

int config_smtp_port(void) {
    return env_int("SMTP_PORT", 1, 65535, 465);
}

bool config_smtp_use_tls(void) {
    const char *text = getenv("SMTP_TLS");
    return text == NULL || strcmp(text, "0") != 0;
}
