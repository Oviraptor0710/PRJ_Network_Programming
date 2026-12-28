// include guard
#ifndef SERVER_MODULES_BOOKING_BOOKING_H
#define SERVER_MODULES_BOOKING_BOOKING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>
#include "size_limits.h"
#include "status.h"

// Một hành khách trong yêu cầu BOOK. Các con trỏ trỏ vào dòng lệnh đang xử lý (không sở hữu),
// trường để trống là chuỗi rỗng "".
typedef struct {
    const char *title;             // danh xưng: "MR" (ông, nam) hoặc "MS" (bà, nữ)
    const char *full_name;
    const char *birth_date;        // YYYY-MM-DD
    const char *identity_number;
    const char *seat_out;          // ghế chiều đi; rỗng thì server tự chọn
    const char *seat_return;       // ghế chiều về; rỗng thì server tự chọn
} passenger_input_t;

typedef struct {
    const char *seat_class;        // "ECONOMY" hoặc "BUSINESS"
    const char *contact_email;
    const char *contact_phone;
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

// ---------- Quản lý vé (docs/protocol.md mục 7.4) ----------
// Mọi hàm dưới đây chỉ làm việc với đặt chỗ và vé của user_id; của người khác trả STATUS_TICKET_NOT_FOUND
// (cũng là mã trả khi mã đặt chỗ hoặc số vé không tồn tại, để không lộ vé của người khác có thật hay không).

// Một dòng của BOOKINGS
typedef struct {
    char code[BOOKING_CODE_SIZE];
    char trip_type[TRIP_TYPE_SIZE];          // ONE_WAY hoặc ROUND_TRIP
    int64_t created_at;
    char origin[AIRPORT_CODE_SIZE];          // chặng đầu: chuyến có giờ đi sớm nhất trong đơn đặt mới
    char destination[AIRPORT_CODE_SIZE];
    int64_t depart_at;
    char latest_order_status[ORDER_STATUS_SIZE];
    int64_t payable_order_id;                // đơn HOLD hoặc PENDING_PAYMENT còn hạn, hết hạn sớm nhất; 0 nếu không có
    int64_t payable_amount;                  // số tiền và hạn giữ ghế của đơn đó (0 nếu không có)
    int64_t payable_expires_at;
    char contact_email[EMAIL_SIZE];          // thông tin liên hệ hiện tại của đặt chỗ
    char contact_phone[PHONE_NUMBER_SIZE];
    int64_t ticket_count;                    // số vé đã cấp, không tính vé cũ đã đổi sang vé khác
    int64_t cancelled_ticket_count;          // trong đó bao nhiêu vé đã hủy
} booking_summary_t;

// Danh sách đặt chỗ của người dùng, mới nhất trước, tối đa max_rows dòng.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_list(int64_t user_id, booking_summary_t rows[], size_t max_rows, size_t *row_count);

// Cập nhật email và số điện thoại liên hệ của một đặt chỗ của user_id.
// Lỗi: STATUS_INVALID_VALUE, STATUS_TICKET_NOT_FOUND, STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_update_contact(int64_t user_id, const char *booking_code, const char *contact_email,
                                const char *contact_phone);

// Một vé, đủ thông tin để in. LIST_TICKETS dùng một phần các trường, TICKET_DETAIL dùng tất cả.
typedef struct {
    char ticket_no[TICKET_NUMBER_SIZE];
    char booking_code[BOOKING_CODE_SIZE];
    char full_name[FULL_NAME_SIZE];
    char identity_number[IDENTITY_NUMBER_SIZE];   // rỗng nếu hành khách không khai
    char airline_name[AIRLINE_NAME_SIZE];
    char flight_number[FLIGHT_NUMBER_SIZE];
    char origin[AIRPORT_CODE_SIZE];
    char destination[AIRPORT_CODE_SIZE];
    int64_t depart_at;
    int64_t arrive_at;
    char seat_no[SEAT_NUMBER_SIZE];
    char seat_class[SEAT_CLASS_SIZE];
    int64_t price;
    char status[TICKET_STATUS_SIZE];
    int64_t issued_at;
    bool can_cancel;   // chỉ booking_list_tickets điền: còn trong hạn hủy lúc hỏi; đơn đổi đang chờ thì CANCEL_TICKET vẫn từ chối
} ticket_info_t;

// Mọi vé của một đặt chỗ (kể cả vé đã hủy hoặc đã đổi), xếp theo hành khách rồi giờ bay.
// Lỗi: STATUS_TICKET_NOT_FOUND, STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_list_tickets(int64_t user_id, const char *booking_code, ticket_info_t rows[], size_t max_rows,
                              size_t *row_count);

// Lỗi: STATUS_TICKET_NOT_FOUND, STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_get_ticket(int64_t user_id, const char *ticket_no, ticket_info_t *ticket);

