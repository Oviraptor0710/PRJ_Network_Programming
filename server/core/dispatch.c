#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "dispatch.h"
#include "admin.h"
#include "auth.h"
#include "booking.h"
#include "codec.h"
#include "config.h"
#include "flight.h"
#include "log.h"
#include "net.h"
#include "notify.h"
#include "payment.h"
#include "protocol.h"
#include "size_limits.h"
#include "status.h"

#define MAX_EXTRA_FIELDS 16   // TICKET trả 15 trường sau mã 100|OK
#define SERVER_VERSION "1.0"

void send_response(client_t *client, const request_t *request, int code, const char *text,
                   const char *const extra[], size_t extra_count) {
    assert(extra_count <= MAX_EXTRA_FIELDS);

    char code_text[RESPONSE_CODE_SIZE];
    snprintf(code_text, sizeof(code_text), "%d", code);

    const char *parts[4 + MAX_EXTRA_FIELDS] = { "RES", request->id, code_text, text };
    for (size_t i = 0; i < extra_count; i++) {
        parts[4 + i] = extra[i];
    }

    char line[MAX_LINE_SIZE + 1];
    size_t line_length;
    if (codec_join(parts, 4 + extra_count, line, sizeof(line), &line_length) != STATUS_OK) {
        // Phản hồi của server luôn ngắn; vào đây là lỗi lập trình
        log_info("send_response: không ghép được phản hồi mã %d", code);
        return;
    }
    log_message(client->socket, client->peer, LOG_SEND, request->command, line);
    if (net_send_all(client->socket, line, line_length) == -1) {
        client->should_close = true;
    }
}

static void send_error(client_t *client, const request_t *request, status_t code, const char *text) {
    send_response(client, request, (int)code, text, NULL, 0);
}

// request id: 1 .. 2147483647, không có số 0 đứng đầu (protocol.md mục 4)
static bool is_valid_request_id(const char *text) {
    size_t length = strlen(text);
    if (length == 0 || length > 10 || text[0] == '0') return false;
    for (size_t i = 0; i < length; i++) {
        if (text[i] < '0' || text[i] > '9') return false;
    }
    return atoll(text) <= 2147483647LL;
}

// Trả false (và đã gửi lỗi) nếu trạng thái hiện tại nằm ngoài [min_state, max_state].
// Mã lỗi chọn theo trạng thái hiện tại, đúng bảng ở protocol.md mục 5.1:
// CONNECTED -> 304, READY -> 305, AUTHENTICATED -> 307.
static bool check_state(client_t *client, const request_t *request, session_state_t min_state, session_state_t max_state) {
    if (client->state >= min_state && client->state <= max_state) return true;

    if (client->state == STATE_CONNECTED) {
        send_error(client, request, STATUS_NEED_HELLO, "Cần gửi HELLO trước");
    }
    else if (client->state == STATE_READY) {
        send_error(client, request, STATUS_NOT_AUTHENTICATED, "Lệnh này cần đăng nhập");
    }
    else {
        send_error(client, request, STATUS_ALREADY_AUTHENTICATED, "Lệnh này không dùng được khi đã đăng nhập");
    }
    return false;
}

// Số trường mong đợi của từng lệnh, tính cả tên lệnh và request id (docs/protocol.md).
// BOOK có số trường thay đổi theo số hành khách nên dùng BOOK_*_FIELD_COUNT riêng bên dưới.
typedef enum {
    HELLO_EXPECTED_FIELD_COUNT    = 4,   // HELLO, id, phiên bản, tên client
    PING_EXPECTED_FIELD_COUNT     = 2,   // PING, id
    RESUME_EXPECTED_FIELD_COUNT   = 3,   // RESUME, id, token
    REGISTER_EXPECTED_FIELD_COUNT = 6,   // REGISTER, id, username, email, password, phone
    LOGIN_EXPECTED_FIELD_COUNT    = 4,   // LOGIN, id, username, password
    LOGOUT_EXPECTED_FIELD_COUNT   = 2,   // LOGOUT, id
    QUIT_EXPECTED_FIELD_COUNT     = 2,   // QUIT, id
    SEARCH_EXPECTED_FIELD_COUNT   = 10,  // SEARCH, id, from, to, ngày đi, ngày về, số khách, hạng, sắp xếp, hãng
    COMPARE_EXPECTED_FIELD_COUNT  = 7,   // COMPARE, id, from, to, ngày đi, số khách, hạng
    SEATMAP_EXPECTED_FIELD_COUNT  = 4,   // SEATMAP, id, flight id, hạng
    BOOKINGS_EXPECTED_FIELD_COUNT = 2,   // BOOKINGS, id
    TICKETS_EXPECTED_FIELD_COUNT  = 3,   // TICKETS, id, mã đặt chỗ
    TICKET_EXPECTED_FIELD_COUNT   = 3,   // TICKET, id, số vé
    CANCEL_QUOTE_EXPECTED_FIELD_COUNT = 3,   // CANCEL_QUOTE, id, số vé
    CANCEL_EXPECTED_FIELD_COUNT   = 3,   // CANCEL, id, số vé
    CHANGE_QUOTE_EXPECTED_FIELD_COUNT = 5,   // CHANGE_QUOTE, id, số vé, flight id mới, hạng mới
    CHANGE_EXPECTED_FIELD_COUNT   = 6,   // CHANGE, id, số vé, flight id mới, hạng mới, ghế
    PAY_EXPECTED_FIELD_COUNT      = 3,   // PAY, id, order id
    ORDER_EXPECTED_FIELD_COUNT    = 3,   // ORDER, id, order id
    NOTIFICATIONS_EXPECTED_FIELD_COUNT = 3,   // NOTIFICATIONS, id, chỉ chưa đọc
    NOTIFY_READ_EXPECTED_FIELD_COUNT   = 3,   // NOTIFY_READ, id, notification id
    ADMIN_FLIGHT_EXPECTED_FIELD_COUNT  = 6    // ADMIN_FLIGHT, id, flight id, loại, giờ đi mới, lý do
} expected_field_count_t;

// BOOK không có số trường cố định: phần đầu 7 trường, rồi n nhóm hành khách (n ở trường 6).
// Tổng số trường = BOOK_FIXED_FIELD_COUNT + BOOK_PASSENGER_FIELD_COUNT * n.
#define BOOK_FIXED_FIELD_COUNT 7       // BOOK, id, hạng, email, chuyến đi, chuyến về, n
#define BOOK_PASSENGER_FIELD_COUNT 5   // họ tên, ngày sinh, số giấy tờ, ghế đi, ghế về

