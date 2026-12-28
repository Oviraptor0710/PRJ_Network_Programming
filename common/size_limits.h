// include guard
#ifndef COMMON_SIZE_LIMITS_H
#define COMMON_SIZE_LIMITS_H

// Mọi kích thước đã tính '\0'. Tên kết thúc bằng _SIZE để phân biệt
// với độ dài tối đa của dữ liệu (_LEN).

// Giao thức (docs/protocol.md mục 4)
#define MAX_LINE_SIZE 4096         // một dòng giao thức
#define MAX_FIELD_COUNT 64              // số trường tối đa trên một dòng
#define RECV_BUFFER_SIZE 8192      // gấp đôi một dòng, chứa phần dư khi một lần recv nhận nhiều dòng
#define COMMAND_NAME_SIZE 18       // tên lệnh/loại tin đẩy tối đa 17 byte (dài nhất hiện có: SET_FLIGHT_STATUS, 17)
#define REQUEST_ID_SIZE 11         // request id 1..2147483647, tối đa 10 chữ số
#define RESPONSE_CODE_SIZE 4       // mã phản hồi 3 chữ số
#define PEER_ADDRESS_SIZE 48       // "255.255.255.255:65535" là 21 byte; dư cho IPv6 sau này

// Tài khoản
#define USERNAME_SIZE 33           // tối đa 32 byte
#define MIN_USERNAME_LEN 4         // khớp CHECK (length(username) BETWEEN 4 AND 32) trong db/schema.sql
#define MIN_PASSWORD_LEN 8         // docs/business-rules.md
#define EMAIL_SIZE 255             // email dài nhất 254 byte theo RFC 5321
#define PASSWORD_SIZE 129          // tối đa 128 byte, chặn mật khẩu khổng lồ
#define EMAIL_CODE_SIZE 7          // mã gửi qua email (xác thực, đặt lại mật khẩu) gồm 6 chữ số
#define FULL_NAME_SIZE 151         // 150 byte, khoảng 50 chữ tiếng Việt có dấu
#define TITLE_SIZE 4               // danh xưng: "MR" hoặc "MS"
#define DATE_SIZE 11               // ngày dạng "YYYY-MM-DD"
#define IDENTITY_NUMBER_SIZE 21          // CCCD 12 số, hộ chiếu tối đa khoảng 9-20 ký tự
#define MIN_CONTACT_PHONE_DIGITS 8  // số liên hệ khi đặt vé; số Việt Nam có 10 chữ số, số nước ngoài có thể ngắn hơn
#define PHONE_NUMBER_SIZE 21              // E.164 tối đa 15 chữ số, dư cho dấu '+'

// Chuyến bay, đơn và vé
#define AIRPORT_CODE_SIZE 4        // mã sân bay 3 ký tự
#define AIRLINE_CODE_SIZE 3        // mã hãng bay 2 ký tự
#define FLIGHT_NUMBER_SIZE 9           // ví dụ VN1234
#define SEAT_NUMBER_SIZE 5             // ví dụ 12A
#define BOOKING_CODE_SIZE 7        // mã đặt chỗ 6 ký tự
#define TICKET_NUMBER_SIZE 14          // số vé 13 chữ số
#define AIRLINE_NAME_SIZE 41           // tên hãng tối đa 40 byte
#define SEAT_CLASS_SIZE 9              // "ECONOMY", "BUSINESS"
#define FLIGHT_STATUS_SIZE 12          // dài nhất: "RESCHEDULED"
#define TRIP_TYPE_SIZE 11              // "ROUND_TRIP"
#define ORDER_STATUS_SIZE 16           // dài nhất: "PENDING_PAYMENT"
#define ORDER_KIND_SIZE 8              // "BOOKING", "CHANGE"
#define TICKET_STATUS_SIZE 17          // dài nhất: "CANCEL_REQUESTED"
#define NOTIFICATION_KIND_SIZE 8       // dài nhất: "ACCOUNT", "REFUND"
#define NOTIFICATION_MESSAGE_SIZE 512  // nội dung thông báo, tối đa 511 byte
#define FLIGHT_REASON_SIZE 256         // lý do đổi chuyến của quản trị viên, tối đa 255 byte
#define MAX_PASSENGERS 9               // số khách tối đa một lần đặt (docs/protocol.md mục 7.3)
#define MAX_ROW_COUNT 200              // số dòng ROW tối đa trong một phản hồi (docs/protocol.md mục 4)

// Phiên, thanh toán và phản hồi
#define TOKEN_HEX_SIZE 33          // 128 bit = 32 ký tự hex
#define PAYMENT_URL_SIZE 2048      // link VNPAY thường 600-1000 byte
#define STATUS_TEXT_SIZE 256       // trường text trong phản hồi

#define MAX_CLIENTS 2000

#endif
