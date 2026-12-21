// include guard
#ifndef SERVER_MODULES_PUSH_PUSH_H
#define SERVER_MODULES_PUSH_PUSH_H

#include <stdbool.h>
#include <stdint.h>

// Tin đẩy PUSH (docs/protocol.md mục 8). Tin đẩy không có request id và không cần trả lời.
// Mọi hàm gửi tới kết nối đang đăng nhập của user_id; trả true nếu đã gửi, false nếu người dùng không online
// hoặc không gửi được. Trả false không phải lỗi: thông báo đã nằm trong bảng notifications nên người dùng
// sẽ thấy khi đăng nhập lại (NOTIFICATIONS|<id>|1).

// PUSH|ORDER|<order id>|<trạng thái mới>|<notification id>|<nội dung>
bool push_order(int64_t user_id, int64_t order_id, const char *new_status, int64_t notification_id,
                const char *message);

// PUSH|TICKET|<mã đặt chỗ>|<order id>|<số vé được cấp>|<notification id>
bool push_ticket(int64_t user_id, const char *booking_code, int64_t order_id, int ticket_count,
                 int64_t notification_id);

// PUSH|FLIGHT|<flight id>|<số hiệu>|<DELAY/RESCHEDULE/CANCEL>|<giờ đi cũ>|[giờ đi mới]|<notification id>|<lý do>
// new_depart_at = 0: để trống trường giờ đi mới (hủy chuyến).
bool push_flight(int64_t user_id, int64_t flight_id, const char *flight_number, const char *change_kind,
                 int64_t old_depart_at, int64_t new_depart_at, int64_t notification_id, const char *reason);

// PUSH|REFUND|<số vé>|<REFUNDED/REFUND_REJECTED>|<số tiền>|<notification id>
bool push_refund(int64_t user_id, const char *ticket_no, const char *refund_status, int64_t amount,
                 int64_t notification_id);

#endif