// Trả false (và đã gửi lỗi) nếu số trường khác expected_count.
static bool check_field_count(client_t *client, const request_t *request, size_t field_count, size_t expected_count) {
    if (field_count == expected_count) return true;
    send_error(client, request, STATUS_WRONG_FIELD_COUNT, "Sai số trường của lệnh");
    return false;
}

// HELLO|<id>|<phiên bản giao thức>|<tên client>
static void handle_hello(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_CONNECTED, STATE_CONNECTED)) return;
    if (!check_field_count(client, request, field_count, HELLO_EXPECTED_FIELD_COUNT)) return;

    if (strcmp(fields[2], PROTOCOL_VERSION) != 0) {
        send_error(client, request, STATUS_NEED_HELLO, "Phiên bản giao thức không được hỗ trợ");
        return;
    }

    client->state = STATE_READY;
    char now[32];
    snprintf(now, sizeof(now), "%ld", (long)time(NULL));
    char hold_seconds[16];
    snprintf(hold_seconds, sizeof(hold_seconds), "%d", config_hold_seconds());
    const char *extra[] = { SERVER_VERSION, now, hold_seconds };
    send_response(client, request, REPLY_OK, "OK", extra, 3);
}

// PING|<id>
static void handle_ping(client_t *client, const request_t *request, size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, PING_EXPECTED_FIELD_COUNT)) return;

    char now[32];
    snprintf(now, sizeof(now), "%ld", (long)time(NULL));
    const char *extra[] = { now };
    send_response(client, request, REPLY_OK, "PONG", extra, 1);
}


// Chữ tiếng Việt cho mã lỗi của auth
static const char *account_error_text(status_t status) {
    switch (status) {
        case STATUS_INVALID_VALUE: return "Giá trị sai định dạng";
        case STATUS_USERNAME_TAKEN: return "Tên đăng nhập đã có";
        case STATUS_EMAIL_TAKEN: return "Email đã có";
        case STATUS_BAD_CREDENTIALS: return "Sai tên đăng nhập hoặc mật khẩu";
        case STATUS_WEAK_PASSWORD: return "Mật khẩu phải có ít nhất 8 ký tự";
        case STATUS_SESSION_INVALID: return "Phiên không hợp lệ hoặc đã hết hạn";
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        default: return "Lỗi hệ thống";
    }
}

// RESUME|<id>|<token>
static void handle_resume(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_READY)) return;
    if (!check_field_count(client, request, field_count, RESUME_EXPECTED_FIELD_COUNT)) return;

    auth_user_t user;
    status_t status = auth_resume(fields[2], client->socket, &user);
    if (status != STATUS_OK) {
        send_error(client, request, status < 300 || status == STATUS_DATABASE_BUSY ? status : STATUS_INTERNAL_ERROR,
                   account_error_text(status));
        return;
    }
    client->state = STATE_AUTHENTICATED;
    client->user_id = user.user_id;
    client->is_admin = user.is_admin;

    char user_id_text[24];
    snprintf(user_id_text, sizeof(user_id_text), "%lld", (long long)user.user_id);
    const char *extra[] = { user_id_text, user.username, user.is_admin ? "1" : "0", user.token };
    send_response(client, request, REPLY_OK, "OK", extra, 4);
}

// REGISTER|<id>|<username>|<email>|<password>|[phone]
static void handle_register(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_READY)) return;
    if (!check_field_count(client, request, field_count, REGISTER_EXPECTED_FIELD_COUNT)) return;

    int64_t user_id;
    status_t status = auth_register(fields[2], fields[3], fields[4], fields[5], &user_id);
    if (status != STATUS_OK) {
        // Lỗi nội bộ (OpenSSL, SQLite) không lộ chi tiết: gửi 900
        send_error(client, request, status < 300 || status == STATUS_DATABASE_BUSY ? status : STATUS_INTERNAL_ERROR,
                   account_error_text(status));
        return;
    }
    char user_id_text[24];
    snprintf(user_id_text, sizeof(user_id_text), "%lld", (long long)user_id);
    const char *extra[] = { user_id_text };
    send_response(client, request, REPLY_OK, "OK", extra, 1);
}

// LOGIN|<id>|<username>|<password>
static void handle_login(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_READY)) return;
    if (!check_field_count(client, request, field_count, LOGIN_EXPECTED_FIELD_COUNT)) return;

    auth_user_t user;
    status_t status = auth_login(fields[2], fields[3], client->socket, &user);
    if (status != STATUS_OK) {
        send_error(client, request, status < 300 || status == STATUS_DATABASE_BUSY ? status : STATUS_INTERNAL_ERROR,
                   account_error_text(status));
        return;
    }
    client->state = STATE_AUTHENTICATED;
    client->user_id = user.user_id;
    client->is_admin = user.is_admin;

    char user_id_text[24];
    snprintf(user_id_text, sizeof(user_id_text), "%lld", (long long)user.user_id);
    const char *extra[] = { user_id_text, user.username, user.is_admin ? "1" : "0", user.token };
    send_response(client, request, REPLY_OK, "OK", extra, 4);
}

// LOGOUT|<id>
static void handle_logout(client_t *client, const request_t *request, size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, LOGOUT_EXPECTED_FIELD_COUNT)) return;

    auth_logout(client->user_id, client->socket);
    client->state = STATE_READY;
    client->is_admin = false;
    send_response(client, request, REPLY_OK, "OK", NULL, 0);
}

// QUIT|<id>: dùng được ở mọi trạng thái
static void handle_quit(client_t *client, const request_t *request, size_t field_count) {
    if (!check_field_count(client, request, field_count, QUIT_EXPECTED_FIELD_COUNT)) return;

    send_response(client, request, REPLY_OK, "BYE", NULL, 0);
    client->should_close = true;
}

// ---------- Phản hồi nhiều dòng (mã 101) ----------

// Gom dòng RES và các dòng ROW vào một buffer rồi gửi bằng một lần net_send_all,
// để tin đẩy PUSH không chen vào giữa (protocol.md mục 6.1).
typedef struct {
    client_t *client;
    const request_t *request;
    char *data;
    size_t length;
    size_t capacity;
    bool failed;       // hết bộ nhớ hoặc không ghép được dòng
} list_reply_t;

