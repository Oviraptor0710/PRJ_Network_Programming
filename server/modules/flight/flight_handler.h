// include guard
#ifndef SERVER_MODULES_FLIGHT_FLIGHT_HANDLER_H
#define SERVER_MODULES_FLIGHT_FLIGHT_HANDLER_H

// Tầng giao thức của module flight: đọc trường, gọi nghiệp vụ (flight.h) và gửi phản hồi.
// Chỉ dispatch.c gọi các hàm handle; fields[0] là tên lệnh, fields[1] là request id.

#include <stddef.h>
#include "response.h"

// SEARCH|<id>|<from>|<to>|<ngày đi>|[ngày về]|<số khách>|<hạng>|[sắp xếp]|[hãng]
void flight_handle_search(client_t *client, const request_t *request, char *fields[], size_t field_count);

// COMPARE|<id>|<from>|<to>|<ngày đi>|<số khách>|<hạng>
void flight_handle_compare(client_t *client, const request_t *request, char *fields[], size_t field_count);

// SEATMAP|<id>|<flight id>|<hạng>
void flight_handle_seatmap(client_t *client, const request_t *request, char *fields[], size_t field_count);

#endif
