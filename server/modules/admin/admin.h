// include guard
#ifndef SERVER_MODULES_ADMIN_ADMIN_H
#define SERVER_MODULES_ADMIN_ADMIN_H

#include <stdint.h>
#include "size_limits.h"
#include "status.h"

// Loại thay đổi của ADMIN_FLIGHT (docs/protocol.md mục 7.6)
typedef enum {
    ADMIN_FLIGHT_DELAY,        // hoãn: giờ đi mới phải sau giờ đi cũ
    ADMIN_FLIGHT_RESCHEDULE,   // đổi lịch: giờ đi mới khác giờ đi cũ, ở tương lai
    ADMIN_FLIGHT_CANCEL        // hủy chuyến: không có giờ đi mới
} admin_flight_change_t;

// Hoãn, đổi lịch hoặc hủy một chuyến. Trong một transaction: ghi flight_events, cập nhật chuyến (giờ đến dời
// cùng khoảng với giờ đi), lưu thông báo FLIGHT và xếp email cho mọi người có vé ISSUED của chuyến này.
// Sau khi commit, gửi PUSH|FLIGHT cho những người đang online.
// new_depart_at: giờ Unix, bỏ qua khi CANCEL. now: giờ Unix hiện tại. reason: 1..255 byte.
// ticket_count: số vé bị ảnh hưởng; pushed_count: số người đã nhận tin đẩy (đang online).
// Lỗi: STATUS_FLIGHT_NOT_FOUND, STATUS_FLIGHT_NOT_BOOKABLE (chuyến đã hủy, đã bay hoặc quá giờ đi),
// STATUS_INVALID_VALUE (giờ đi mới sai quy tắc, hoặc trùng chuyến khác cùng số hiệu), STATUS_DATABASE_BUSY,
// STATUS_INTERNAL_ERROR.
status_t admin_change_flight(int64_t flight_id, admin_flight_change_t change, int64_t new_depart_at,
                             const char *reason, int64_t now, int *ticket_count, int *pushed_count);

#endif