static void list_reply_init(list_reply_t *reply, client_t *client, const request_t *request) {
    memset(reply, 0, sizeof(*reply));
    reply->client = client;
    reply->request = request;
}

// Thêm một dòng (các trường đã đủ, kể cả "RES" hay "ROW" ở đầu) và ghi log dòng đó.
static void list_reply_add(list_reply_t *reply, const char *const parts[], size_t part_count) {
    if (reply->failed) return;

    char line[MAX_LINE_SIZE + 1];
    size_t line_length;
    if (codec_join(parts, part_count, line, sizeof(line), &line_length) != STATUS_OK) {
        log_info("list_reply: không ghép được một dòng của phản hồi %s", reply->request->command);
        reply->failed = true;
        return;
    }
    if (reply->length + line_length > reply->capacity) {
        size_t new_capacity = reply->capacity == 0 ? MAX_LINE_SIZE : reply->capacity * 2;
        while (new_capacity < reply->length + line_length) new_capacity *= 2;
        char *grown = realloc(reply->data, new_capacity);
        if (grown == NULL) {
            reply->failed = true;
            return;
        }
        reply->data = grown;
        reply->capacity = new_capacity;
    }
    memcpy(reply->data + reply->length, line, line_length);
    reply->length += line_length;
    log_message(reply->client->socket, reply->client->peer, LOG_SEND, reply->request->command, line);
}

// Gửi cả phản hồi; lỗi ghép dòng hoặc hết bộ nhớ thì gửi 900 thay thế. Luôn giải phóng buffer.
static void list_reply_send(list_reply_t *reply) {
    if (reply->failed) {
        send_response(reply->client, reply->request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống", NULL, 0);
    }
    else if (net_send_all(reply->client->socket, reply->data, reply->length) == -1) {
        reply->client->should_close = true;
    }
    free(reply->data);
    reply->data = NULL;
}

// ---------- Đọc giá trị từ trường ----------

// Số nguyên dương trong [min, max]; chỉ chữ số, không dấu, không khoảng trắng.
static bool parse_int_in_range(const char *text, long long min, long long max, long long *value) {
    size_t length = strlen(text);
    if (length == 0 || length > 18) return false;
    for (size_t i = 0; i < length; i++) {
        if (text[i] < '0' || text[i] > '9') return false;
    }
    *value = atoll(text);
    return *value >= min && *value <= max;
}

// Đúng `length` chữ in hoa hoặc chữ số, ví dụ "HAN" (length 3), "VN" (length 2)
static bool is_code_of_length(const char *text, size_t length) {
    if (strlen(text) != length) return false;
    for (size_t i = 0; i < length; i++) {
        bool is_upper = text[i] >= 'A' && text[i] <= 'Z';
        bool is_digit = text[i] >= '0' && text[i] <= '9';
        if (!is_upper && !is_digit) return false;
    }
    return true;
}

static bool is_seat_class(const char *text) {
    return strcmp(text, "ECONOMY") == 0 || strcmp(text, "BUSINESS") == 0;
}

// Rỗng nghĩa là mặc định PRICE
static bool parse_sort(const char *text, flight_sort_t *sort) {
    if (text[0] == '\0' || strcmp(text, "PRICE") == 0) *sort = FLIGHT_SORT_PRICE;
    else if (strcmp(text, "DURATION") == 0) *sort = FLIGHT_SORT_DURATION;
    else if (strcmp(text, "DEPART") == 0) *sort = FLIGHT_SORT_DEPART;
    else return false;
    return true;
}

// Mã lỗi gửi cho client: lỗi nghiệp vụ (2xx), database bận và cổng thanh toán không dùng được giữ nguyên, lỗi khác thành 900 (không lộ chi tiết)
static status_t client_visible_status(status_t status) {
    bool is_visible = status < 300 || status == STATUS_DATABASE_BUSY || status == STATUS_GATEWAY_UNAVAILABLE;
    return is_visible ? status : STATUS_INTERNAL_ERROR;
}

static const char *flight_error_text(status_t status) {
    switch (status) {
        case STATUS_INVALID_VALUE: return "Giá trị sai định dạng hoặc ngoài phạm vi";
        case STATUS_FLIGHT_NOT_FOUND: return "Không có chuyến bay này";
        case STATUS_FLIGHT_NOT_BOOKABLE: return "Chuyến bay đã hủy, đã bay hoặc còn dưới 3 giờ";
        case STATUS_SEAT_UNAVAILABLE: return "Ghế đã có người giữ hoặc đã bán";
        case STATUS_NOT_ENOUGH_SEATS: return "Không đủ ghế trống ở hạng đã chọn";
        case STATUS_TOO_MANY_PENDING: return "Đã có 2 đơn đang chờ thanh toán";
        case STATUS_ORDER_STATE_INVALID: return "Vé đang có đơn đổi chờ thanh toán";
        case STATUS_TICKET_NOT_FOUND: return "Không có vé hoặc đặt chỗ này";
        case STATUS_CANCEL_NOT_ALLOWED: return "Đã quá hạn hủy, hoặc vé phổ thông còn dưới 24 giờ";
        case STATUS_CHANGE_NOT_ALLOWED: return "Đã quá hạn đổi vé";
        case STATUS_CHANGE_ROUTE_MISMATCH: return "Chuyến mới phải cùng điểm đi và điểm đến";
        case STATUS_CHANGE_CLASS_DOWNGRADE: return "Không được đổi sang hạng thấp hơn";
        case STATUS_TICKET_STATE_INVALID: return "Vé không còn ở trạng thái đã cấp";
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        default: return "Lỗi hệ thống";
    }
}

// ---------- SEARCH ----------

// Gửi RES và các dòng ROW của kết quả SEARCH. Chặng về (nếu có) bắt đầu từ chỉ số outbound_count.
static void send_search_result(client_t *client, const request_t *request, const flight_info_t rows[],
                               size_t outbound_count, size_t row_count) {
    list_reply_t reply;
    list_reply_init(&reply, client, request);

    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", row_count == MAX_ROW_COUNT ? "Kết quả bị cắt còn 200 dòng" : "OK",
                             row_count_text };
    list_reply_add(&reply, header, 5);

    for (size_t i = 0; i < row_count; i++) {
        const flight_info_t *flight = &rows[i];
        char flight_id[24], depart[24], arrive[24], minutes[16], price[24], free_seats[16];
        snprintf(flight_id, sizeof(flight_id), "%lld", (long long)flight->flight_id);
        snprintf(depart, sizeof(depart), "%lld", (long long)flight->depart_at);
        snprintf(arrive, sizeof(arrive), "%lld", (long long)flight->arrive_at);
        snprintf(minutes, sizeof(minutes), "%d", flight->duration_minutes);
        snprintf(price, sizeof(price), "%lld", (long long)flight->price);
        snprintf(free_seats, sizeof(free_seats), "%d", flight->free_seats);

        const char *row[] = { "ROW", request->id, i < outbound_count ? "OUT" : "RET", flight_id, flight->airline_code,
                              flight->airline_name, flight->flight_number, flight->origin, flight->destination,
                              depart, arrive, minutes, flight->seat_class, price, free_seats, flight->status };
        list_reply_add(&reply, row, 16);
    }
    list_reply_send(&reply);
}

