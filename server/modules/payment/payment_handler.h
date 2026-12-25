// include guard
#ifndef SERVER_MODULES_PAYMENT_PAYMENT_HANDLER_H
#define SERVER_MODULES_PAYMENT_PAYMENT_HANDLER_H

// Tầng giao thức của module payment: đọc trường, gọi nghiệp vụ (payment.h) và gửi phản hồi.
// Chỉ dispatch.c gọi các hàm handle; fields[0] là tên lệnh, fields[1] là request id.

#include <stddef.h>
#include "response.h"

// PAY|<id>|<order id>
void payment_handle_pay(client_t *client, const request_t *request, char *fields[], size_t field_count);

#endif
