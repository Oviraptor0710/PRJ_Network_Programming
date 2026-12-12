#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "dispatch.h"
#include "auth.h"
#include "codec.h"
#include "config.h"
#include "log.h"
#include "net.h"
#include "protocol.h"
#include "size_limits.h"
#include "status.h"

#define MAX_EXTRA_FIELDS 4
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

// Trả false (và đã gửi lỗi) nếu số trường khác expected_count.
static bool check_field_count(client_t *client, const request_t *request, size_t field_count, size_t expected_count) {
    if (field_count == expected_count) return true;
    send_error(client, request, STATUS_WRONG_FIELD_COUNT, "Sai số trường của lệnh");
    return false;
}

// HELLO|<id>|<phiên bản giao thức>|<tên client>
static void handle_hello(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_CONNECTED, STATE_CONNECTED)) return;
    if (!check_field_count(client, request, field_count, 4)) return;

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
    if (!check_field_count(client, request, field_count, 2)) return;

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
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        default: return "Lỗi hệ thống";
    }
}

// REGISTER|<id>|<username>|<email>|<password>|[phone]
static void handle_register(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_READY)) return;
    if (!check_field_count(client, request, field_count, 6)) return;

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
    if (!check_field_count(client, request, field_count, 4)) return;

    auth_user_t user;
    status_t status = auth_login(fields[2], fields[3], client->socket, &user);
    if (status != STATUS_OK) {
        send_error(client, request, status < 300 || status == STATUS_DATABASE_BUSY ? status : STATUS_INTERNAL_ERROR,
                   account_error_text(status));
        return;
    }
    client->state = STATE_AUTHENTICATED;
    client->user_id = user.user_id;

    char user_id_text[24];
    snprintf(user_id_text, sizeof(user_id_text), "%lld", (long long)user.user_id);
    const char *extra[] = { user_id_text, user.username, user.is_admin ? "1" : "0", user.token };
    send_response(client, request, REPLY_OK, "OK", extra, 4);
}

// LOGOUT|<id>
static void handle_logout(client_t *client, const request_t *request, size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, 2)) return;

    auth_logout(client->user_id, client->socket);
    client->state = STATE_READY;
    send_response(client, request, REPLY_OK, "OK", NULL, 0);
}

// QUIT|<id>: dùng được ở mọi trạng thái
static void handle_quit(client_t *client, const request_t *request, size_t field_count) {
    if (!check_field_count(client, request, field_count, 2)) return;

    send_response(client, request, REPLY_OK, "BYE", NULL, 0);
    client->should_close = true;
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
    else if (strcmp(command, "LOGOUT") == 0) {
        handle_logout(client, &request, field_count);
    }
    else if (strcmp(command, "QUIT") == 0) {
        handle_quit(client, &request, field_count);
    }
    else {
        send_error(client, &request, STATUS_UNKNOWN_COMMAND, "Lệnh không tồn tại");
    }
}
