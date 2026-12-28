// include guard
#ifndef SERVER_MODULES_BOOKING_BOOKING_HANDLER_H
#define SERVER_MODULES_BOOKING_BOOKING_HANDLER_H

// Tầng giao thức của module booking: đọc trường, gọi nghiệp vụ (booking.h) và gửi phản hồi.
// Chỉ dispatch.c gọi các hàm handle; fields[0] là tên lệnh, fields[1] là request id.

#include <stddef.h>
#include "response.h"

// BOOK|<id>|<hạng>|<email>|<điện thoại>|<flight id đi>|[flight id về]|<n>| rồi n nhóm:
// <danh xưng>|<họ tên>|<ngày sinh>|<số giấy tờ>|[ghế đi]|[ghế về]
void booking_handle_book(client_t *client, const request_t *request, char *fields[], size_t field_count);

// BOOKINGS|<id>
void booking_handle_bookings(client_t *client, const request_t *request, size_t field_count);

// UPDATE_CONTACT|<id>|<mã đặt chỗ>|<email liên hệ>|<điện thoại liên hệ>
void booking_handle_contact(client_t *client, const request_t *request, char *fields[], size_t field_count);

// LIST_TICKETS|<id>|<mã đặt chỗ>
void booking_handle_tickets(client_t *client, const request_t *request, char *fields[], size_t field_count);

// TICKET_DETAIL|<id>|<số vé>
void booking_handle_ticket(client_t *client, const request_t *request, char *fields[], size_t field_count);

// CANCEL_QUOTE|<id>|<số vé>
void booking_handle_cancel_quote(client_t *client, const request_t *request, char *fields[], size_t field_count);

// CANCEL_TICKET|<id>|<số vé>
void booking_handle_cancel(client_t *client, const request_t *request, char *fields[], size_t field_count);

// CHANGE_QUOTE|<id>|<số vé>|<flight id mới>|<hạng mới>
void booking_handle_change_quote(client_t *client, const request_t *request, char *fields[], size_t field_count);

// CHANGE_TICKET|<id>|<số vé>|<flight id mới>|<hạng mới>|[ghế]
void booking_handle_change(client_t *client, const request_t *request, char *fields[], size_t field_count);

// ORDER|<id>|<order id>
void booking_handle_order(client_t *client, const request_t *request, char *fields[], size_t field_count);

// CANCEL_ORDER|<id>|<order id>
void booking_handle_cancel_order(client_t *client, const request_t *request, char *fields[], size_t field_count);

// Chữ tiếng Việt cho mã lỗi về đơn; module payment dùng chung cho lệnh PAY.
const char *booking_order_error_text(status_t status);

#endif
