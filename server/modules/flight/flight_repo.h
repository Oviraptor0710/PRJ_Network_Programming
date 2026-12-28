// include guard
#ifndef SERVER_MODULES_FLIGHT_FLIGHT_REPO_H
#define SERVER_MODULES_FLIGHT_FLIGHT_REPO_H

// Tầng dữ liệu của module flight: mọi câu SQL của module nằm ở flight_repo.c, không chứa luật nghiệp vụ.
// Chỉ các file .c của module này được #include. Mọi hàm có thể trả thêm STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.

#include <sqlite3.h>
#include "flight.h"

// Điều kiện lọc chung của SEARCH và COMPARE; giờ đi nằm trong [day_start, day_end) và từ min_depart_at trở đi.
typedef struct {
    const char *origin;
    const char *destination;
    int64_t day_start;
    int64_t day_end;
    int64_t min_depart_at;
    int passengers;             // số ghế trống tối thiểu
    const char *seat_class;
    const char *airline_code;   // rỗng: mọi hãng. COMPARE bỏ qua trường này
} flight_filter_t;

status_t flight_repo_search(sqlite3 *db, const flight_filter_t *filter, flight_sort_t sort, flight_info_t rows[],
                            size_t max_rows, size_t *row_count);

status_t flight_repo_compare(sqlite3 *db, const flight_filter_t *filter, flight_compare_row_t rows[], size_t max_rows,
                             size_t *row_count);

status_t flight_repo_list_seats(sqlite3 *db, int64_t flight_id, const char *seat_class, flight_seat_t rows[],
                                size_t max_rows, size_t *row_count);

// Lỗi: STATUS_NOT_FOUND.
status_t flight_repo_get(sqlite3 *db, int64_t flight_id, flight_schedule_t *flight);

// Lỗi: STATUS_NOT_FOUND nếu chuyến không bán hạng này.
status_t flight_repo_get_fare(sqlite3 *db, int64_t flight_id, const char *seat_class, int64_t *price);

// Ghế còn trống. requested_seat_no rỗng thì lấy ghế đầu tiên của hạng (theo id). Lỗi: STATUS_NOT_FOUND.
status_t flight_repo_find_available_seat(sqlite3 *db, int64_t flight_id, const char *seat_class,
                                         const char *requested_seat_no, int64_t *seat_id,
                                         char seat_no[SEAT_NUMBER_SIZE]);

status_t flight_repo_count_available_seats(sqlite3 *db, int64_t flight_id, const char *seat_class, int *count);

// Ghế AVAILABLE -> HELD cho đơn order_id. *changed = false nếu ghế không còn AVAILABLE.
status_t flight_repo_hold_seat(sqlite3 *db, int64_t seat_id, int64_t order_id, bool *changed);

// Ghế HELD -> SOLD. *changed = false nếu ghế không còn HELD.
status_t flight_repo_sell_seat(sqlite3 *db, int64_t seat_id, bool *changed);

// Ghế -> AVAILABLE, không xét trạng thái cũ.
status_t flight_repo_release_seat(sqlite3 *db, int64_t seat_id);

// new_depart_at = 0 thì lưu NULL.
status_t flight_repo_insert_event(sqlite3 *db, int64_t flight_id, const char *kind, int64_t old_depart_at,
                                  int64_t new_depart_at, const char *reason, int64_t now);

// Đổi trạng thái chuyến và dời giờ đi, giờ đến cùng delta_seconds.
// Lỗi: STATUS_INVALID_VALUE nếu đã có chuyến cùng số hiệu ở giờ mới.
status_t flight_repo_shift(sqlite3 *db, int64_t flight_id, const char *new_status, int64_t delta_seconds);

// Chuyến đã hủy, hoặc từ giờ Unix since trở đi có lần đổi lịch hay lần hoãn từ min_delay_seconds trở lên.
status_t flight_repo_has_major_change(sqlite3 *db, int64_t flight_id, int64_t since, int64_t min_delay_seconds,
                                      bool *result);

#endif
