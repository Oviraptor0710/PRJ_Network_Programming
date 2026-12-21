// include guard
#ifndef SERVER_DISPATCH_H
#define SERVER_DISPATCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "size_limits.h"

// Trạng thái phiên (docs/protocol.md mục 5.1). Thứ tự enum có nghĩa: trạng thái sau "cao hơn" trạng thái trước.
typedef enum {
    STATE_CONNECTED,       // mới kết nối, chưa HELLO
    STATE_READY,           // đã HELLO
    STATE_AUTHENTICATED    // đã LOGIN
} session_state_t;

// Trạng thái của một client; sống trong stack của luồng handle_client.
typedef struct {
    int socket;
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
// extra_count tối đa 16 (TICKET trả 15 trường sau mã 100|OK).
void send_response(client_t *client, const request_t *request, int code, const char *text,
                   const char *const extra[], size_t extra_count);

// Chọn hàm xử lý theo tên lệnh (chuỗi if / else if). fields đã qua codec_split:
// fields[0] là tên lệnh, fields[1] là request id. Hàm tạo request_t từ hai trường này.
void dispatch_command(client_t *client, char *fields[], size_t field_count);

#endif
