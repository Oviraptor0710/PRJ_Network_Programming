// include guard
#ifndef SERVER_MODULES_BOOKING_BOOKING_INTERNAL_H
#define SERVER_MODULES_BOOKING_BOOKING_INTERNAL_H

// Nghiệp vụ dùng chung giữa các file .c bên trong module booking.
// Module khác không được #include file này; chúng chỉ dùng booking.h. Các câu SQL nằm ở booking_repo.h.

#include <sqlite3.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "booking_repo.h"
#include "size_limits.h"
#include "status.h"

#define MAX_PENDING_ORDERS 2   // số đơn chờ thanh toán tối đa của một người, docs/business-rules.md mục 3.2

// Cấp một vé ISSUED cho dòng hàng order_item_id, với số vé 13 chữ số ngẫu nhiên (trùng thì sinh lại).
// Người gọi chịu trách nhiệm đổi ghế sang SOLD. Dùng cho đổi vé miễn phí và cho đơn vừa thanh toán.
status_t booking_issue_ticket(sqlite3 *db, int64_t order_item_id, int64_t seat_id, int64_t now,
                              char ticket_no[TICKET_NUMBER_SIZE], int64_t *ticket_id);

// Nhả mọi ghế đơn đang giữ. Ghế đã SOLD hay của đơn khác không bị đụng.
status_t booking_release_order_seats(sqlite3 *db, int64_t order_id);

// Lời nhắn khi đơn kết thúc mà chưa trả tiền. is_failed: thanh toán thất bại, ngược lại là hết hạn. Đơn đổi vé thì
// nói rõ vé cũ vẫn còn, để khách không tưởng mất vé mà đặt lại.
void booking_write_unpaid_message(const order_owner_t *owner, bool is_failed, char *message, size_t message_size);

#endif
