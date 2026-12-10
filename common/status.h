// include guard
#ifndef COMMON_STATUS_H
#define COMMON_STATUS_H

// Giá trị 2xx, 3xx, 9xx trùng mã phản hồi trong docs/protocol.md mục 6.3,
// nên handler gửi thẳng giá trị enum cho client. Thành công nội bộ là 0;
// handler đổi thành 100 (OK) hoặc 101 (OK_LIST) khi gửi.
typedef enum {
    ST_OK = 0,

    // 2xx: lỗi nghiệp vụ

    // Tài khoản
    ST_INVALID_VALUE = 200,          // giá trị sai định dạng hoặc ngoài phạm vi
    ST_USERNAME_TAKEN = 201,         // tên đăng nhập đã có
    ST_EMAIL_TAKEN = 202,            // email đã có
    ST_BAD_CREDENTIALS = 203,        // sai tên đăng nhập hoặc mật khẩu (không nói rõ sai cái nào)
    ST_WEAK_PASSWORD = 204,          // mật khẩu dưới 8 ký tự
    ST_SESSION_INVALID = 205,        // token RESUME sai hoặc hết hạn

    // Chuyến bay
    ST_FLIGHT_NOT_FOUND = 210,       // không có chuyến
    ST_FLIGHT_NOT_BOOKABLE = 211,    // chuyến đã hủy, đã bay hoặc còn dưới 3 giờ

    // Giữ ghế và đơn
    ST_SEAT_UNAVAILABLE = 220,       // ghế được chọn đã có người giữ hoặc đã bán
    ST_NOT_ENOUGH_SEATS = 221,       // không đủ ghế trống ở hạng đã chọn
    ST_TOO_MANY_PENDING = 222,       // đã có 2 đơn đang chờ thanh toán
    ST_ORDER_NOT_FOUND = 223,        // không có đơn, hoặc đơn của người khác
    ST_ORDER_EXPIRED = 224,          // đơn đã hết hạn giữ ghế
    ST_ORDER_STATE_INVALID = 225,    // thao tác không hợp với trạng thái đơn (ví dụ thanh toán đơn đã PAID)

    // Vé
    ST_TICKET_NOT_FOUND = 240,       // không có vé, hoặc vé của người khác
    ST_CANCEL_NOT_ALLOWED = 241,     // hết hạn hủy hoặc hạng vé không được hủy
    ST_CHANGE_NOT_ALLOWED = 242,     // hết hạn đổi
    ST_CHANGE_ROUTE_MISMATCH = 243,  // chuyến mới khác tuyến
    ST_CHANGE_CLASS_DOWNGRADE = 244, // hạng mới thấp hơn hạng cũ
    ST_TICKET_STATE_INVALID = 245,   // vé không ở trạng thái ISSUED

    // 3xx: lỗi yêu cầu
    ST_BAD_SYNTAX = 300,             // sai cú pháp ABNF, % sai, request id sai
    ST_UNKNOWN_COMMAND = 301,        // lệnh không tồn tại
    ST_WRONG_FIELD_COUNT = 302,      // sai số trường của lệnh
    ST_LINE_TOO_LONG = 303,          // dòng quá 4096 byte
    ST_NEED_HELLO = 304,             // chưa HELLO, hoặc phiên bản giao thức không hỗ trợ
    ST_NOT_AUTHENTICATED = 305,      // lệnh cần đăng nhập
    ST_FORBIDDEN = 306,              // cần quyền quản trị
    ST_ALREADY_AUTHENTICATED = 307,  // đã đăng nhập rồi

    // 9xx: lỗi hệ thống
    ST_INTERNAL = 900,               // lỗi không lường trước (chi tiết chỉ ghi vào log server)
    ST_DB_BUSY = 901,                // SQLite bận quá busy_timeout
    ST_GATEWAY = 902,                // không gọi được VNPAY hoặc SMTP
    ST_SERVER_FULL = 903,            // đủ số client tối đa; server gửi mã này rồi đóng kết nối

    // Lỗi nội bộ, không bao giờ gửi cho client (handler đổi thành 900)
    ST_NO_MEMORY = 1000,
    ST_IO = 1001,                    // recv/send/file lỗi
    ST_TRUNCATED = 1002,             // chuỗi không vừa buffer
    ST_NOT_FOUND = 1003              // không có dòng trong database; service đổi thành 2xx phù hợp
} status_t;

// Mô tả tiếng Việt, dùng làm trường text của phản hồi
const char *status_text(status_t status);

#endif // COMMON_STATUS_H
