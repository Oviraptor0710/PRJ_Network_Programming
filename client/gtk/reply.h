// include guard
#ifndef CLIENT_GTK_REPLY_H
#define CLIENT_GTK_REPLY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "client_core.h"

// Nơi duy nhất của client GTK biết thứ tự trường trong phản hồi (docs/protocol.md mục 7): đổi mỗi phản hồi thành struct có tên
// trường. Giao thức đổi thì sửa reply.c, không sửa màn hình. Không dùng GTK nên kiểm thử được riêng (tests/test_reply.c).
//
// Hàm ..._from_row đọc dòng ROW thứ row, hàm ..._from_reply đọc dòng RES. Trường thiếu thành chuỗi rỗng, 0 hoặc false. Chỉ gọi
// khi yêu cầu đã thành công. Số tiền giữ dạng chữ để đưa thẳng cho cc_format_money().

#define ID_TEXT_SIZE 24            // flight id, order id, notification id
#define AMOUNT_TEXT_SIZE 32

// ---------- Tài khoản ----------

// LOGIN, RESUME
typedef struct {
    char username[64];
    bool is_admin;
    char email[EMAIL_SIZE];
    char phone[PHONE_NUMBER_SIZE];
} session_t;
void session_from_reply(const cc_response_t *response, session_t *session);

// PROFILE
typedef struct {
    char email[EMAIL_SIZE];
    char phone[PHONE_NUMBER_SIZE];
    char title[TITLE_SIZE];
    char full_name[FULL_NAME_SIZE];
    char birth_date[DATE_SIZE];
    char identity_number[IDENTITY_NUMBER_SIZE];
} profile_t;
void profile_from_reply(const cc_response_t *response, profile_t *profile);

// ---------- Tìm chuyến và đặt chỗ ----------

// SEARCH
typedef struct {
    char id[ID_TEXT_SIZE];
    char airline_code[8];
    char airline_name[48];
    char number[16];
    char from[8], to[8];
    int64_t depart_at, arrive_at;  // giờ Unix
    int minutes;
    int64_t price;                 // giá một khách
    int free_seats;
    char status[16];
} flight_t;
bool flight_from_row(const cc_response_t *response, size_t row, flight_t *flight);   // false: dòng không dùng được

// COMPARE
typedef struct {
    char code[8];
    char name[48];
    int64_t flight_count;
    int64_t lowest_price, average_price;
    int shortest_minutes;
    int64_t earliest_depart_at;
} airline_offer_t;
void airline_offer_from_row(const cc_response_t *response, size_t row, airline_offer_t *offer);

// SEATMAP
typedef struct {
    char number[8];
    bool is_free;
} seat_t;
void seat_from_row(const cc_response_t *response, size_t row, seat_t *seat);

// ---------- Đơn và thanh toán ----------

// ORDER
typedef struct {
    bool is_change;                // đơn trả phí đổi vé
    char status[24];
    char amount[AMOUNT_TEXT_SIZE];
    int64_t hold_expires_at;       // giờ server
    char booking_code[16];
} order_t;
void order_from_reply(const cc_response_t *response, order_t *order);

// Các phản hồi chỉ cần một trường; con trỏ trỏ vào response
const char *booked_order_id(const cc_response_t *response);         // BOOK
const char *payment_link(const cc_response_t *response);            // PAY
const char *affected_ticket_count(const cc_response_t *response);   // SET_FLIGHT_STATUS

// ---------- Đặt chỗ và vé ----------

// BOOKINGS
typedef struct {
    char code[16];
    bool is_round_trip;
    int64_t created_at;
    char origin[8], destination[8];
    int64_t depart_at;
    char status[24];
    char payable_order[ID_TEXT_SIZE];      // rỗng khi không còn đơn nào chờ trả
    char payable_amount[AMOUNT_TEXT_SIZE];
    int64_t payable_expires_at;
    char contact_email[EMAIL_SIZE];
    char contact_phone[PHONE_NUMBER_SIZE];
    int64_t ticket_count, cancelled_ticket_count;
} booking_row_t;
void booking_from_row(const cc_response_t *response, size_t row, booking_row_t *booking);

// LIST_TICKETS
typedef struct {
    char number[24];
    char passenger[FULL_NAME_SIZE];
    char flight_number[16];
    char from[8], to[8];
    int64_t depart_at;
    char seat[8];
    char seat_class[12];
    char status[24];
    char price[AMOUNT_TEXT_SIZE];
    bool can_cancel;               // còn trong hạn hủy lúc server trả lời
} ticket_row_t;
void ticket_from_row(const cc_response_t *response, size_t row, ticket_row_t *ticket);

// TICKET_DETAIL
typedef struct {
    char number[24];
    char booking_code[16];
    char passenger[FULL_NAME_SIZE];
    char identity_number[IDENTITY_NUMBER_SIZE];
    char airline_name[48];
    char flight_number[16];
    char from[8], to[8];
    int64_t depart_at, arrive_at;
    char seat[8];
    char seat_class[12];
    char price[AMOUNT_TEXT_SIZE];
    char status[24];
} ticket_detail_t;
void ticket_detail_from_reply(const cc_response_t *response, ticket_detail_t *ticket);

// CANCEL_QUOTE
typedef struct {
    char fee[AMOUNT_TEXT_SIZE], refund[AMOUNT_TEXT_SIZE];
} cancel_quote_t;
void cancel_quote_from_reply(const cc_response_t *response, cancel_quote_t *quote);

// CANCEL_TICKET
typedef struct {
    bool is_refund_pending;        // đã gửi yêu cầu hoàn tiền sang VNPAY, chưa có kết quả
    char refund[AMOUNT_TEXT_SIZE];
} cancel_result_t;
void cancel_result_from_reply(const cc_response_t *response, cancel_result_t *result);

// CHANGE_QUOTE
typedef struct {
    char fee[AMOUNT_TEXT_SIZE], fare_difference[AMOUNT_TEXT_SIZE], total[AMOUNT_TEXT_SIZE];
} change_quote_t;
void change_quote_from_reply(const cc_response_t *response, change_quote_t *quote);

// CHANGE_TICKET: mã đơn phải trả để đổi xong (trỏ vào response), hoặc NULL nếu vé mới đã được cấp ngay
const char *change_order_id(const cc_response_t *response);

// ---------- Thông báo ----------

// NOTIFICATIONS
typedef struct {
    char id[ID_TEXT_SIZE];
    char kind[24];
    int64_t created_at;
    bool is_unread;
    char message[NOTIFICATION_MESSAGE_SIZE];
    char booking_code[BOOKING_CODE_SIZE];     // đặt chỗ liên quan; rỗng nếu không có hoặc có nhiều
} notification_row_t;
void notification_from_row(const cc_response_t *response, size_t row, notification_row_t *notification);

#endif
