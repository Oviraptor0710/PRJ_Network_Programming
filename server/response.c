#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "response.h"
#include "codec.h"
#include "conn.h"
#include "log.h"

#define MAX_EXTRA_FIELDS 16   // TICKET_DETAIL trả 15 trường sau mã 100|OK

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
    log_message(client->conn.socket, client->peer, LOG_SEND, request->command, line);
    if (conn_send(&client->conn, line, line_length) == -1) {
        client->should_close = true;
    }
}

void send_error(client_t *client, const request_t *request, status_t code, const char *text) {
    send_response(client, request, (int)code, text, NULL, 0);
}

bool check_state(client_t *client, const request_t *request, session_state_t min_state, session_state_t max_state) {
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

bool check_field_count(client_t *client, const request_t *request, size_t field_count, size_t expected_count) {
    if (field_count == expected_count) return true;
    send_error(client, request, STATUS_WRONG_FIELD_COUNT, "Sai số trường của lệnh");
    return false;
}

// ---------- Phản hồi nhiều dòng (mã 101) ----------

void list_reply_init(list_reply_t *reply, client_t *client, const request_t *request) {
    memset(reply, 0, sizeof(*reply));
    reply->client = client;
    reply->request = request;
}

void list_reply_add(list_reply_t *reply, const char *const parts[], size_t part_count) {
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
    log_message(reply->client->conn.socket, reply->client->peer, LOG_SEND, reply->request->command, line);
}

void list_reply_send(list_reply_t *reply) {
    if (reply->failed) {
        send_response(reply->client, reply->request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống", NULL, 0);
    }
    else if (conn_send(&reply->client->conn, reply->data, reply->length) == -1) {
        reply->client->should_close = true;
    }
    free(reply->data);
    reply->data = NULL;
}

// ---------- Giá trị của trường ----------

bool parse_int_in_range(const char *text, long long min, long long max, long long *value) {
    size_t length = strlen(text);
    if (length == 0 || length > 18) return false;
    for (size_t i = 0; i < length; i++) {
        if (text[i] < '0' || text[i] > '9') return false;
    }
    *value = atoll(text);
    return *value >= min && *value <= max;
}

bool is_code_of_length(const char *text, size_t length) {
    if (strlen(text) != length) return false;
    for (size_t i = 0; i < length; i++) {
        bool is_upper = text[i] >= 'A' && text[i] <= 'Z';
        bool is_digit = text[i] >= '0' && text[i] <= '9';
        if (!is_upper && !is_digit) return false;
    }
    return true;
}

bool is_seat_class(const char *text) {
    return strcmp(text, "ECONOMY") == 0 || strcmp(text, "BUSINESS") == 0;
}

status_t client_visible_status(status_t status) {
    bool is_visible = status < 300 || status == STATUS_DATABASE_BUSY || status == STATUS_GATEWAY_UNAVAILABLE;
    return is_visible ? status : STATUS_INTERNAL_ERROR;
}

void int64_to_text(int64_t value, char *out, size_t out_size) {
    snprintf(out, out_size, "%lld", (long long)value);
}
