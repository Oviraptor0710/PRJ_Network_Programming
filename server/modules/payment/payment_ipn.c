#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <openssl/crypto.h>
#include "payment.h"
#include "payment_internal.h"
#include "payment_repo.h"
#include "booking.h"
#include "config.h"
#include "db.h"
#include "log.h"
#include "push.h"

// ---------- IPN và Return URL của VNPAY (docs/business-rules.md mục 3.4, docs/vnpay-readiness.md) ----------
//
// IPN (Instant Payment Notification) là lời gọi GET từ máy chủ VNPAY tới server, mang kết quả thanh toán và chữ ký
// vnp_SecureHash. Đây là nguồn sự thật chính để cấp vé: kiểm tra chữ ký, merchant, mã giao dịch, số tiền, rồi ghi
// nhận đúng một lần (lặp lại chỉ nhận RspCode 02). Return URL chỉ là trang cho trình duyệt của khách: KHÔNG
// cấp vé hay chốt đơn, nhiều nhất là đưa đơn sang VERIFYING để querydr xác nhận.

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
    payment_outcome_t outcome = {
        .transaction_no = parameter_value(parameters, "vnp_TransactionNo"),
        .bank_code = parameter_value(parameters, "vnp_BankCode"),
        .response_code = parameter_value(parameters, "vnp_ResponseCode"),
        .is_ipn = true
    };
    bool changed = false;
    status_t status = payment_repo_record_outcome(db, row->payment_id, row->status, is_success ? "SUCCESS" : "FAILED",
                                                  &outcome, now, &changed);
    if (status != STATUS_OK) return status;

    if (is_success) {
        status = booking_mark_paid(db, row->order_id, now, settled);
        if (status == STATUS_ORDER_STATE_INVALID) {
            // Tiền đã vào nhưng đơn không còn chờ thanh toán (hết hạn, hoặc thất bại): không cấp vé, hoàn tiền (quy tắc 5)
            log_info("payment: IPN thành công cho đơn %lld không còn chờ thanh toán, tạo yêu cầu hoàn tiền",
                     (long long)row->order_id);
            return payment_repo_insert_late_refund(db, row->payment_id, row->amount, now);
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
    if (db_begin_write(db) != STATUS_OK) return IPN_UNKNOWN_ERROR;

    ipn_outcome_t outcome = IPN_UNKNOWN_ERROR;
    settled_order_t settled;
    char settled_kind[8] = "";
    payment_row_t row;
    status_t status = payment_repo_find_by_txn_ref(db, txn_ref, &row);
    char *end = NULL;
    long long amount = strtoll(amount_text, &end, 10);
    if (status == STATUS_NOT_FOUND) {
        outcome = IPN_NOT_FOUND;
    }
    else if (status != STATUS_OK) {
        outcome = IPN_UNKNOWN_ERROR;
    }
    else if (amount_text[0] == '\0' || *end != '\0' || amount != (long long)row.amount * VNPAY_AMOUNT_FACTOR) {
        outcome = IPN_BAD_AMOUNT;
    }
    else if (strcmp(row.status, "SUCCESS") == 0 || (strcmp(row.status, "FAILED") == 0 && !is_success)) {
        outcome = IPN_ALREADY_DONE;   // IPN lặp: không cấp vé lần hai
    }
    else {
        // PENDING, hoặc FAILED do querydr kết luận nhầm rồi IPN báo trả tiền: ghi nhận (đơn không còn chờ -> hoàn tiền)
        status = apply_ipn(db, &row, is_success, parameters, (int64_t)time(NULL), &settled, settled_kind);
        if (status == STATUS_OK) outcome = IPN_CONFIRMED;
    }
    // Lỗi thì ROLLBACK và trả 99, VNPAY sẽ gọi lại; các nhánh không ghi gì thì COMMIT hay ROLLBACK đều như nhau
    if (db_end_write(db, status) != STATUS_OK && outcome == IPN_CONFIRMED) outcome = IPN_UNKNOWN_ERROR;

    // Đẩy PUSH sau COMMIT (docs/project-plan.md mục 2, quy tắc 5)
    if (outcome == IPN_CONFIRMED && settled_kind[0] != '\0') {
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

// Khách vừa trả xong nhưng IPN có thể chưa tới (hoặc không tới được, khi server chạy trên máy không có địa chỉ công
// khai): đưa đơn sang VERIFYING để việc nền hỏi querydr. Lỗi chỉ ghi log, đơn vẫn được đối soát khi hết hạn giữ ghế.
static void start_verifying(const char *txn_ref) {
    sqlite3 *db = db_get();
    if (db == NULL) return;
    if (db_begin_write(db) != STATUS_OK) return;
    payment_row_t row;
    status_t status = payment_repo_find_by_txn_ref(db, txn_ref, &row);
    if (status == STATUS_OK) status = booking_begin_verifying(db, row.order_id, (int64_t)time(NULL));
    status = db_end_write(db, status);
    if (status != STATUS_OK) log_info("payment: Return cho giao dịch %s không ghi nhận được (mã %d)", txn_ref, (int)status);
}

// ---------- Trang kết quả cho trình duyệt ----------

#define RETURN_REFRESH_SECONDS 5
#define RETURN_DETAILS_SIZE 1024

// Cùng màu và kiểu thẻ với client GTK (client/gtk/assets/style.css). Không dùng JavaScript hay file ngoài.
static const char RETURN_STYLE[] =
    "body{margin:0;min-height:100vh;display:flex;align-items:center;justify-content:center;background:#f8fafc;color:#0f172a;"
    "font-family:'Be Vietnam Pro','Segoe UI',Roboto,sans-serif}"
    "main{width:min(460px,calc(100% - 32px));background:#fff;border:1px solid #e2e8f0;border-radius:22px;overflow:hidden;"
    "box-shadow:0 12px 32px rgba(15,23,42,.10)}"
    "header{padding:16px 28px;color:#fff;font-weight:700;background:linear-gradient(90deg,#2563eb,#4f46e5 60%,#7c3aed)}"
    "section{padding:32px 28px;text-align:center}"
    ".mark{width:76px;height:76px;margin:0 auto 20px;border-radius:50%;display:flex;align-items:center;justify-content:center;"
    "font-size:38px;font-weight:700;background:#dbeafe;color:#2563eb}"
    ".ok{background:#d1fae5;color:#059669}.bad{background:#fee2e2;color:#dc2626}"
    ".wait::after{content:'';width:30px;height:30px;border:4px solid #93c5fd;border-top-color:#2563eb;border-radius:50%;"
    "animation:turn 1s linear infinite}@keyframes turn{to{transform:rotate(360deg)}}"
    "h1{font-size:24px;margin:0 0 10px}p{margin:0;color:#64748b;line-height:1.6}"
    "dl{margin:24px 0 0;padding:6px 18px;background:#f8fafc;border:1px solid #f1f5f9;border-radius:14px}"
    "dl div{display:flex;justify-content:space-between;padding:10px 0}dt{color:#64748b}dd{margin:0;font-weight:600}"
    "footer{padding:16px 28px;border-top:2px dashed #e2e8f0;text-align:center;font-size:14px;color:#64748b}";

typedef struct {
    const char *mark_class;      // "ok", "bad" hoặc "wait"
    const char *mark;
    const char *title;
    const char *detail;
    bool is_waiting;             // trang tự tải lại cho đến khi đơn có kết quả
} return_page_t;

// 1916000 -> "1.916.000"
static void format_thousands(int64_t amount, char *out, size_t out_size) {
    char digits[24];
    int length = snprintf(digits, sizeof(digits), "%lld", (long long)amount);
    size_t used = 0;
    for (int i = 0; i < length && used + 2 < out_size; i++) {
        if (i > 0 && (length - i) % 3 == 0) out[used++] = '.';
        out[used++] = digits[i];
    }
    out[used] = '\0';
}

// Trang theo trạng thái đơn trong database: kết quả do IPN hoặc querydr quyết định, không do trình duyệt (plan mục 8)
static return_page_t page_for_order(const char *order_status) {
    if (strcmp(order_status, "PAID") == 0) {
        return (return_page_t){ "ok", "&#10003;", "Thanh toán thành công",
                                "Vé đã được cấp. Hãy quay lại ứng dụng để xem và in vé.", false };
    }
    if (strcmp(order_status, "EXPIRED") == 0 || strcmp(order_status, "FAILED") == 0) {
        return (return_page_t){ "bad", "!", "Đơn đã đóng",
                                "Hệ thống chưa xác nhận được khoản tiền trước khi hết hạn giữ ghế nên không cấp vé. "
                                "Khi VNPAY xác nhận đã thu tiền, khoản đó được hoàn lại.", false };
    }
    return (return_page_t){ "wait", "", "Đã nhận thanh toán",
                            "Đang chờ VNPAY xác nhận để cấp vé. Bạn không cần thanh toán lại.", true };
}

static void render_page(const return_page_t *page, const char *details, http_response_t *response) {
    char refresh[64] = "";
    if (page->is_waiting) {
        snprintf(refresh, sizeof(refresh), "<meta http-equiv=\"refresh\" content=\"%d\">", RETURN_REFRESH_SECONDS);
    }
    snprintf(response->body, sizeof(response->body),
             "<!doctype html><html lang=\"vi\"><head><meta charset=\"utf-8\">"
             "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">%s<title>%s</title><style>%s</style></head>"
             "<body><main><header>&#9992;&#65038; Đặt vé máy bay</header><section><div class=\"mark %s\">%s</div>"
             "<h1>%s</h1><p>%s</p>%s</section><footer>%s</footer></main></body></html>",
             refresh, page->title, RETURN_STYLE, page->mark_class, page->mark, page->title, page->detail, details,
             page->is_waiting ? "Trang này và ứng dụng tự cập nhật khi có kết quả."
                              : "Bạn có thể đóng trang này và quay lại ứng dụng.");
}

void payment_render_return(const char *query, http_response_t *response) {
    response->status = 200;
    response->content_type = "text/html; charset=utf-8";

    const char *hash_secret = config_vnpay_hash_secret();
    parameters_t *parameters = malloc(sizeof(*parameters));
    char details[RETURN_DETAILS_SIZE] = "";
    return_page_t page;
    if (hash_secret == NULL || parameters == NULL || !parse_query(query, parameters)
        || !signature_is_valid(parameters, hash_secret)) {
        page = (return_page_t){ "bad", "!", "Không xác minh được kết quả",
                                "Đường dẫn trả về không hợp lệ. Hãy mở ứng dụng để xem trạng thái đơn.", false };
    }
    else if (strcmp(parameter_value(parameters, "vnp_ResponseCode"), "00") != 0) {
        page = (return_page_t){ "bad", "!", "Thanh toán chưa hoàn tất",
                                "Giao dịch bị hủy hoặc không thành công. Hãy quay lại ứng dụng để xem trạng thái đơn.", false };
    }
    else {
        const char *txn_ref = parameter_value(parameters, "vnp_TxnRef");
        payment_order_view_t view = { .order_status = "" };
        sqlite3 *db = db_get();
        bool is_known = db != NULL && payment_repo_get_order_view(db, txn_ref, &view) == STATUS_OK;
        // Trang tự tải lại nhiều lần; chỉ lần đầu cần ghi database
        if (is_known && strcmp(view.order_status, "PENDING_PAYMENT") == 0) start_verifying(txn_ref);
        page = page_for_order(view.order_status);
        if (is_known) {
            char amount[32];
            format_thousands(view.amount, amount, sizeof(amount));
            snprintf(details, sizeof(details), "<dl><div><dt>Mã đặt chỗ</dt><dd>%s</dd></div>"
                     "<div><dt>Số tiền</dt><dd>%s đ</dd></div></dl>", view.booking_code, amount);
        }
    }
    render_page(&page, details, response);
    free(parameters);
}

// Khai báo ở server/core/http.h, http.c gọi: /vnpay/ipn, /vnpay/return, còn lại 404.
void handle_http_request(const char *path, const char *query, http_response_t *response) {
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
