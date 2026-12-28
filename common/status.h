// include guard
#ifndef COMMON_STATUS_H
#define COMMON_STATUS_H

// Giá trị 2xx, 3xx, 9xx trùng mã phản hồi trong docs/protocol.md mục 6.3,
// nên handler gửi thẳng giá trị enum cho client. Thành công nội bộ là 0;
// handler đổi thành 100 (OK), 101 (OK_LIST) hoặc 102 (PAYMENT_REQUIRED) khi gửi.
// Mã phản hồi thành công gửi cho client (docs/protocol.md mục 6.3)
#define REPLY_OK 100
#define REPLY_OK_LIST 101
#define REPLY_PAYMENT_REQUIRED 102   // CHANGE_TICKET: đã giữ ghế mới, phải trả thêm tiền mới đổi xong

typedef enum {
    STATUS_OK = 0,

    // 2xx: lỗi nghiệp vụ

    // Tài khoản
    STATUS_INVALID_VALUE = 200,          // giá trị sai định dạng hoặc ngoài phạm vi
    STATUS_USERNAME_TAKEN = 201,         // tên đăng nhập đã có
    STATUS_EMAIL_TAKEN = 202,            // email đã có
    STATUS_BAD_CREDENTIALS = 203,        // sai tên đăng nhập hoặc mật khẩu (không nói rõ sai cái nào)
    STATUS_WEAK_PASSWORD = 204,          // mật khẩu dưới 8 ký tự
    STATUS_SESSION_INVALID = 205,        // token RESUME sai hoặc hết hạn
    STATUS_EMAIL_CODE_INVALID = 206,     // mã gửi qua email sai, hết hạn hoặc đã nhập sai quá số lần

    // Chuyến bay
    STATUS_FLIGHT_NOT_FOUND = 210,       // không có chuyến
    STATUS_FLIGHT_NOT_BOOKABLE = 211,    // chuyến đã hủy, đã bay hoặc còn dưới 3 giờ

    // Giữ ghế và đơn
    STATUS_SEAT_UNAVAILABLE = 220,       // ghế được chọn đã có người giữ hoặc đã bán
    STATUS_NOT_ENOUGH_SEATS = 221,       // không đủ ghế trống ở hạng đã chọn
    STATUS_TOO_MANY_PENDING = 222,       // đã có 2 đơn đang chờ thanh toán
    STATUS_ORDER_NOT_FOUND = 223,        // không có đơn, hoặc đơn của người khác
    STATUS_ORDER_EXPIRED = 224,          // đơn đã hết hạn giữ ghế
    STATUS_ORDER_STATE_INVALID = 225,    // thao tác không hợp với trạng thái đơn (ví dụ thanh toán đơn đã PAID)

    // Vé
    STATUS_TICKET_NOT_FOUND = 240,       // không có vé, hoặc vé của người khác
    STATUS_CANCEL_NOT_ALLOWED = 241,     // hết hạn hủy hoặc hạng vé không được hủy
    STATUS_CHANGE_NOT_ALLOWED = 242,     // hết hạn đổi
    STATUS_CHANGE_ROUTE_MISMATCH = 243,  // chuyến mới khác tuyến
    STATUS_CHANGE_CLASS_DOWNGRADE = 244, // hạng mới thấp hơn hạng cũ
    STATUS_TICKET_STATE_INVALID = 245,   // vé không ở trạng thái ISSUED

    // Thông báo
    STATUS_NOTIFICATION_NOT_FOUND = 250, // không có thông báo, hoặc thông báo của người khác

    // 3xx: lỗi yêu cầu
    STATUS_BAD_SYNTAX = 300,             // sai cú pháp ABNF, % sai, request id sai
    STATUS_UNKNOWN_COMMAND = 301,        // lệnh không tồn tại
    STATUS_WRONG_FIELD_COUNT = 302,      // sai số trường của lệnh
    STATUS_LINE_TOO_LONG = 303,          // dòng quá 4096 byte
    STATUS_NEED_HELLO = 304,             // chưa HELLO, hoặc phiên bản giao thức không hỗ trợ
    STATUS_NOT_AUTHENTICATED = 305,      // lệnh cần đăng nhập
    STATUS_FORBIDDEN = 306,              // cần quyền quản trị
    STATUS_ALREADY_AUTHENTICATED = 307,  // đã đăng nhập rồi

    // 9xx: lỗi hệ thống
    STATUS_INTERNAL_ERROR = 900,         // lỗi không lường trước (chi tiết chỉ ghi vào log server)
    STATUS_DATABASE_BUSY = 901,          // SQLite bận quá busy_timeout
    STATUS_GATEWAY_UNAVAILABLE = 902,    // chưa cấu hình hoặc không gọi được VNPAY; không gọi được SMTP
    STATUS_SERVER_FULL = 903,            // đủ số client tối đa; server gửi mã này rồi đóng kết nối

    // Lỗi nội bộ, không bao giờ gửi cho client (handler đổi thành 900)
    STATUS_OUT_OF_MEMORY = 1000,
    STATUS_IO_ERROR = 1001,              // recv/send/file lỗi
    STATUS_TRUNCATED = 1002,             // chuỗi không vừa buffer
    STATUS_NOT_FOUND = 1003              // không có dòng trong database; service đổi thành 2xx phù hợp
} status_t;

// Mô tả tiếng Việt, dùng làm trường text của phản hồi
const char *status_text(status_t status);

#endif // COMMON_STATUS_H
