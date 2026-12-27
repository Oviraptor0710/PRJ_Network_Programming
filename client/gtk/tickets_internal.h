// include guard
#ifndef CLIENT_GTK_TICKETS_INTERNAL_H
#define CLIENT_GTK_TICKETS_INTERNAL_H

#include "app.h"

// Hàm dùng chung giữa các file của màn hình "Đơn của tôi" (tickets.c, ticket_card.c, ticket_change.c). Màn hình khác không dùng.

// ticket_card.c: thẻ một vé kèm các nút xem, đổi, hủy
GtkWidget *ticket_card(const ticket_row_t *ticket);

// ticket_change.c: mở phần hỏi xác nhận; xong thì tự làm mới danh sách đơn
void cancel_ticket(const char *number);
void change_ticket(const ticket_row_t *ticket);

#endif
