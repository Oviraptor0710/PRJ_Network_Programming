#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "reply.h"
#include "status.h"

// Chép trường vào mảng của struct, cắt bớt nếu dài hơn
#define COPY(target, text) snprintf(target, sizeof(target), "%s", text)

static int64_t to_number(const char *text) {
    return strtoll(text, NULL, 10);
}

// ---------- Tài khoản ----------

// OK|<user id>|<username>|<is admin 0/1>|<token>|<email>|[phone]
void session_from_reply(const cc_response_t *response, session_t *session) {
    COPY(session->username, cc_field(response, 1));
    session->is_admin = strcmp(cc_field(response, 2), "1") == 0;
    COPY(session->email, cc_field(response, 4));
    COPY(session->phone, cc_field(response, 5));
}

// OK|<user id>|<username>|<email>|[phone]|[danh xưng]|[họ tên]|[ngày sinh]|[số giấy tờ]
void profile_from_reply(const cc_response_t *response, profile_t *profile) {
    COPY(profile->email, cc_field(response, 2));
    COPY(profile->phone, cc_field(response, 3));
    COPY(profile->title, cc_field(response, 4));
    COPY(profile->full_name, cc_field(response, 5));
    COPY(profile->birth_date, cc_field(response, 6));
    COPY(profile->identity_number, cc_field(response, 7));
}

// ---------- Tìm chuyến và đặt chỗ ----------

// <chiều>|<flight id>|<mã hãng>|<tên hãng>|<số hiệu>|<from>|<to>|<giờ đi>|<giờ đến>|<số phút>|<hạng>|<giá>|<ghế trống>|<trạng thái>
bool flight_from_row(const cc_response_t *response, size_t row, flight_t *flight) {
    COPY(flight->id, cc_row_field(response, row, 1));
    COPY(flight->airline_code, cc_row_field(response, row, 2));
    COPY(flight->airline_name, cc_row_field(response, row, 3));
    COPY(flight->number, cc_row_field(response, row, 4));
    COPY(flight->from, cc_row_field(response, row, 5));
    COPY(flight->to, cc_row_field(response, row, 6));
    flight->depart_at = to_number(cc_row_field(response, row, 7));
    flight->arrive_at = to_number(cc_row_field(response, row, 8));
    flight->minutes = (int)to_number(cc_row_field(response, row, 9));
    flight->price = to_number(cc_row_field(response, row, 11));
    flight->free_seats = (int)to_number(cc_row_field(response, row, 12));
    COPY(flight->status, cc_row_field(response, row, 13));
    return flight->id[0] != '\0' && flight->depart_at > 0;
}

// <mã hãng>|<tên hãng>|<số chuyến>|<giá thấp nhất>|<giá trung bình>|<số phút bay ngắn nhất>|<giờ đi sớm nhất>
void airline_offer_from_row(const cc_response_t *response, size_t row, airline_offer_t *offer) {
    COPY(offer->code, cc_row_field(response, row, 0));
    COPY(offer->name, cc_row_field(response, row, 1));
    offer->flight_count = to_number(cc_row_field(response, row, 2));
    offer->lowest_price = to_number(cc_row_field(response, row, 3));
    offer->average_price = to_number(cc_row_field(response, row, 4));
    offer->shortest_minutes = (int)to_number(cc_row_field(response, row, 5));
    offer->earliest_depart_at = to_number(cc_row_field(response, row, 6));
}

// <số ghế>|<FREE hoặc TAKEN>
void seat_from_row(const cc_response_t *response, size_t row, seat_t *seat) {
    COPY(seat->number, cc_row_field(response, row, 0));
    seat->is_free = strcmp(cc_row_field(response, row, 1), "FREE") == 0;
}

// ---------- Đơn và thanh toán ----------

// OK|<order id>|<BOOKING/CHANGE>|<trạng thái>|<số tiền>|<hạn giữ ghế>|<mã đặt chỗ>
void order_from_reply(const cc_response_t *response, order_t *order) {
    order->is_change = strcmp(cc_field(response, 1), "CHANGE") == 0;
    COPY(order->status, cc_field(response, 2));
    COPY(order->amount, cc_field(response, 3));
    order->hold_expires_at = to_number(cc_field(response, 4));
    COPY(order->booking_code, cc_field(response, 5));
}

// OK|<số dòng>|<mã đặt chỗ>|<order id>|<tổng tiền>|<hạn giữ ghế>
const char *booked_order_id(const cc_response_t *response) {
    return cc_field(response, 2);
}

// OK|<link thanh toán>|<hạn của link>
const char *payment_link(const cc_response_t *response) {
    return cc_field(response, 0);
}

// OK|<số vé bị ảnh hưởng>
const char *affected_ticket_count(const cc_response_t *response) {
    return cc_field(response, 0);
}

// ---------- Đặt chỗ và vé ----------

