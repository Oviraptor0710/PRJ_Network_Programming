#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "dispatch.h"
#include "codec.h"
#include "config.h"
#include "net.h"
#include "protocol.h"
#include "size_limits.h"
#include "status.h"

#define REPLY_OK 100
#define MAX_EXTRA_FIELDS 4
#define SERVER_VERSION "1.0"

void send_response(client_t *client, const char *request_id, int code, const char *text,
                   const char *const extra[], size_t extra_count) {
    assert(extra_count <= MAX_EXTRA_FIELDS);

    char code_text[RESPONSE_CODE_SIZE];
    snprintf(code_text, sizeof(code_text), "%d", code);

    const char *parts[4 + MAX_EXTRA_FIELDS] = { "RES", request_id, code_text, text };
    for (size_t i = 0; i < extra_count; i++) {
        parts[4 + i] = extra[i];
    }

    char line[MAX_LINE_SIZE + 1];
    size_t line_length;
    if (codec_join(parts, 4 + extra_count, line, sizeof(line), &line_length) != STATUS_OK) {
        // Phản hồi của server luôn ngắn; vào đây là lỗi lập trình
        fprintf(stderr, "send_response: khong ghep duoc phan hoi ma %d\n", code);
        return;
    }
    if (net_send_all(client->socket, line, line_length) == -1) {
        client->should_close = true;
    }
}

static void send_error(client_t *client, const char *request_id, status_t code, const char *text) {
    send_response(client, request_id, (int)code, text, NULL, 0);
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

// Trả false (và đã gửi lỗi) nếu lệnh không dùng được ở trạng thái hiện tại.
static bool check_state(client_t *client, const char *request_id, session_state_t required_state) {
    if (client->state == required_state) return true;

    if (client->state == STATE_CONNECTED) {
        send_error(client, request_id, STATUS_NEED_HELLO, "Cần gửi HELLO trước");
    }
    else {
        // Theo bảng ở protocol.md mục 5.1: READY gửi lệnh không được phép thì nhận 305
        send_error(client, request_id, STATUS_NOT_AUTHENTICATED, "Lệnh này không dùng được ở trạng thái hiện tại");
    }
    return false;
}

// Trả false (và đã gửi lỗi) nếu số trường khác expected_count.
static bool check_field_count(client_t *client, const char *request_id, size_t field_count, size_t expected_count) {
    if (field_count == expected_count) return true;
    send_error(client, request_id, STATUS_WRONG_FIELD_COUNT, "Sai số trường của lệnh");
    return false;
}

// HELLO|<id>|<phiên bản giao thức>|<tên client>
static void handle_hello(client_t *client, const char *request_id, char *fields[], size_t field_count) {
    if (!check_state(client, request_id, STATE_CONNECTED)) return;
    if (!check_field_count(client, request_id, field_count, 4)) return;

    if (strcmp(fields[2], PROTOCOL_VERSION) != 0) {
        send_error(client, request_id, STATUS_NEED_HELLO, "Phiên bản giao thức không được hỗ trợ");
        return;
    }

    client->state = STATE_READY;
    char now[32];
    snprintf(now, sizeof(now), "%ld", (long)time(NULL));
    char hold_seconds[16];
    snprintf(hold_seconds, sizeof(hold_seconds), "%d", config_hold_seconds());
    const char *extra[] = { SERVER_VERSION, now, hold_seconds };
    send_response(client, request_id, REPLY_OK, "OK", extra, 3);
}

// PING|<id>
static void handle_ping(client_t *client, const char *request_id, size_t field_count) {
    if (!check_state(client, request_id, STATE_READY)) return;
    if (!check_field_count(client, request_id, field_count, 2)) return;

    char now[32];
    snprintf(now, sizeof(now), "%ld", (long)time(NULL));
    const char *extra[] = { now };
    send_response(client, request_id, REPLY_OK, "PONG", extra, 1);
}

// QUIT|<id>: dùng được ở mọi trạng thái
static void handle_quit(client_t *client, const char *request_id, size_t field_count) {
    if (!check_field_count(client, request_id, field_count, 2)) return;

    send_response(client, request_id, REPLY_OK, "BYE", NULL, 0);
    client->should_close = true;
}

void dispatch_command(client_t *client, char *fields[], size_t field_count) {
    const char *command = fields[0];
    if (field_count < 2 || command[0] == '\0' || strlen(command) >= COMMAND_NAME_SIZE
        || !is_valid_request_id(fields[1])) {
        // Không đọc được request id thì phản hồi dùng request id 0 (protocol.md mục 4)
        send_error(client, "0", STATUS_BAD_SYNTAX, "Sai cú pháp");
        return;
    }
    const char *request_id = fields[1];

    if (strcmp(command, "HELLO") == 0) {
        handle_hello(client, request_id, fields, field_count);
    }
    else if (strcmp(command, "PING") == 0) {
        handle_ping(client, request_id, field_count);
    }
    else if (strcmp(command, "QUIT") == 0) {
        handle_quit(client, request_id, field_count);
    }
    else {
        send_error(client, request_id, STATUS_UNKNOWN_COMMAND, "Lệnh không tồn tại");
    }
}
