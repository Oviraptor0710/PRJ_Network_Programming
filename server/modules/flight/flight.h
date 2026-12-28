// include guard
#ifndef SERVER_MODULES_FLIGHT_FLIGHT_H
#define SERVER_MODULES_FLIGHT_FLIGHT_H

#include <sqlite3.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "size_limits.h"
#include "status.h"

// Cách sắp xếp kết quả SEARCH (docs/protocol.md mục 7.2)
typedef enum {
    FLIGHT_SORT_PRICE,
    FLIGHT_SORT_DURATION,
    FLIGHT_SORT_DEPART
} flight_sort_t;

// Một chuyến trong kết quả tìm kiếm
typedef struct {
    int64_t flight_id;
    char airline_code[AIRLINE_CODE_SIZE];
    char airline_name[AIRLINE_NAME_SIZE];
    char flight_number[FLIGHT_NUMBER_SIZE];
    char origin[AIRPORT_CODE_SIZE];
    char destination[AIRPORT_CODE_SIZE];
    int64_t depart_at;           // giờ Unix (giây)
    int64_t arrive_at;
    int duration_minutes;
    char seat_class[SEAT_CLASS_SIZE];
    int64_t price;               // giá một khách
    int free_seats;              // số ghế trống của hạng đã chọn
    char status[FLIGHT_STATUS_SIZE];
} flight_info_t;

// Một dòng kết quả COMPARE: thống kê của một hãng trên tuyến
typedef struct {
    char airline_code[AIRLINE_CODE_SIZE];
    char airline_name[AIRLINE_NAME_SIZE];
    int flight_count;            // số chuyến còn đủ ghế
    int64_t min_price;           // giá thấp nhất (một khách)
    int64_t avg_price;           // giá trung bình (một khách), làm tròn
    int shortest_minutes;        // thời gian bay ngắn nhất
    int64_t earliest_depart_at;  // giờ đi sớm nhất (giờ Unix)
} flight_compare_row_t;

// Một ghế trong kết quả SEATMAP. HELD và SOLD đều coi là đã có người (không lộ đơn của người khác).
typedef struct {
    char seat_no[SEAT_NUMBER_SIZE];
    bool is_free;
} flight_seat_t;

// Thông tin cơ bản của một chuyến, để module khác kiểm tra tuyến, giờ và trạng thái
typedef struct {
    int64_t flight_id;
    char flight_number[FLIGHT_NUMBER_SIZE];
    char origin[AIRPORT_CODE_SIZE];
    char destination[AIRPORT_CODE_SIZE];
    int64_t depart_at;
    int64_t arrive_at;
    char status[FLIGHT_STATUS_SIZE];
} flight_schedule_t;

// Đổi "YYYY-MM-DD" (giờ Việt Nam) thành giây Unix của 00:00 ngày đó. Trả false nếu sai định dạng
// hoặc ngày không có thật (ví dụ 2026-02-30).
bool flight_parse_date(const char *text, int64_t *day_start);

// Tìm chuyến một chiều origin -> destination trong ngày bắt đầu từ day_start (giờ Unix).
// Chỉ trả chuyến SCHEDULED/DELAYED, khởi hành sau hiện tại ít nhất 3 giờ, còn ít nhất `passengers` ghế trống
// ở hạng seat_class. airline_code rỗng nghĩa là mọi hãng. Ghi tối đa max_rows dòng vào rows.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t flight_search(const char *origin, const char *destination, int64_t day_start, int passengers,
                       const char *seat_class, flight_sort_t sort, const char *airline_code,
                       flight_info_t rows[], size_t max_rows, size_t *row_count);

// So sánh các hãng trên tuyến origin -> destination trong ngày bắt đầu từ day_start. Cùng điều kiện chuyến
// với flight_search; mỗi hãng có ít nhất một chuyến phù hợp cho một dòng, xếp theo giá thấp nhất.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t flight_compare(const char *origin, const char *destination, int64_t day_start, int passengers,
                        const char *seat_class, flight_compare_row_t rows[], size_t max_rows, size_t *row_count);