// SEARCH|<id>|<from>|<to>|<ngày đi>|[ngày về]|<số khách>|<hạng>|[sắp xếp]|[hãng]
static void handle_search(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, SEARCH_EXPECTED_FIELD_COUNT)) return;

    const char *from = fields[2], *to = fields[3], *date_out = fields[4], *date_return = fields[5];
    const char *seat_class = fields[7], *airline = fields[9];
    long long passengers;
    flight_sort_t sort;
    int64_t out_day_start, return_day_start = 0;
    bool has_return = date_return[0] != '\0';

    bool is_valid = is_code_of_length(from, 3) && is_code_of_length(to, 3) && strcmp(from, to) != 0
                 && flight_parse_date(date_out, &out_day_start)
                 && (!has_return || flight_parse_date(date_return, &return_day_start))
                 && parse_int_in_range(fields[6], 1, MAX_PASSENGERS, &passengers)
                 && is_seat_class(seat_class) && parse_sort(fields[8], &sort)
                 && (airline[0] == '\0' || is_code_of_length(airline, 2));
    if (is_valid && has_return && return_day_start < out_day_start) is_valid = false;
    // Ngày đã qua hẳn thì không có gì để tìm (protocol.md mục 6.3, mã 200)
    if (is_valid && out_day_start + 86400 <= (int64_t)time(NULL)) is_valid = false;
    if (!is_valid) {
        const char *text = (is_code_of_length(from, 3) && strcmp(from, to) == 0)
                               ? "Điểm đi và điểm đến phải khác nhau" : "Giá trị sai định dạng hoặc ngoài phạm vi";
        send_error(client, request, STATUS_INVALID_VALUE, text);
        return;
    }

    flight_info_t *rows = calloc(MAX_ROW_COUNT, sizeof(*rows));
    if (rows == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t outbound_count = 0, return_count = 0;
    status_t status = flight_search(from, to, out_day_start, (int)passengers, seat_class, sort, airline,
                                    rows, MAX_ROW_COUNT, &outbound_count);
    if (status == STATUS_OK && has_return) {
        status = flight_search(to, from, return_day_start, (int)passengers, seat_class, sort, airline,
                               rows + outbound_count, MAX_ROW_COUNT - outbound_count, &return_count);
    }
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), flight_error_text(status));
    }
    else {
        send_search_result(client, request, rows, outbound_count, outbound_count + return_count);
    }
    free(rows);
}

static void send_compare_result(client_t *client, const request_t *request, const flight_compare_row_t rows[],
                                size_t row_count) {
    list_reply_t reply;
    list_reply_init(&reply, client, request);

    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", "OK", row_count_text };
    list_reply_add(&reply, header, 5);

    for (size_t i = 0; i < row_count; i++) {
        const flight_compare_row_t *airline = &rows[i];
        char flight_count[16], min_price[24], avg_price[24], minutes[16], earliest[24];
        snprintf(flight_count, sizeof(flight_count), "%d", airline->flight_count);
        snprintf(min_price, sizeof(min_price), "%lld", (long long)airline->min_price);
        snprintf(avg_price, sizeof(avg_price), "%lld", (long long)airline->avg_price);
        snprintf(minutes, sizeof(minutes), "%d", airline->shortest_minutes);
        snprintf(earliest, sizeof(earliest), "%lld", (long long)airline->earliest_depart_at);

        const char *row[] = { "ROW", request->id, airline->airline_code, airline->airline_name, flight_count,
                              min_price, avg_price, minutes, earliest };
        list_reply_add(&reply, row, 9);
    }
    list_reply_send(&reply);
}

// COMPARE|<id>|<from>|<to>|<ngày đi>|<số khách>|<hạng>
static void handle_compare(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, COMPARE_EXPECTED_FIELD_COUNT)) return;

    const char *from = fields[2], *to = fields[3], *date = fields[4], *seat_class = fields[6];
    long long passengers;
    int64_t day_start;

    bool is_valid = is_code_of_length(from, 3) && is_code_of_length(to, 3) && strcmp(from, to) != 0
                 && flight_parse_date(date, &day_start)
                 && parse_int_in_range(fields[5], 1, MAX_PASSENGERS, &passengers)
                 && is_seat_class(seat_class);
    // Ngày đã qua hẳn thì không có gì để so sánh (giống SEARCH)
    if (is_valid && day_start + 86400 <= (int64_t)time(NULL)) is_valid = false;
    if (!is_valid) {
        const char *text = (is_code_of_length(from, 3) && strcmp(from, to) == 0)
                               ? "Điểm đi và điểm đến phải khác nhau" : "Giá trị sai định dạng hoặc ngoài phạm vi";
        send_error(client, request, STATUS_INVALID_VALUE, text);
        return;
    }

    flight_compare_row_t *rows = calloc(MAX_ROW_COUNT, sizeof(*rows));
    if (rows == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t row_count = 0;
    status_t status = flight_compare(from, to, day_start, (int)passengers, seat_class, rows, MAX_ROW_COUNT, &row_count);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), flight_error_text(status));
    }
    else {
        send_compare_result(client, request, rows, row_count);
    }
    free(rows);
}

// ---------- SEATMAP ----------

