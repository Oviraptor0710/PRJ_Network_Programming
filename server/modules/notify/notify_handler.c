#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "notify_handler.h"
#include "notify.h"

// Số trường mong đợi, tính cả tên lệnh và request id (docs/protocol.md)
enum {
    NOTIFICATIONS_EXPECTED_FIELD_COUNT = 3,  // NOTIFICATIONS, id, chỉ chưa đọc
    MARK_READ_EXPECTED_FIELD_COUNT     = 3   // MARK_READ, id, notification id
};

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
void notify_handle_list(client_t *client, const request_t *request, char *fields[], size_t field_count) {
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
                              notification->is_read ? "1" : "0", notification->message,
                              notification->booking_code };
        list_reply_add(&reply, row, 8);
    }
    list_reply_send(&reply);
    free(rows);
}

// MARK_READ|<id>|<notification id>
void notify_handle_read(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, MARK_READ_EXPECTED_FIELD_COUNT)) return;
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
