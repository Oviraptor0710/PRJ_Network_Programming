#include <stdio.h>
#include <string.h>
#include <time.h>
#include "flight_operations_handler.h"
#include "flight_operations.h"

// Số trường mong đợi, tính cả tên lệnh và request id (docs/protocol.md)
enum {
    SET_FLIGHT_STATUS_EXPECTED_FIELD_COUNT = 6    // SET_FLIGHT_STATUS, id, flight id, loại, giờ đi mới, lý do
};

static const char *flight_operations_error_text(status_t status) {
    switch (status) {
        case STATUS_INVALID_VALUE: return "Giá trị sai định dạng hoặc giờ đi mới không hợp lệ";
        case STATUS_FLIGHT_NOT_FOUND: return "Không có chuyến bay này";
        case STATUS_FLIGHT_NOT_BOOKABLE: return "Chuyến bay đã hủy, đã bay hoặc quá giờ đi";
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        default: return "Lỗi hệ thống";
    }
}

static bool parse_flight_change(const char *text, flight_operations_change_t *change) {
    if (strcmp(text, "DELAY") == 0) *change = FLIGHT_OPERATIONS_DELAY;
    else if (strcmp(text, "RESCHEDULE") == 0) *change = FLIGHT_OPERATIONS_RESCHEDULE;
    else if (strcmp(text, "CANCEL") == 0) *change = FLIGHT_OPERATIONS_CANCEL;
    else return false;
    return true;
}

// SET_FLIGHT_STATUS|<id>|<flight id>|<DELAY/RESCHEDULE/CANCEL>|[giờ đi mới]|<lý do>
void flight_operations_handle_set_status(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, SET_FLIGHT_STATUS_EXPECTED_FIELD_COUNT)) return;
    // 3xx trước 2xx (protocol.md mục 6.3): thiếu quyền được báo trước khi xét giá trị
    if (!client->is_admin) {
        send_error(client, request, STATUS_FORBIDDEN, "Cần quyền quản trị");
        return;
    }

    long long flight_id, new_depart_at = 0;
    flight_operations_change_t change;
    const char *reason = fields[5];
    bool is_valid = parse_int_in_range(fields[2], 1, INT64_MAX, &flight_id)
                    && parse_flight_change(fields[3], &change)
                    && reason[0] != '\0' && strlen(reason) < FLIGHT_REASON_SIZE;
    if (is_valid) {
        // Giờ đi mới bắt buộc với DELAY, RESCHEDULE; để rỗng với CANCEL
        if (change == FLIGHT_OPERATIONS_CANCEL) is_valid = fields[4][0] == '\0';
        else is_valid = parse_int_in_range(fields[4], 1, INT64_MAX, &new_depart_at);
    }
    if (!is_valid) {
        send_error(client, request, STATUS_INVALID_VALUE, flight_operations_error_text(STATUS_INVALID_VALUE));
        return;
    }

    int ticket_count, pushed_count;
    status_t status = flight_operations_set_status(flight_id, change, new_depart_at, reason, (int64_t)time(NULL),
                                                   &ticket_count, &pushed_count);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), flight_operations_error_text(status));
        return;
    }
    char ticket_count_text[16];
    snprintf(ticket_count_text, sizeof(ticket_count_text), "%d", ticket_count);
    const char *extra[] = { ticket_count_text };
    send_response(client, request, REPLY_OK, "OK", extra, 1);
}