// SEATMAP|<id>|<flight id>|<hạng>
static void handle_seatmap(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, SEATMAP_EXPECTED_FIELD_COUNT)) return;

    long long flight_id;
    if (!parse_int_in_range(fields[2], 1, INT64_MAX, &flight_id) || !is_seat_class(fields[3])) {
        send_error(client, request, STATUS_INVALID_VALUE, flight_error_text(STATUS_INVALID_VALUE));
        return;
    }

    flight_seat_t *seats = calloc(MAX_ROW_COUNT, sizeof(*seats));
    if (seats == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t row_count = 0;
    status_t status = flight_seatmap(flight_id, fields[3], seats, MAX_ROW_COUNT, &row_count);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), flight_error_text(status));
        free(seats);
        return;
    }

    list_reply_t reply;
    list_reply_init(&reply, client, request);
    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", "OK", row_count_text };
    list_reply_add(&reply, header, 5);
    for (size_t i = 0; i < row_count; i++) {
        const char *row[] = { "ROW", request->id, seats[i].seat_no, seats[i].is_free ? "FREE" : "TAKEN" };
        list_reply_add(&reply, row, 4);
    }
    list_reply_send(&reply);
    free(seats);
}

// ---------- BOOK ----------

static void send_booking_result(client_t *client, const request_t *request, const booking_result_t *result) {
    list_reply_t reply;
    list_reply_init(&reply, client, request);

    char item_count[16], order_id[24], total[24], expires[24];
    snprintf(item_count, sizeof(item_count), "%zu", result->item_count);
    snprintf(order_id, sizeof(order_id), "%lld", (long long)result->order_id);
    snprintf(total, sizeof(total), "%lld", (long long)result->total_amount);
    snprintf(expires, sizeof(expires), "%lld", (long long)result->hold_expires_at);
    const char *header[] = { "RES", request->id, "101", "OK", item_count, result->code, order_id, total, expires };
    list_reply_add(&reply, header, 9);

    for (size_t i = 0; i < result->item_count; i++) {
        const booking_item_t *item = &result->items[i];
        char passenger_number[16], flight_id[24], price[24];
        snprintf(passenger_number, sizeof(passenger_number), "%zu", item->passenger_number);
        snprintf(flight_id, sizeof(flight_id), "%lld", (long long)item->flight_id);
        snprintf(price, sizeof(price), "%lld", (long long)item->price);
        const char *row[] = { "ROW", request->id, passenger_number, item->is_return ? "RET" : "OUT", flight_id,
                              item->seat_no, price };
        list_reply_add(&reply, row, 7);
    }
    list_reply_send(&reply);
}

// BOOK|<id>|<hạng>|<email>|<flight id đi>|[flight id về]|<n>| rồi n nhóm: <họ tên>|[ngày sinh]|<số giấy tờ>|[ghế đi]|[ghế về]
static void handle_book(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (field_count < BOOK_FIXED_FIELD_COUNT) {
        send_error(client, request, STATUS_WRONG_FIELD_COUNT, "Sai số trường của lệnh");
        return;
    }
    long long passenger_count;
    if (!parse_int_in_range(fields[6], 1, MAX_PASSENGERS, &passenger_count)) {
        send_error(client, request, STATUS_INVALID_VALUE, flight_error_text(STATUS_INVALID_VALUE));
        return;
    }
    if (!check_field_count(client, request, field_count,
                           BOOK_FIXED_FIELD_COUNT + BOOK_PASSENGER_FIELD_COUNT * (size_t)passenger_count)) return;

    booking_request_t booking = { .seat_class = fields[2], .contact_email = fields[3],
                                  .passenger_count = (size_t)passenger_count };
    long long flight_out, flight_return = 0;
    bool is_valid = parse_int_in_range(fields[4], 1, INT64_MAX, &flight_out)
                 && (fields[5][0] == '\0' || parse_int_in_range(fields[5], 1, INT64_MAX, &flight_return));
    if (!is_valid) {
        send_error(client, request, STATUS_INVALID_VALUE, flight_error_text(STATUS_INVALID_VALUE));
        return;
    }
    booking.flight_out = flight_out;
    booking.flight_return = flight_return;
    for (size_t p = 0; p < booking.passenger_count; p++) {
        char **group = &fields[BOOK_FIXED_FIELD_COUNT + BOOK_PASSENGER_FIELD_COUNT * p];
        booking.passengers[p] = (passenger_input_t){ .full_name = group[0], .birth_date = group[1],
                                                     .identity_number = group[2], .seat_out = group[3],
                                                     .seat_return = group[4] };
    }

    booking_result_t result;
    status_t status = booking_create(client->user_id, &booking, &result);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), flight_error_text(status));
        return;
    }
    send_booking_result(client, request, &result);
}

// ---------- Quản lý vé (protocol.md mục 7.4) ----------

// Số vé: đúng 13 chữ số. Mã đặt chỗ: 6 ký tự in hoa hoặc chữ số.
static bool is_ticket_number(const char *text) {
    if (strlen(text) != TICKET_NUMBER_SIZE - 1) return false;
    for (size_t i = 0; text[i] != '\0'; i++) {
        if (text[i] < '0' || text[i] > '9') return false;
    }
    return true;
}

static void send_ticket_error(client_t *client, const request_t *request, status_t status) {
    send_error(client, request, client_visible_status(status), flight_error_text(status));
}

static void send_invalid_value(client_t *client, const request_t *request) {
    send_error(client, request, STATUS_INVALID_VALUE, flight_error_text(STATUS_INVALID_VALUE));
}

static void int64_to_text(int64_t value, char *out, size_t out_size) {
    snprintf(out, out_size, "%lld", (long long)value);
}

// BOOKINGS|<id>
static void handle_bookings(client_t *client, const request_t *request, size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, BOOKINGS_EXPECTED_FIELD_COUNT)) return;

    booking_summary_t *rows = calloc(MAX_ROW_COUNT, sizeof(*rows));
    if (rows == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t row_count = 0;
    status_t status = booking_list(client->user_id, rows, MAX_ROW_COUNT, &row_count);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        free(rows);
        return;
    }

    list_reply_t reply;
    list_reply_init(&reply, client, request);
    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", row_count == MAX_ROW_COUNT ? "Kết quả bị cắt còn 200 dòng" : "OK",
                             row_count_text };
    list_reply_add(&reply, header, 5);
    for (size_t i = 0; i < row_count; i++) {
        const booking_summary_t *booking = &rows[i];
        char created_at[24], depart_at[24];
        int64_to_text(booking->created_at, created_at, sizeof(created_at));
        int64_to_text(booking->depart_at, depart_at, sizeof(depart_at));
        const char *row[] = { "ROW", request->id, booking->code, booking->trip_type, created_at, booking->origin,
                              booking->destination, depart_at, booking->latest_order_status };
        list_reply_add(&reply, row, 9);
    }
    list_reply_send(&reply);
    free(rows);
}

