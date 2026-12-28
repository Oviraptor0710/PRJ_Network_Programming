#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "dispatch.h"
#include "flight_operations_handler.h"
#include "auth_handler.h"
#include "booking_handler.h"
#include "config.h"
#include "flight_handler.h"
#include "notify_handler.h"
#include "payment_handler.h"
#include "protocol.h"

#define SERVER_VERSION "1.0"

// Số trường mong đợi, tính cả tên lệnh và request id (docs/protocol.md)
enum {
    HELLO_EXPECTED_FIELD_COUNT = 4,   // HELLO, id, phiên bản, tên client
    PING_EXPECTED_FIELD_COUNT  = 2,   // PING, id
    QUIT_EXPECTED_FIELD_COUNT  = 2    // QUIT, id
};

// request id: 1 .. 2147483647, không có số 0 đứng đầu (protocol.md mục 4)
static bool is_valid_request_id(const char *text) {
    size_t length = strlen(text);
    if (length == 0 || length > 10 || text[0] == '0') return false;
    for (size_t i = 0; i < length; i++) {
        if (text[i] < '0' || text[i] > '9') return false;
    }
    return atoll(text) <= 2147483647LL;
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

// QUIT|<id>: dùng được ở mọi trạng thái
static void handle_quit(client_t *client, const request_t *request, size_t field_count) {
    if (!check_field_count(client, request, field_count, QUIT_EXPECTED_FIELD_COUNT)) return;

    send_response(client, request, REPLY_OK, "BYE", NULL, 0);
    client->should_close = true;
}

// ---------- Chọn handler ----------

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
    else if (strcmp(command, "VERIFY_EMAIL") == 0) {
        auth_handle_verify_email(client, &request, fields, field_count);
    }
    else if (strcmp(command, "REGISTER") == 0) {
        auth_handle_register(client, &request, fields, field_count);
    }
    else if (strcmp(command, "LOGIN") == 0) {
        auth_handle_login(client, &request, fields, field_count);
    }
    else if (strcmp(command, "RESUME") == 0) {
        auth_handle_resume(client, &request, fields, field_count);
    }
    else if (strcmp(command, "FORGOT_PASSWORD") == 0) {
        auth_handle_forgot_password(client, &request, fields, field_count);
    }
    else if (strcmp(command, "RESET_PASSWORD") == 0) {
        auth_handle_reset_password(client, &request, fields, field_count);
    }
    else if (strcmp(command, "LOGOUT") == 0) {
        auth_handle_logout(client, &request, field_count);
    }
    else if (strcmp(command, "PROFILE") == 0) {
        auth_handle_profile(client, &request, field_count);
    }
    else if (strcmp(command, "UPDATE_PROFILE") == 0) {
        auth_handle_update_profile(client, &request, fields, field_count);
    }
    else if (strcmp(command, "CHANGE_PASSWORD") == 0) {
        auth_handle_change_password(client, &request, fields, field_count);
    }
    else if (strcmp(command, "QUIT") == 0) {
        handle_quit(client, &request, field_count);
    }
    else if (strcmp(command, "SEARCH") == 0) {
        flight_handle_search(client, &request, fields, field_count);
    }
    else if (strcmp(command, "BOOK") == 0) {
        booking_handle_book(client, &request, fields, field_count);
    }
    else if (strcmp(command, "COMPARE") == 0) {
        flight_handle_compare(client, &request, fields, field_count);
    }
    else if (strcmp(command, "SEATMAP") == 0) {
        flight_handle_seatmap(client, &request, fields, field_count);
    }
    else if (strcmp(command, "BOOKINGS") == 0) {
        booking_handle_bookings(client, &request, field_count);
    }
    else if (strcmp(command, "UPDATE_CONTACT") == 0) {
        booking_handle_contact(client, &request, fields, field_count);
    }
    else if (strcmp(command, "LIST_TICKETS") == 0) {
        booking_handle_tickets(client, &request, fields, field_count);
    }
    else if (strcmp(command, "TICKET_DETAIL") == 0) {
        booking_handle_ticket(client, &request, fields, field_count);
    }
    else if (strcmp(command, "CANCEL_QUOTE") == 0) {
        booking_handle_cancel_quote(client, &request, fields, field_count);
    }
    else if (strcmp(command, "CANCEL_TICKET") == 0) {
        booking_handle_cancel(client, &request, fields, field_count);
    }
    else if (strcmp(command, "CHANGE_QUOTE") == 0) {
        booking_handle_change_quote(client, &request, fields, field_count);
    }
    else if (strcmp(command, "CHANGE_TICKET") == 0) {
        booking_handle_change(client, &request, fields, field_count);
    }
    else if (strcmp(command, "PAY") == 0) {
        payment_handle_pay(client, &request, fields, field_count);
    }
    else if (strcmp(command, "ORDER") == 0) {
        booking_handle_order(client, &request, fields, field_count);
    }
    else if (strcmp(command, "CANCEL_ORDER") == 0) {
        booking_handle_cancel_order(client, &request, fields, field_count);
    }
    else if (strcmp(command, "NOTIFICATIONS") == 0) {
        notify_handle_list(client, &request, fields, field_count);
    }
    else if (strcmp(command, "MARK_READ") == 0) {
        notify_handle_read(client, &request, fields, field_count);
    }
    else if (strcmp(command, "SET_FLIGHT_STATUS") == 0) {
        flight_operations_handle_set_status(client, &request, fields, field_count);
    }
    else {
        send_error(client, &request, STATUS_UNKNOWN_COMMAND, "Lệnh không tồn tại");
    }
}
