// include guard
#ifndef SERVER_MODULES_BOOKING_BOOKING_REPO_H
#define SERVER_MODULES_BOOKING_BOOKING_REPO_H

// Tầng dữ liệu của module booking: mọi câu SQL của module nằm ở booking_repo.c, không chứa luật nghiệp vụ.
// Chỉ các file .c của module này được #include. Mọi hàm có thể trả thêm STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
// Một số câu SELECT nối với bảng của module khác (flights, airlines, seats, payments, users) chỉ để đọc;
// ghi vào bảng của module khác thì phải gọi hàm công khai của module đó (docs/architecture.md mục 3).

#include <sqlite3.h>
#include "booking.h"

// ---------- Tạo đặt chỗ và đơn ----------

// Đếm đơn đang chờ thanh toán (HOLD, PENDING_PAYMENT, VERIFYING) của người dùng.
status_t booking_repo_count_pending_orders(sqlite3 *db, int64_t user_id, int *count);

// *is_duplicate = true (và trả STATUS_OK, chưa ghi gì) nếu code đã có: người gọi sinh mã khác rồi thử lại.
// Câu INSERT lỗi không hủy transaction của SQLite nên thử lại trong cùng transaction được.
status_t booking_repo_insert_booking(sqlite3 *db, int64_t user_id, const char *code, const char *trip_type,
                                     const char *contact_email, const char *contact_phone, int64_t now,
                                     int64_t *booking_id, bool *is_duplicate);

status_t booking_repo_insert_passenger(sqlite3 *db, int64_t booking_id, const passenger_input_t *passenger,
                                       int64_t *passenger_id);

// kind: "BOOKING" hoặc "CHANGE". order_status: trạng thái đầu tiên của đơn ("HOLD", hoặc "PAID" khi đổi vé miễn phí).
status_t booking_repo_insert_order(sqlite3 *db, int64_t booking_id, const char *kind, const char *order_status,
                                   int64_t amount, int64_t hold_expires_at, int64_t now, int64_t *order_id);

// replaces_ticket_id = 0: dòng hàng không thay vé nào (đơn BOOKING). order_item_id có thể là NULL.
status_t booking_repo_insert_order_item(sqlite3 *db, int64_t order_id, int64_t passenger_id, int64_t flight_id,
                                        int64_t seat_id, const char *seat_class, int64_t price, int64_t change_fee,
                                        int64_t replaces_ticket_id, int64_t *order_item_id);

// ---------- Đơn ----------

#define TRIP_TEXT_SIZE 256

typedef struct {
    int64_t user_id;
    char booking_code[BOOKING_CODE_SIZE];
    char contact_email[EMAIL_SIZE];
    bool is_change;              // đơn trả phí đổi vé; trip khi đó là chuyến mới
    char trip[TRIP_TEXT_SIZE];   // " Hà Nội → Đà Nẵng, bay 05/01/2027, khứ hồi" (có dấu cách đầu); rỗng nếu đơn không có chặng nào
} order_owner_t;

typedef struct {
    int64_t order_item_id;
    int64_t seat_id;
    int64_t replaces_ticket_id;   // 0: không thay vé nào (đơn BOOKING)
} order_item_t;

// Đơn của user_id. Đơn của người khác và đơn không tồn tại cùng trả STATUS_NOT_FOUND.
status_t booking_repo_get_order(sqlite3 *db, int64_t user_id, int64_t order_id, order_info_t *order);

// Đơn từ old_status sang new_status. verify_deadline = 0 thì lưu NULL. *changed = false nếu đơn không còn ở old_status.
status_t booking_repo_move_order(sqlite3 *db, int64_t order_id, const char *old_status, const char *new_status,
                                 int64_t verify_deadline, int64_t now, bool *changed);

// Đơn PENDING_PAYMENT hoặc VERIFYING -> new_status (PAID, FAILED, EXPIRED). *changed = false nếu đơn ở trạng thái khác.
status_t booking_repo_settle_order(sqlite3 *db, int64_t order_id, const char *new_status, int64_t now, bool *changed);

typedef struct {
    int64_t order_id;
    char status[ORDER_STATUS_SIZE];
} due_order_t;

// Tối đa max_orders đơn đã đến hạn xử lý: HOLD hoặc PENDING_PAYMENT quá hạn giữ ghế, VERIFYING quá verify_deadline.
status_t booking_repo_find_due_orders(sqlite3 *db, int64_t now, due_order_t orders[], size_t max_orders, size_t *count);

status_t booking_repo_list_order_items(sqlite3 *db, int64_t order_id, order_item_t items[], size_t max_items,
                                       size_t *count);

// Các ghế đơn này đang giữ (HELD). Ghế đã SOLD hay của đơn khác không được trả về.
status_t booking_repo_list_held_seats(sqlite3 *db, int64_t order_id, int64_t seat_ids[], size_t max_seats,
                                      size_t *count);