// TICKETS|<id>|<mã đặt chỗ>
static void handle_tickets(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, TICKETS_EXPECTED_FIELD_COUNT)) return;
    if (!is_code_of_length(fields[2], BOOKING_CODE_SIZE - 1)) {
        send_invalid_value(client, request);
        return;
    }

    ticket_info_t *rows = calloc(MAX_ROW_COUNT, sizeof(*rows));
    if (rows == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t row_count = 0;
    status_t status = booking_list_tickets(client->user_id, fields[2], rows, MAX_ROW_COUNT, &row_count);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        free(rows);
        return;
    }

    list_reply_t reply;
    list_reply_init(&reply, client, request);
    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", row_count == MAX_ROW_COUNT ? "Kết quả bị cắt còn 200 dòng" : "OK",
                             row_count_text };
    list_reply_add(&reply, header, 5);
    for (size_t i = 0; i < row_count; i++) {
        const ticket_info_t *ticket = &rows[i];
        char depart_at[24], price[24];
        int64_to_text(ticket->depart_at, depart_at, sizeof(depart_at));
        int64_to_text(ticket->price, price, sizeof(price));
        const char *row[] = { "ROW", request->id, ticket->ticket_no, ticket->full_name, ticket->flight_number,
                              ticket->origin, ticket->destination, depart_at, ticket->seat_no, ticket->seat_class,
                              ticket->status, price };
        list_reply_add(&reply, row, 12);
    }
    list_reply_send(&reply);
    free(rows);
}

// TICKET|<id>|<số vé>
static void handle_ticket(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, TICKET_EXPECTED_FIELD_COUNT)) return;
    if (!is_ticket_number(fields[2])) {
        send_invalid_value(client, request);
        return;
    }

    ticket_info_t ticket;
    status_t status = booking_get_ticket(client->user_id, fields[2], &ticket);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    char depart_at[24], arrive_at[24], price[24], issued_at[24];
    int64_to_text(ticket.depart_at, depart_at, sizeof(depart_at));
    int64_to_text(ticket.arrive_at, arrive_at, sizeof(arrive_at));
    int64_to_text(ticket.price, price, sizeof(price));
    int64_to_text(ticket.issued_at, issued_at, sizeof(issued_at));
    const char *extra[] = { ticket.ticket_no, ticket.booking_code, ticket.full_name, ticket.identity_number,
                            ticket.airline_name, ticket.flight_number, ticket.origin, ticket.destination, depart_at,
                            arrive_at, ticket.seat_no, ticket.seat_class, price, ticket.status, issued_at };
    send_response(client, request, REPLY_OK, "OK", extra, 15);
}

// CANCEL_QUOTE|<id>|<số vé>
static void handle_cancel_quote(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, CANCEL_QUOTE_EXPECTED_FIELD_COUNT)) return;
    if (!is_ticket_number(fields[2])) {
        send_invalid_value(client, request);
        return;
    }

    cancel_quote_t quote;
    status_t status = booking_cancel_quote(client->user_id, fields[2], &quote);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    char fee[24], refund[24];
    int64_to_text(quote.fee, fee, sizeof(fee));
    int64_to_text(quote.refund, refund, sizeof(refund));
    const char *extra[] = { fee, refund };
    send_response(client, request, REPLY_OK, "OK", extra, 2);
}

// CANCEL|<id>|<số vé>
static void handle_cancel(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, CANCEL_EXPECTED_FIELD_COUNT)) return;
    if (!is_ticket_number(fields[2])) {
        send_invalid_value(client, request);
        return;
    }

    cancel_result_t result;
    status_t status = booking_cancel(client->user_id, fields[2], &result);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    char refund[24];
    int64_to_text(result.refund, refund, sizeof(refund));
    const char *extra[] = { result.new_status, refund };
    send_response(client, request, REPLY_OK, "OK", extra, 2);
}

// Đọc <flight id mới> và <hạng mới> của CHANGE_QUOTE / CHANGE. Trả false (và đã gửi lỗi) nếu sai.
static bool parse_change_target(client_t *client, const request_t *request, char *fields[], int64_t *new_flight_id) {
    long long flight_id;
    if (!is_ticket_number(fields[2]) || !parse_int_in_range(fields[3], 1, INT64_MAX, &flight_id)
        || !is_seat_class(fields[4])) {
        send_invalid_value(client, request);
        return false;
    }
    *new_flight_id = flight_id;
    return true;
}

// CHANGE_QUOTE|<id>|<số vé>|<flight id mới>|<hạng mới>
static void handle_change_quote(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, CHANGE_QUOTE_EXPECTED_FIELD_COUNT)) return;
    int64_t new_flight_id;
    if (!parse_change_target(client, request, fields, &new_flight_id)) return;

    change_quote_t quote;
    status_t status = booking_change_quote(client->user_id, fields[2], new_flight_id, fields[4], &quote);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    char fee[24], difference[24], total[24];
    int64_to_text(quote.fee, fee, sizeof(fee));
    int64_to_text(quote.price_difference, difference, sizeof(difference));
    int64_to_text(quote.total, total, sizeof(total));
    const char *extra[] = { fee, difference, total };
    send_response(client, request, REPLY_OK, "OK", extra, 3);
}

// CHANGE|<id>|<số vé>|<flight id mới>|<hạng mới>|[ghế]
static void handle_change(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, CHANGE_EXPECTED_FIELD_COUNT)) return;
    int64_t new_flight_id;
    if (!parse_change_target(client, request, fields, &new_flight_id)) return;
    if (strlen(fields[5]) >= SEAT_NUMBER_SIZE) {
        send_invalid_value(client, request);
        return;
    }

    change_result_t result;
    status_t status = booking_change(client->user_id, fields[2], new_flight_id, fields[4], fields[5], &result);
    if (status != STATUS_OK) {
        send_ticket_error(client, request, status);
        return;
    }
    if (!result.payment_required) {
        const char *extra[] = { result.new_ticket_no };
        send_response(client, request, REPLY_OK, "DONE", extra, 1);
        return;
    }
    char order_id[24], amount[24], hold_expires_at[24];
    int64_to_text(result.order_id, order_id, sizeof(order_id));
    int64_to_text(result.amount, amount, sizeof(amount));
    int64_to_text(result.hold_expires_at, hold_expires_at, sizeof(hold_expires_at));
    const char *extra[] = { order_id, amount, hold_expires_at };
    send_response(client, request, REPLY_OK, "PAYMENT_REQUIRED", extra, 3);
}

