// include guard
#ifndef SERVER_MODULES_NOTIFY_NOTIFY_HANDLER_H
#define SERVER_MODULES_NOTIFY_NOTIFY_HANDLER_H

// Tầng giao thức của module notify: đọc trường, gọi nghiệp vụ (notify.h) và gửi phản hồi.
// Chỉ dispatch.c gọi các hàm handle; fields[0] là tên lệnh, fields[1] là request id.

#include <stddef.h>
#include "response.h"

// NOTIFICATIONS|<id>|<chỉ chưa đọc 0/1>
void notify_handle_list(client_t *client, const request_t *request, char *fields[], size_t field_count);

// NOTIFY_READ|<id>|<notification id>
void notify_handle_read(client_t *client, const request_t *request, char *fields[], size_t field_count);

#endif