// Chủ đơn, mã đặt chỗ và email liên hệ. Lỗi: STATUS_NOT_FOUND.
status_t booking_repo_get_order_owner(sqlite3 *db, int64_t order_id, order_owner_t *owner);

// ---------- Xem đặt chỗ và vé ----------

// Mới nhất trước. now dùng để chọn đơn còn trả tiền được của mỗi đặt chỗ.
status_t booking_repo_list_bookings(sqlite3 *db, int64_t user_id, int64_t now, booking_summary_t rows[],
                                    size_t max_rows, size_t *row_count);

// Đặt chỗ có tồn tại và thuộc người dùng này không. Lỗi: STATUS_NOT_FOUND.
status_t booking_repo_check_booking_owner(sqlite3 *db, int64_t user_id, const char *booking_code);

// Cập nhật email và số điện thoại liên hệ của đặt chỗ thuộc user_id. *updated = false nếu không tồn tại hoặc của người khác.
status_t booking_repo_update_contact(sqlite3 *db, int64_t user_id, const char *booking_code,
                                     const char *contact_email, const char *contact_phone, bool *updated);

// Xếp theo hành khách rồi giờ bay.
status_t booking_repo_list_tickets(sqlite3 *db, int64_t user_id, const char *booking_code, ticket_info_t rows[],
                                   size_t max_rows, size_t *row_count);

// Vé được cấp từ một đơn, theo thứ tự cấp.
status_t booking_repo_list_order_tickets(sqlite3 *db, int64_t order_id, ticket_info_t rows[], size_t max_rows,
                                         size_t *row_count);

// Lỗi: STATUS_NOT_FOUND nếu vé không tồn tại hoặc của người khác.
status_t booking_repo_get_ticket(sqlite3 *db, int64_t user_id, const char *ticket_no, ticket_info_t *ticket);

// ---------- Cấp, hủy và đổi vé ----------

// Thông tin của một vé, đủ để xét hủy và đổi
typedef struct {
    int64_t ticket_id;
    int64_t order_item_id;
    int64_t seat_id;
    int64_t passenger_id;
    int64_t booking_id;
    int64_t flight_id;
    char ticket_status[TICKET_STATUS_SIZE];
    char seat_class[SEAT_CLASS_SIZE];
    int64_t price;
    int64_t ordered_at;   // lúc tạo đơn sinh ra vé này
    int64_t depart_at;
    char origin[AIRPORT_CODE_SIZE];
    char destination[AIRPORT_CODE_SIZE];
} ticket_record_t;

// Lỗi: STATUS_NOT_FOUND nếu vé không tồn tại hoặc của người khác.
status_t booking_repo_get_ticket_record(sqlite3 *db, int64_t user_id, const char *ticket_no, ticket_record_t *ticket);

// Thêm một vé ISSUED. *is_duplicate = true (và trả STATUS_OK, chưa ghi gì) nếu số vé đã có.
status_t booking_repo_insert_ticket(sqlite3 *db, const char *ticket_no, int64_t order_item_id, int64_t seat_id,
                                    int64_t now, int64_t *ticket_id, bool *is_duplicate);

// Vé ISSUED -> new_status. exchanged_to = 0 thì lưu NULL. *changed = false nếu vé không còn ISSUED.
status_t booking_repo_close_ticket(sqlite3 *db, int64_t ticket_id, const char *new_status, int64_t exchanged_to,
                                   int64_t now, bool *changed);

// Vé từ old_status sang new_status trong lúc hoàn tiền. *changed = false nếu vé không còn ở old_status.
status_t booking_repo_move_ticket(sqlite3 *db, int64_t ticket_id, const char *old_status, const char *new_status,
                                  int64_t now, bool *changed);

// Ghế của một vé còn ISSUED. Lỗi: STATUS_NOT_FOUND nếu vé không còn ISSUED.
status_t booking_repo_get_issued_seat(sqlite3 *db, int64_t ticket_id, int64_t *seat_id);

// Vé có đang được một đơn đổi vé chờ thanh toán thay thế không.
status_t booking_repo_has_open_change(sqlite3 *db, int64_t ticket_id, bool *result);

// Giao dịch SUCCESS đã trả tiền cho một dòng hàng (*payment_id, 0 nếu không có) và dòng hàng của vé mà nó thay thế
// (*previous_item_id, 0 nếu không thay vé nào).
status_t booking_repo_get_item_payment(sqlite3 *db, int64_t order_item_id, int64_t *payment_id,
                                       int64_t *previous_item_id);

// Thêm yêu cầu hoàn tiền REQUESTED; module payment gửi nó sang VNPAY. reason: "USER_CANCEL" hoặc "AIRLINE_CHANGE".
status_t booking_repo_insert_refund(sqlite3 *db, int64_t payment_id, int64_t ticket_id, const cancel_quote_t *quote,
                                    const char *reason, int64_t now);

// Xem booking_list_affected_users trong booking.h.
status_t booking_repo_list_affected_users(sqlite3 *db, int64_t flight_id, booking_affected_user_t **users,
                                          size_t *user_count, int *ticket_count);

#endif