// ---------- Thanh toán và xem đơn (protocol.md mục 7.3) ----------

static const char *order_error_text(status_t status) {
    switch (status) {
        case STATUS_ORDER_NOT_FOUND: return "Không có đơn này";
        case STATUS_ORDER_EXPIRED: return "Đơn đã hết hạn giữ ghế";
        case STATUS_ORDER_STATE_INVALID: return "Đơn không ở trạng thái chờ thanh toán";
        case STATUS_GATEWAY_UNAVAILABLE: return "Chưa kết nối được cổng thanh toán VNPAY";
        case STATUS_INVALID_VALUE: return "Giá trị sai định dạng hoặc ngoài phạm vi";
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        default: return "Lỗi hệ thống";
    }
}

static void send_order_error(client_t *client, const request_t *request, status_t status) {
    send_error(client, request, client_visible_status(status), order_error_text(status));
}

// PAY|<id>|<order id>
static void handle_pay(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, PAY_EXPECTED_FIELD_COUNT)) return;
    long long order_id;
    if (!parse_int_in_range(fields[2], 1, INT64_MAX, &order_id)) {
        send_order_error(client, request, STATUS_INVALID_VALUE);
        return;
    }

    // client->peer là "ip:cổng"; VNPAY chỉ cần phần ip (vnp_IpAddr)
    char client_ip[PEER_ADDRESS_SIZE];
    snprintf(client_ip, sizeof(client_ip), "%s", client->peer);
    char *port_separator = strrchr(client_ip, ':');
    if (port_separator != NULL) *port_separator = '\0';

    payment_link_t link;
    status_t status = payment_create_link(client->user_id, order_id, client_ip, &link);
    if (status != STATUS_OK) {
        send_order_error(client, request, status);
        return;
    }
    char expires_at[24];
    int64_to_text(link.expires_at, expires_at, sizeof(expires_at));
    const char *extra[] = { link.url, expires_at };
    send_response(client, request, REPLY_OK, "OK", extra, 2);
}

// ORDER|<id>|<order id>
static void handle_order(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, ORDER_EXPECTED_FIELD_COUNT)) return;
    long long order_id;
    if (!parse_int_in_range(fields[2], 1, INT64_MAX, &order_id)) {
        send_order_error(client, request, STATUS_INVALID_VALUE);
        return;
    }

    order_info_t order;
    status_t status = booking_get_order(client->user_id, order_id, &order);
    if (status != STATUS_OK) {
        send_order_error(client, request, status);
        return;
    }
    char order_id_text[24], amount[24], hold_expires_at[24];
    int64_to_text(order.order_id, order_id_text, sizeof(order_id_text));
    int64_to_text(order.amount, amount, sizeof(amount));
    int64_to_text(order.hold_expires_at, hold_expires_at, sizeof(hold_expires_at));
    const char *extra[] = { order_id_text, order.kind, order.status, amount, hold_expires_at, order.booking_code };
    send_response(client, request, REPLY_OK, "OK", extra, 6);
}

static const char *notification_error_text(status_t status) {
    switch (status) {
        case STATUS_NOTIFICATION_NOT_FOUND: return "Không có thông báo này";
        case STATUS_INVALID_VALUE: return "Giá trị sai định dạng hoặc ngoài phạm vi";
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        default: return "Lỗi hệ thống";
    }
}

static void send_notification_error(client_t *client, const request_t *request, status_t status) {
    send_error(client, request, client_visible_status(status), notification_error_text(status));
}

// NOTIFICATIONS|<id>|<chỉ chưa đọc 0/1>
static void handle_notifications(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, NOTIFICATIONS_EXPECTED_FIELD_COUNT)) return;
    bool unread_only;
    if (strcmp(fields[2], "1") == 0) unread_only = true;
    else if (strcmp(fields[2], "0") == 0) unread_only = false;
    else {
        send_notification_error(client, request, STATUS_INVALID_VALUE);
        return;
    }

    notification_info_t *rows = calloc(MAX_ROW_COUNT, sizeof(*rows));
    if (rows == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t row_count = 0;
    status_t status = notify_list(client->user_id, unread_only, rows, MAX_ROW_COUNT, &row_count);
    if (status != STATUS_OK) {
        send_notification_error(client, request, status);
        free(rows);
        return;
    }

    list_reply_t reply;
    list_reply_init(&reply, client, request);
    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", row_count == MAX_ROW_COUNT ? "Kết quả bị cắt còn 200 dòng" : "OK",
                             row_count_text };
    list_reply_add(&reply, header, 5);
    for (size_t i = 0; i < row_count; i++) {
        const notification_info_t *notification = &rows[i];
        char notification_id[24], created_at[24];
        int64_to_text(notification->notification_id, notification_id, sizeof(notification_id));
        int64_to_text(notification->created_at, created_at, sizeof(created_at));
        const char *row[] = { "ROW", request->id, notification_id, notification->kind, created_at,
                              notification->is_read ? "1" : "0", notification->message };
        list_reply_add(&reply, row, 7);
    }
    list_reply_send(&reply);
    free(rows);
}

// NOTIFY_READ|<id>|<notification id>
static void handle_notify_read(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, NOTIFY_READ_EXPECTED_FIELD_COUNT)) return;
    long long notification_id;
    if (!parse_int_in_range(fields[2], 1, INT64_MAX, &notification_id)) {
        send_notification_error(client, request, STATUS_INVALID_VALUE);
        return;
    }
    status_t status = notify_mark_read(client->user_id, notification_id, (int64_t)time(NULL));
    if (status != STATUS_OK) {
        send_notification_error(client, request, status);
        return;
    }
    send_response(client, request, REPLY_OK, "OK", NULL, 0);
}