typedef struct {
    int64_t fee;      // phí hoàn; 0 khi hãng hủy hoặc đổi lịch
    int64_t refund;   // số tiền được hoàn = max(0, giá vé - phí)
} cancel_quote_t;

// Báo giá hủy, không đổi gì.
// Lỗi: STATUS_TICKET_NOT_FOUND, STATUS_TICKET_STATE_INVALID, STATUS_CANCEL_NOT_ALLOWED,
// STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_cancel_quote(int64_t user_id, const char *ticket_no, cancel_quote_t *quote);

typedef struct {
    char new_status[TICKET_STATUS_SIZE];   // CANCEL_REQUESTED (còn tiền hoàn) hoặc REFUNDED (hoàn 0 đồng)
    int64_t refund;
} cancel_result_t;

// Hủy vé thật: đổi trạng thái vé, nhả ghế, và nếu có tiền hoàn thì ghi một yêu cầu hoàn (refunds, REQUESTED).
// Hàm này không gọi VNPAY; việc nền payment_send_refunds gửi yêu cầu, rồi báo kết quả bằng thông báo và PUSH|REFUND.
// Lỗi như booking_cancel_quote, thêm STATUS_ORDER_STATE_INVALID khi vé đang có đơn đổi chờ thanh toán.
status_t booking_cancel(int64_t user_id, const char *ticket_no, cancel_result_t *result);

typedef struct {
    int64_t fee;
    int64_t price_difference;   // max(0, giá mới - giá cũ)
    int64_t total;              // fee + price_difference
} change_quote_t;

// Báo giá đổi sang chuyến new_flight_id, hạng new_seat_class; không đổi gì.
// Lỗi: STATUS_TICKET_NOT_FOUND, STATUS_TICKET_STATE_INVALID, STATUS_CHANGE_NOT_ALLOWED,
// STATUS_FLIGHT_NOT_FOUND, STATUS_FLIGHT_NOT_BOOKABLE, STATUS_CHANGE_ROUTE_MISMATCH,
// STATUS_CHANGE_CLASS_DOWNGRADE, STATUS_NOT_ENOUGH_SEATS, STATUS_INVALID_VALUE (cùng chuyến cùng hạng),
// STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_change_quote(int64_t user_id, const char *ticket_no, int64_t new_flight_id,
                              const char *new_seat_class, change_quote_t *quote);

typedef struct {
    bool payment_required;                  // true: có đơn CHANGE chờ thanh toán; false: đã đổi xong
    char new_ticket_no[TICKET_NUMBER_SIZE]; // chỉ có nghĩa khi payment_required == false
    int64_t order_id;                       // chỉ có nghĩa khi payment_required == true
    int64_t amount;
    int64_t hold_expires_at;
} change_result_t;

// Đổi vé thật. new_seat_no rỗng thì chọn ghế trống đầu tiên. Tổng phải trả bằng 0 thì đổi ngay;
// lớn hơn 0 thì giữ ghế mới và tạo đơn CHANGE trạng thái HOLD (client gọi PAY sau đó).
// Lỗi như booking_change_quote, thêm STATUS_SEAT_UNAVAILABLE, STATUS_TOO_MANY_PENDING,
// STATUS_ORDER_STATE_INVALID (vé đã có một đơn đổi chờ thanh toán).
status_t booking_change(int64_t user_id, const char *ticket_no, int64_t new_flight_id, const char *new_seat_class,
                        const char *new_seat_no, change_result_t *result);

// ---------- Đơn (docs/protocol.md mục 7.3) ----------

typedef struct {
    int64_t order_id;
    char kind[ORDER_KIND_SIZE];             // BOOKING hoặc CHANGE
    char status[ORDER_STATUS_SIZE];
    int64_t amount;
    int64_t hold_expires_at;
    char booking_code[BOOKING_CODE_SIZE];
} order_info_t;

// Trạng thái hiện tại của một đơn của user_id; chỉ đọc. Đơn của người khác cũng trả STATUS_ORDER_NOT_FOUND.
// Lỗi: STATUS_ORDER_NOT_FOUND, STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_get_order(int64_t user_id, int64_t order_id, order_info_t *order);

// Khách tự hủy đơn HOLD hoặc PENDING_PAYMENT còn hạn: đơn thành EXPIRED và nhả ghế ngay; đơn CHANGE thì vé cũ giữ nguyên.
// Đơn đã có link thì vẫn được hỏi VNPAY thêm một thời gian (verify_deadline), lỡ khách đã trả thì tiền được hoàn.
// Lỗi: STATUS_ORDER_NOT_FOUND, STATUS_ORDER_EXPIRED, STATUS_ORDER_STATE_INVALID (VERIFYING, PAID, FAILED),
// STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_cancel_order(int64_t user_id, int64_t order_id);

// Các hàm dưới đây dành cho module payment, gọi bên trong transaction ghi của người gọi (db_begin_write).

