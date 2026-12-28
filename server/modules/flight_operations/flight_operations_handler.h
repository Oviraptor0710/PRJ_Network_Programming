// include guard
#ifndef SERVER_MODULES_FLIGHT_OPERATIONS_FLIGHT_OPERATIONS_HANDLER_H
#define SERVER_MODULES_FLIGHT_OPERATIONS_FLIGHT_OPERATIONS_HANDLER_H

// Tầng giao thức của module flight_operations: đọc trường, gọi nghiệp vụ (flight_operations.h) và gửi phản hồi.
// Chỉ dispatch.c gọi các hàm handle; fields[0] là tên lệnh, fields[1] là request id.

#include <stddef.h>
#include "response.h"

// SET_FLIGHT_STATUS|<id>|<flight id>|<DELAY/RESCHEDULE/CANCEL>|[giờ đi mới]|<lý do>
void flight_operations_handle_set_status(client_t *client, const request_t *request, char *fields[], size_t field_count);

#endif