// ---------- ADMIN_FLIGHT ----------

static const char *admin_error_text(status_t status) {
    switch (status) {
        case STATUS_INVALID_VALUE: return "Giá trị sai định dạng hoặc giờ đi mới không hợp lệ";
        case STATUS_FLIGHT_NOT_FOUND: return "Không có chuyến bay này";
        case STATUS_FLIGHT_NOT_BOOKABLE: return "Chuyến bay đã hủy, đã bay hoặc quá giờ đi";
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        default: return "Lỗi hệ thống";
    }
}

static bool parse_admin_flight_change(const char *text, admin_flight_change_t *change) {
    if (strcmp(text, "DELAY") == 0) *change = ADMIN_FLIGHT_DELAY;
    else if (strcmp(text, "RESCHEDULE") == 0) *change = ADMIN_FLIGHT_RESCHEDULE;
    else if (strcmp(text, "CANCEL") == 0) *change = ADMIN_FLIGHT_CANCEL;
    else return false;
    return true;
}

// ADMIN_FLIGHT|<id>|<flight id>|<DELAY/RESCHEDULE/CANCEL>|[giờ đi mới]|<lý do>
static void handle_admin_flight(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, ADMIN_FLIGHT_EXPECTED_FIELD_COUNT)) return;
    // 3xx trước 2xx (protocol.md mục 6.3): thiếu quyền được báo trước khi xét giá trị
    if (!client->is_admin) {
        send_error(client, request, STATUS_FORBIDDEN, "Cần quyền quản trị");
        return;
    }

    long long flight_id, new_depart_at = 0;
    admin_flight_change_t change;
    const char *reason = fields[5];
    bool is_valid = parse_int_in_range(fields[2], 1, INT64_MAX, &flight_id)
                    && parse_admin_flight_change(fields[3], &change)
                    && reason[0] != '\0' && strlen(reason) < FLIGHT_REASON_SIZE;
    if (is_valid) {
        // Giờ đi mới bắt buộc với DELAY, RESCHEDULE; để rỗng với CANCEL
        if (change == ADMIN_FLIGHT_CANCEL) is_valid = fields[4][0] == '\0';
        else is_valid = parse_int_in_range(fields[4], 1, INT64_MAX, &new_depart_at);
    }
    if (!is_valid) {
        send_error(client, request, STATUS_INVALID_VALUE, admin_error_text(STATUS_INVALID_VALUE));
        return;
    }

    int ticket_count, pushed_count;
    status_t status = admin_change_flight(flight_id, change, new_depart_at, reason, (int64_t)time(NULL),
                                          &ticket_count, &pushed_count);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), admin_error_text(status));
        return;
    }
    char ticket_count_text[16];
    snprintf(ticket_count_text, sizeof(ticket_count_text), "%d", ticket_count);
    const char *extra[] = { ticket_count_text };
    send_response(client, request, REPLY_OK, "OK", extra, 1);
}

void dispatch_command(client_t *client, char *fields[], size_t field_count) {
    const char *command = fields[0];
    if (field_count < 2 || command[0] == '\0' || strlen(command) >= COMMAND_NAME_SIZE
        || !is_valid_request_id(fields[1])) {
        // Không đọc được request id thì phản hồi dùng request id 0 (protocol.md mục 4)
        request_t unreadable_request = { .id = "0", .command = command };
        send_error(client, &unreadable_request, STATUS_BAD_SYNTAX, "Sai cú pháp");
        return;
    }
    request_t request = { .id = fields[1], .command = command };

    if (strcmp(command, "HELLO") == 0) {
        handle_hello(client, &request, fields, field_count);
    }
    else if (strcmp(command, "PING") == 0) {
        handle_ping(client, &request, field_count);
    }
    else if (strcmp(command, "REGISTER") == 0) {
        handle_register(client, &request, fields, field_count);
    }
    else if (strcmp(command, "LOGIN") == 0) {
        handle_login(client, &request, fields, field_count);
    }
    else if (strcmp(command, "RESUME") == 0) {
        handle_resume(client, &request, fields, field_count);
    }
    else if (strcmp(command, "LOGOUT") == 0) {
        handle_logout(client, &request, field_count);
    }
    else if (strcmp(command, "QUIT") == 0) {
        handle_quit(client, &request, field_count);
    }
    else if (strcmp(command, "SEARCH") == 0) {
        handle_search(client, &request, fields, field_count);
    }
    else if (strcmp(command, "BOOK") == 0) {
        handle_book(client, &request, fields, field_count);
    }
    else if (strcmp(command, "COMPARE") == 0) {
        handle_compare(client, &request, fields, field_count);
    }
    else if (strcmp(command, "SEATMAP") == 0) {
        handle_seatmap(client, &request, fields, field_count);
    }
    else if (strcmp(command, "BOOKINGS") == 0) {
        handle_bookings(client, &request, field_count);
    }
    else if (strcmp(command, "TICKETS") == 0) {
        handle_tickets(client, &request, fields, field_count);
    }
    else if (strcmp(command, "TICKET") == 0) {
        handle_ticket(client, &request, fields, field_count);
    }
    else if (strcmp(command, "CANCEL_QUOTE") == 0) {
        handle_cancel_quote(client, &request, fields, field_count);
    }
    else if (strcmp(command, "CANCEL") == 0) {
        handle_cancel(client, &request, fields, field_count);
    }
    else if (strcmp(command, "CHANGE_QUOTE") == 0) {
        handle_change_quote(client, &request, fields, field_count);
    }
    else if (strcmp(command, "CHANGE") == 0) {
        handle_change(client, &request, fields, field_count);
    }
    else if (strcmp(command, "PAY") == 0) {
        handle_pay(client, &request, fields, field_count);
    }
    else if (strcmp(command, "ORDER") == 0) {
        handle_order(client, &request, fields, field_count);
    }
    else if (strcmp(command, "NOTIFICATIONS") == 0) {
        handle_notifications(client, &request, fields, field_count);
    }
    else if (strcmp(command, "NOTIFY_READ") == 0) {
        handle_notify_read(client, &request, fields, field_count);
    }
    else if (strcmp(command, "ADMIN_FLIGHT") == 0) {
        handle_admin_flight(client, &request, fields, field_count);
    }
    else {
        send_error(client, &request, STATUS_UNKNOWN_COMMAND, "Lệnh không tồn tại");
    }
}
