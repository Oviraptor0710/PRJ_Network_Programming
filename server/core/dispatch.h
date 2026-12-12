// include guard
#ifndef SERVER_DISPATCH_H
#define SERVER_DISPATCH_H

#include <stdbool.h>
#include <stddef.h>

// Trạng thái phiên (docs/protocol.md mục 5.1). AUTHENTICATED sẽ thêm khi làm auth.
typedef enum {
    STATE_CONNECTED,   // mới kết nối, chưa HELLO
    STATE_READY        // đã HELLO
} session_state_t;

// Trạng thái của một client; sống trong stack của luồng handle_client.
typedef struct {
    int socket;
    session_state_t state;
    bool should_close;   // đặt true khi QUIT hoặc gửi lỗi: vòng nhận dừng và đóng kết nối
} client_t;

// Gửi RES|<request_id>|<code>|<text>|<extra...>. Gửi lỗi thì đặt should_close.
// extra_count tối đa 4.
void send_response(client_t *client, const char *request_id, int code, const char *text,
                   const char *const extra[], size_t extra_count);

// Chọn hàm xử lý theo tên lệnh (chuỗi if / else if). fields đã qua codec_split:
// fields[0] là tên lệnh, fields[1] là request id.
void dispatch_command(client_t *client, char *fields[], size_t field_count);

#endif
