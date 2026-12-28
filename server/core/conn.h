// include guard
#ifndef SERVER_CORE_CONN_H
#define SERVER_CORE_CONN_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>

// Kết nối của một client, phần liên quan đến gửi. Hai loại luồng cùng gửi vào một socket: luồng của client (RES, ROW)
// và luồng khác đẩy tin PUSH (luồng HTTP, luồng nền, luồng của quản trị viên). send_mutex giữ cho mỗi bản tin được gửi
// trọn vẹn (docs/protocol.md mục 6.1).
//
// conn_t nằm trong stack của handle_client. Bảng phiên (session.c) giữ con trỏ tới nó và chỉ dùng khi đang giữ sessions_lock;
// vì vậy PHẢI gọi session_detach hoặc session_close trước conn_destroy.
// Thứ tự khóa: sessions_lock -> send_mutex, không bao giờ ngược lại.
typedef struct {
    int socket;
    pthread_mutex_t send_mutex;   // giữ trong suốt thời gian gửi một bản tin (hoặc một phản hồi nhiều dòng)
} conn_t;

// Không mở hay đóng socket: người gọi sở hữu socket.
void conn_init(conn_t *conn, int socket);
void conn_destroy(conn_t *conn);

// Gửi đủ `size` byte, chờ nếu client đọc chậm. Chỉ luồng của chính client đó được gọi.
// Trả 0 nếu xong, -1 nếu socket lỗi.
int conn_send(conn_t *conn, const char *data, size_t size);

// Gửi một dòng từ luồng khác, không chờ client chậm: khóa bận quá CONN_PUSH_WAIT_MS hoặc bộ đệm socket đầy thì bỏ tin.
// Nếu chỉ gửi được một phần thì ngắt kết nối, vì phần còn thiếu làm hỏng các dòng sau; client sẽ tự kết nối lại.
// Trả true nếu đã gửi đủ.
bool conn_try_send(conn_t *conn, const char *line, size_t length);

#endif