// Kiểm tra đơn của user_id có thanh toán được không: HOLD hoặc PENDING_PAYMENT, còn hạn giữ ghế, số tiền lớn hơn 0.
// Đơn HOLD được chuyển sang PENDING_PAYMENT và *became_pending = true; đơn đã PENDING_PAYMENT giữ nguyên,
// *became_pending = false.
// Lỗi: STATUS_ORDER_NOT_FOUND, STATUS_ORDER_EXPIRED (trạng thái EXPIRED hoặc quá hạn giữ ghế),
// STATUS_ORDER_STATE_INVALID (PAID, FAILED, VERIFYING hoặc số tiền 0), STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_begin_payment(sqlite3 *db, int64_t user_id, int64_t order_id, int64_t now, order_info_t *order,
                               bool *became_pending);

// Khách đã quay về từ trang thanh toán: đơn PENDING_PAYMENT -> VERIFYING, vẫn giữ ghế. Đơn ở trạng thái khác thì không
// đổi gì (không phải lỗi). Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_begin_verifying(sqlite3 *db, int64_t order_id, int64_t now);

// Kết quả khi đơn được chốt (PAID, FAILED hoặc EXPIRED). Người gọi đẩy PUSH sau COMMIT.
typedef struct {
    int64_t user_id;
    int64_t order_id;
    char booking_code[BOOKING_CODE_SIZE];
    int ticket_count;                 // số vé vừa cấp; 0 khi đơn không được thanh toán
    int64_t notification_id;
    char message[NOTIFICATION_MESSAGE_SIZE];
} settled_order_t;

// Đơn PENDING_PAYMENT hoặc VERIFYING đã được VNPAY xác nhận trả tiền -> PAID: ghế HELD thành SOLD, mỗi dòng hàng được
// cấp một vé ISSUED; đơn CHANGE thì vé cũ thành EXCHANGED và nhả ghế cũ. Lưu thông báo TICKET cho chủ đơn và xếp email
// vé vào hàng đợi.
// Lỗi: STATUS_ORDER_STATE_INVALID (đơn không còn PENDING_PAYMENT hoặc VERIFYING, ví dụ đã EXPIRED: tiền đã nhận
// nhưng không cấp vé, người gọi phải tính chuyện hoàn tiền), STATUS_SEAT_UNAVAILABLE, STATUS_DATABASE_BUSY,
// STATUS_INTERNAL_ERROR.
status_t booking_mark_paid(sqlite3 *db, int64_t order_id, int64_t now, settled_order_t *settled);

// Đơn PENDING_PAYMENT hoặc VERIFYING mà VNPAY xác nhận chưa trả tiền -> final_status ("FAILED" hoặc "EXPIRED"),
// nhả ghế, lưu thông báo ORDER cho chủ đơn. Lỗi: STATUS_INVALID_VALUE (final_status sai), STATUS_ORDER_STATE_INVALID,
// STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_close_unpaid(sqlite3 *db, int64_t order_id, const char *final_status, int64_t now,
                              settled_order_t *settled);

// Vé đang hoàn tiền từ old_status sang new_status (CANCEL_REQUESTED, REFUNDING, REFUNDED, REFUND_REJECTED). Vé không ở
// old_status thì không đổi gì (không phải lỗi). Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_set_refund_status(sqlite3 *db, int64_t ticket_id, const char *old_status, const char *new_status,
                                   int64_t now);

// Dành cho module flight_operations: một người có vé ISSUED trên chuyến bị hãng đổi, và một email liên hệ của họ.
typedef struct {
    int64_t user_id;
    char email[EMAIL_SIZE];    // email liên hệ của đặt chỗ, có thể khác email tài khoản
    int64_t notification_id;   // 0 khi trả về; người gọi điền sau khi lưu thông báo
} booking_affected_user_t;

// Mọi người có vé ISSUED trên chuyến, mỗi cặp (người, email liên hệ) một dòng; *ticket_count là tổng số vé.
// Một người có nhiều đặt chỗ với email liên hệ khác nhau thì có nhiều dòng, luôn nằm liền nhau.
// Người gọi free(*users). Dùng chung transaction của người gọi. Lỗi thì *users = NULL.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t booking_list_affected_users(sqlite3 *db, int64_t flight_id, booking_affected_user_t **users,
                                     size_t *user_count, int *ticket_count);

// Việc nền, đăng ký với scheduler chạy mỗi giây (docs/business-rules.md mục 3.4): đơn HOLD quá hạn -> EXPIRED
// và nhả ghế; PENDING_PAYMENT quá hạn -> VERIFYING (vẫn giữ ghế); VERIFYING quá verify_deadline -> EXPIRED
// và nhả ghế. Mỗi đơn EXPIRED có thông báo ORDER và tin PUSH|ORDER cho người đang online.
// Mỗi lần chạy xử lý tối đa 50 đơn; lỗi database chỉ ghi log, lần quét sau thử lại.
void booking_expire_orders(void);

#endif
