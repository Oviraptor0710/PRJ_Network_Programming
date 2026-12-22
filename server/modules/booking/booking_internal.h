// include guard
#ifndef SERVER_MODULES_BOOKING_BOOKING_INTERNAL_H
#define SERVER_MODULES_BOOKING_BOOKING_INTERNAL_H

// Hàm dùng chung giữa các file .c bên trong module booking (booking_create.c, booking_manage.c).
// Module khác không được #include file này; chúng chỉ dùng booking.h.

#include <sqlite3.h>
#include <stdint.h>
#include "size_limits.h"
#include "status.h"

status_t booking_prepare(sqlite3 *db, const char *sql, sqlite3_stmt **stmt);

// Chạy một câu INSERT/UPDATE đã bind xong rồi finalize.
status_t booking_finish(sqlite3 *db, sqlite3_stmt *stmt);

// Đếm đơn đang chờ thanh toán (HOLD, PENDING_PAYMENT, VERIFYING) của người dùng.
status_t booking_count_pending_orders(sqlite3 *db, int64_t user_id, int *count);

// kind: "BOOKING" hoặc "CHANGE". order_status: trạng thái đầu tiên của đơn ("HOLD", hoặc "PAID" khi đổi vé miễn phí).
status_t booking_insert_order(sqlite3 *db, int64_t booking_id, const char *kind, const char *order_status,
                              int64_t amount, int64_t hold_expires_at, int64_t now, int64_t *order_id);

// replaces_ticket_id = 0: dòng hàng không thay vé nào (đơn BOOKING). order_item_id có thể là NULL.
status_t booking_insert_order_item(sqlite3 *db, int64_t order_id, int64_t passenger_id, int64_t flight_id,
                                   int64_t seat_id, const char *seat_class, int64_t price, int64_t change_fee,
                                   int64_t replaces_ticket_id, int64_t *order_item_id);

// Cấp một vé ISSUED cho dòng hàng order_item_id, với số vé 13 chữ số ngẫu nhiên (trùng thì sinh lại).
// Người gọi chịu trách nhiệm đổi ghế sang SOLD. Dùng cho đổi vé miễn phí và, sau này, cho việc cấp vé khi đơn PAID.
status_t booking_issue_ticket(sqlite3 *db, int64_t order_item_id, int64_t seat_id, int64_t now,
                              char ticket_no[TICKET_NUMBER_SIZE], int64_t *ticket_id);

// Nhả mọi ghế HELD của đơn order_id (ghế -> AVAILABLE). Dùng chung cho đơn hết hạn và đơn thanh toán thất bại.
status_t booking_release_order_seats(sqlite3 *db, int64_t order_id);

// Đọc chủ đơn và mã đặt chỗ để soạn thông báo.
status_t booking_load_owner(sqlite3 *db, int64_t order_id, int64_t *user_id, char code[BOOKING_CODE_SIZE]);

#endif
