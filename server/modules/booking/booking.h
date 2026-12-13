// include guard
#ifndef SERVER_MODULES_BOOKING_BOOKING_H
#define SERVER_MODULES_BOOKING_BOOKING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "size_limits.h"
#include "status.h"

// Một hành khách trong yêu cầu BOOK. Các con trỏ trỏ vào dòng lệnh đang xử lý (không sở hữu),
// trường để trống là chuỗi rỗng "".
typedef struct {
    const char *full_name;
    const char *birth_date;        // YYYY-MM-DD hoặc rỗng
    const char *identity_number;   // rỗng được
    const char *seat_out;          // ghế chiều đi; rỗng thì server tự chọn
    const char *seat_return;       // ghế chiều về; rỗng thì server tự chọn
} passenger_input_t;

typedef struct {
    const char *seat_class;        // "ECONOMY" hoặc "BUSINESS"
    const char *contact_email;
    int64_t flight_out;
    int64_t flight_return;         // 0: một chiều
    size_t passenger_count;        // 1..MAX_PASSENGERS
    passenger_input_t passengers[MAX_PASSENGERS];
} booking_request_t;

// Một vé chờ thanh toán: một hành khách trên một chặng
typedef struct {
    size_t passenger_number;       // thứ tự khách, từ 1
    bool is_return;                // false: chiều đi (OUT), true: chiều về (RET)
    int64_t flight_id;
    char seat_no[SEAT_NUMBER_SIZE];
    int64_t price;
} booking_item_t;

typedef struct {
    char code[BOOKING_CODE_SIZE];  // mã đặt chỗ 6 ký tự
    int64_t order_id;
    int64_t total_amount;
    int64_t hold_expires_at;       // giờ Unix; quá mốc này mà chưa thanh toán thì đơn hết hạn
    booking_item_t items[2 * MAX_PASSENGERS];
    size_t item_count;
} booking_result_t;

// Tạo đặt chỗ, hành khách và đơn trạng thái HOLD, giữ ghế cho mọi hành khách trên mọi chặng
// trong một transaction: thiếu một ghế thì không giữ ghế nào.
// Lỗi: STATUS_INVALID_VALUE, STATUS_FLIGHT_NOT_FOUND, STATUS_FLIGHT_NOT_BOOKABLE, STATUS_SEAT_UNAVAILABLE,
// STATUS_NOT_ENOUGH_SEATS, STATUS_TOO_MANY_PENDING, STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_create(int64_t user_id, const booking_request_t *request, booking_result_t *result);

#endif