// <mã đặt chỗ>|<ONE_WAY/ROUND_TRIP>|<ngày tạo>|<from>|<to>|<giờ đi>|<trạng thái đơn>|[order id chờ trả]|[số tiền]|[hạn giữ ghế]|
// <email liên hệ>|[điện thoại liên hệ]|<số vé>|<số vé đã hủy>
void booking_from_row(const cc_response_t *response, size_t row, booking_row_t *booking) {
    COPY(booking->code, cc_row_field(response, row, 0));
    booking->is_round_trip = strcmp(cc_row_field(response, row, 1), "ROUND_TRIP") == 0;
    booking->created_at = to_number(cc_row_field(response, row, 2));
    COPY(booking->origin, cc_row_field(response, row, 3));
    COPY(booking->destination, cc_row_field(response, row, 4));
    booking->depart_at = to_number(cc_row_field(response, row, 5));
    COPY(booking->status, cc_row_field(response, row, 6));
    COPY(booking->payable_order, cc_row_field(response, row, 7));
    COPY(booking->payable_amount, cc_row_field(response, row, 8));
    booking->payable_expires_at = to_number(cc_row_field(response, row, 9));
    COPY(booking->contact_email, cc_row_field(response, row, 10));
    COPY(booking->contact_phone, cc_row_field(response, row, 11));
    booking->ticket_count = to_number(cc_row_field(response, row, 12));
    booking->cancelled_ticket_count = to_number(cc_row_field(response, row, 13));
}

// <số vé>|<họ tên>|<số hiệu>|<from>|<to>|<giờ đi>|<ghế>|<hạng>|<trạng thái>|<giá>|<hủy được>
void ticket_from_row(const cc_response_t *response, size_t row, ticket_row_t *ticket) {
    COPY(ticket->number, cc_row_field(response, row, 0));
    COPY(ticket->passenger, cc_row_field(response, row, 1));
    COPY(ticket->flight_number, cc_row_field(response, row, 2));
    COPY(ticket->from, cc_row_field(response, row, 3));
    COPY(ticket->to, cc_row_field(response, row, 4));
    ticket->depart_at = to_number(cc_row_field(response, row, 5));
    COPY(ticket->seat, cc_row_field(response, row, 6));
    COPY(ticket->seat_class, cc_row_field(response, row, 7));
    COPY(ticket->status, cc_row_field(response, row, 8));
    COPY(ticket->price, cc_row_field(response, row, 9));
    ticket->can_cancel = strcmp(cc_row_field(response, row, 10), "1") == 0;
}

// OK|<số vé>|<mã đặt chỗ>|<họ tên>|<số giấy tờ>|<tên hãng>|<số hiệu>|<from>|<to>|<giờ đi>|<giờ đến>|<ghế>|<hạng>|<giá>|
// <trạng thái>|<giờ cấp>
void ticket_detail_from_reply(const cc_response_t *response, ticket_detail_t *ticket) {
    COPY(ticket->number, cc_field(response, 0));
    COPY(ticket->booking_code, cc_field(response, 1));
    COPY(ticket->passenger, cc_field(response, 2));
    COPY(ticket->identity_number, cc_field(response, 3));
    COPY(ticket->airline_name, cc_field(response, 4));
    COPY(ticket->flight_number, cc_field(response, 5));
    COPY(ticket->from, cc_field(response, 6));
    COPY(ticket->to, cc_field(response, 7));
    ticket->depart_at = to_number(cc_field(response, 8));
    ticket->arrive_at = to_number(cc_field(response, 9));
    COPY(ticket->seat, cc_field(response, 10));
    COPY(ticket->seat_class, cc_field(response, 11));
    COPY(ticket->price, cc_field(response, 12));
    COPY(ticket->status, cc_field(response, 13));
}

// OK|<phí hoàn>|<số tiền được hoàn>
void cancel_quote_from_reply(const cc_response_t *response, cancel_quote_t *quote) {
    COPY(quote->fee, cc_field(response, 0));
    COPY(quote->refund, cc_field(response, 1));
}

// OK|<trạng thái vé mới>|<số tiền hoàn>
void cancel_result_from_reply(const cc_response_t *response, cancel_result_t *result) {
    result->is_refund_pending = strcmp(cc_field(response, 0), "CANCEL_REQUESTED") == 0;
    COPY(result->refund, cc_field(response, 1));
}

// OK|<phí đổi>|<chênh lệch>|<tổng phải trả>
void change_quote_from_reply(const cc_response_t *response, change_quote_t *quote) {
    COPY(quote->fee, cc_field(response, 0));
    COPY(quote->fare_difference, cc_field(response, 1));
    COPY(quote->total, cc_field(response, 2));
}

// 100|DONE|<số vé mới> hoặc 102|PAYMENT_REQUIRED|<order id>|<số tiền>|<hạn giữ ghế>
const char *change_order_id(const cc_response_t *response) {
    return response->code == REPLY_PAYMENT_REQUIRED ? cc_field(response, 0) : NULL;
}

// ---------- Thông báo ----------

// <notification id>|<loại>|<giờ tạo>|<đã đọc 0/1>|<nội dung>|[mã đặt chỗ]
void notification_from_row(const cc_response_t *response, size_t row, notification_row_t *notification) {
    COPY(notification->id, cc_row_field(response, row, 0));
    COPY(notification->kind, cc_row_field(response, row, 1));
    notification->created_at = to_number(cc_row_field(response, row, 2));
    notification->is_unread = strcmp(cc_row_field(response, row, 3), "1") != 0;
    COPY(notification->message, cc_row_field(response, row, 4));
    COPY(notification->booking_code, cc_row_field(response, row, 5));
}
