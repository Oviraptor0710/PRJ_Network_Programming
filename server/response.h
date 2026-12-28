// include guard
#ifndef SERVER_RESPONSE_H
#define SERVER_RESPONSE_H

// Phần dùng chung của tầng giao thức: trạng thái kết nối, gửi phản hồi và đọc giá trị từ trường.
// Chỉ client.c, dispatch.c và các file *_handler.c được #include file này; tầng nghiệp vụ và repo thì không.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "conn.h"
#include "size_limits.h"
#include "status.h"

// Trạng thái phiên (docs/protocol.md mục 5.1). Thứ tự enum có nghĩa: trạng thái sau "cao hơn" trạng thái trước.
typedef enum {
    STATE_CONNECTED,       // mới kết nối, chưa HELLO
    STATE_READY,           // đã HELLO
    STATE_AUTHENTICATED    // đã LOGIN
} session_state_t;

// Trạng thái của một client; sống trong stack của luồng handle_client.
typedef struct {
    conn_t conn;         // socket và khóa gửi; mọi phản hồi gửi bằng conn_send
    session_state_t state;
    int64_t user_id;     // người dùng của kết nối; chỉ có nghĩa khi state == STATE_AUTHENTICATED
    bool is_admin;       // tài khoản quản trị; chỉ có nghĩa khi state == STATE_AUTHENTICATED
    bool should_close;   // đặt true khi QUIT hoặc gửi lỗi: vòng nhận dừng và đóng kết nối
    char peer[PEER_ADDRESS_SIZE];      // "ip:cổng" của client, dùng cho log
} client_t;

// Yêu cầu đang được xử lý. Mọi handler nhận một request_t và truyền nó cho send_response,
// nên phản hồi luôn biết nó trả lời yêu cầu nào: request id để client khớp phản hồi,
// tên lệnh để log che đúng trường (phản hồi RES không mang tên lệnh).
// Con trỏ trỏ vào dòng đang xử lý, chỉ dùng được cho đến khi handler trả về;
// muốn giữ lâu hơn (ví dụ gửi phản hồi từ luồng khác) thì phải chép ra.
typedef struct {
    const char *id;        // request id; "0" nếu chưa đọc được (protocol.md mục 4)
    const char *command;   // tên lệnh đã giải mã %XX; có thể rỗng nếu dòng không đọc được
} request_t;

// Gửi RES|<request->id>|<code>|<text>|<extra...>. Gửi lỗi thì đặt should_close.
// extra_count tối đa 16 (TICKET_DETAIL trả 15 trường sau mã 100|OK).
void send_response(client_t *client, const request_t *request, int code, const char *text,
                   const char *const extra[], size_t extra_count);

// Phản hồi lỗi không có trường thêm.
void send_error(client_t *client, const request_t *request, status_t code, const char *text);

// Trả false (và đã gửi lỗi) nếu trạng thái hiện tại nằm ngoài [min_state, max_state].
// Mã lỗi chọn theo trạng thái hiện tại, đúng bảng ở protocol.md mục 5.1:
// CONNECTED -> 304, READY -> 305, AUTHENTICATED -> 307.
bool check_state(client_t *client, const request_t *request, session_state_t min_state, session_state_t max_state);

// Trả false (và đã gửi lỗi) nếu số trường khác expected_count.
bool check_field_count(client_t *client, const request_t *request, size_t field_count, size_t expected_count);

// ---------- Phản hồi nhiều dòng (mã 101) ----------

// Gom dòng RES và các dòng ROW vào một buffer rồi gửi bằng một lần conn_send,
// để tin đẩy PUSH không chen vào giữa (protocol.md mục 6.1).
typedef struct {
    client_t *client;
    const request_t *request;
    char *data;
    size_t length;
    size_t capacity;
    bool failed;       // hết bộ nhớ hoặc không ghép được dòng
} list_reply_t;

// Bắt đầu một phản hồi rỗng.
void list_reply_init(list_reply_t *reply, client_t *client, const request_t *request);

// Thêm một dòng (các trường đã đủ, kể cả "RES" hay "ROW" ở đầu) và ghi log dòng đó.
void list_reply_add(list_reply_t *reply, const char *const parts[], size_t part_count);

// Gửi cả phản hồi; lỗi ghép dòng hoặc hết bộ nhớ thì gửi 900 thay thế. Luôn giải phóng buffer.
void list_reply_send(list_reply_t *reply);

// ---------- Giá trị của trường ----------

// Số nguyên dương trong [min, max]; chỉ chữ số, không dấu, không khoảng trắng.
bool parse_int_in_range(const char *text, long long min, long long max, long long *value);

// Đúng `length` chữ in hoa hoặc chữ số, ví dụ "HAN" (length 3), "VN" (length 2)
bool is_code_of_length(const char *text, size_t length);

// "ECONOMY" hoặc "BUSINESS"
bool is_seat_class(const char *text);

// Mã lỗi gửi cho client: lỗi nghiệp vụ (2xx) và database bận giữ nguyên, lỗi khác thành 900 (không lộ chi tiết)
status_t client_visible_status(status_t status);

// Ghi số nguyên dạng thập phân, dùng để điền trường của phản hồi.
void int64_to_text(int64_t value, char *out, size_t out_size);

#endif