// Sơ đồ ghế của một chuyến ở hạng seat_class, theo thứ tự ghế (id). Ghi tối đa max_rows ghế vào rows.
// Hạng không có ghế nào thì row_count = 0.
// Lỗi: STATUS_FLIGHT_NOT_FOUND, STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t flight_seatmap(int64_t flight_id, const char *seat_class, flight_seat_t rows[], size_t max_rows,
                        size_t *row_count);

// Dưới đây là các hàm dùng chung một transaction với module gọi (booking hoặc flight_operations mở transaction rồi truyền db xuống).

// Đọc chuyến, không xét còn bán được hay không. Lỗi: STATUS_FLIGHT_NOT_FOUND.
status_t flight_get(sqlite3 *db, int64_t flight_id, flight_schedule_t *flight);

// Đọc chuyến và kiểm tra còn bán được.
// Lỗi: STATUS_FLIGHT_NOT_FOUND, STATUS_FLIGHT_NOT_BOOKABLE (hủy, đã bay hoặc còn dưới 3 giờ).
status_t flight_get_bookable(sqlite3 *db, int64_t flight_id, flight_schedule_t *flight);

// Giá một khách của chuyến ở hạng seat_class. Lỗi: STATUS_NOT_FOUND nếu chuyến không bán hạng này.
status_t flight_get_fare(sqlite3 *db, int64_t flight_id, const char *seat_class, int64_t *price);

// Giữ một ghế cho đơn order_id. requested_seat_no rỗng thì lấy ghế trống đầu tiên của hạng.
// Thành công: ghi seat_id và số ghế.
// Lỗi: STATUS_SEAT_UNAVAILABLE (ghế chọn đã có người giữ hoặc không tồn tại), STATUS_NOT_ENOUGH_SEATS (hết ghế).
status_t flight_hold_seat(sqlite3 *db, int64_t flight_id, const char *seat_class, const char *requested_seat_no,
                          int64_t order_id, int64_t *seat_id, char seat_no[SEAT_NUMBER_SIZE]);

// Số ghế còn trống (AVAILABLE) của một chuyến ở hạng seat_class.
status_t flight_count_free_seats(sqlite3 *db, int64_t flight_id, const char *seat_class, int *count);

// Ghế HELD -> SOLD (đơn đã trả tiền, hoặc đổi vé miễn phí). Lỗi: STATUS_SEAT_UNAVAILABLE nếu ghế không còn HELD.
status_t flight_sell_seat(sqlite3 *db, int64_t seat_id);

// Ghế -> AVAILABLE (hủy vé, hoặc vé cũ được đổi đi). Không kiểm tra trạng thái cũ.
status_t flight_release_seat(sqlite3 *db, int64_t seat_id);

// Ghi một dòng flight_events rồi cập nhật trạng thái và giờ của chuyến (giờ đến dời cùng khoảng với giờ đi).
// new_status: DELAYED, RESCHEDULED hoặc CANCELLED. new_depart_at = 0 khi hủy. Người gọi đã kiểm tra quy tắc đổi chuyến.
// Lỗi: STATUS_INVALID_VALUE nếu đã có chuyến cùng số hiệu ở giờ mới.
status_t flight_apply_change(sqlite3 *db, const flight_schedule_t *flight, const char *new_status,
                             int64_t new_depart_at, const char *reason, int64_t now);

// *result = true nếu hãng đã hủy chuyến, hoặc từ giờ Unix since trở đi đã đổi lịch hay hoãn từ min_delay_seconds trở lên.
// since là lúc khách đặt vé: thay đổi trước đó thì khách đã biết khi mua nên không tính.
status_t flight_has_major_change(sqlite3 *db, int64_t flight_id, int64_t since, int64_t min_delay_seconds, bool *result);

#endif
