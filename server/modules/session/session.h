// include guard
#ifndef SERVER_MODULES_SESSION_SESSION_H
#define SERVER_MODULES_SESSION_SESSION_H

// Bảng phiên đăng nhập (docs/protocol.md mục 5.2): người dùng nào đang ở kết nối nào, token để RESUME, và gửi dòng
// tới người đang online. Chỉ nằm trong bộ nhớ, không có bảng trong database; khởi động lại server thì mất hết phiên.
// Module này không biết mật khẩu hay hồ sơ: auth kiểm tra người dùng xong mới gọi session_open.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "conn.h"
#include "size_limits.h"
#include "status.h"

// Người dùng của một phiên; cũng là dữ liệu trả cho client khi LOGIN và RESUME
typedef struct {
    int64_t user_id;
    char username[USERNAME_SIZE];
    bool is_admin;
    char email[EMAIL_SIZE];
    char phone[PHONE_NUMBER_SIZE];   // rỗng nếu tài khoản không có số điện thoại
    char token[TOKEN_HEX_SIZE];   // 32 ký tự hex, dùng cho RESUME
} session_user_t;

// Mở phiên cho người dùng đã được xác thực trên kết nối `conn`; sinh token ghi vào user->token.
// Nếu tài khoản đang có phiên ở kết nối khác thì kết nối cũ nhận PUSH|SESSION|KICKED và bị ngắt.
// Lỗi: STATUS_INTERNAL_ERROR (không sinh được token, hoặc bảng phiên đầy).
status_t session_open(session_user_t *user, conn_t *conn);

// Đăng nhập lại bằng token của lần LOGIN/RESUME trước. Thành công thì phiên chuyển sang `conn`,
// kết nối cũ (nếu còn) nhận PUSH|SESSION|KICKED, token cũ hết hiệu lực và user->token là token mới.
// Lỗi: STATUS_SESSION_INVALID (token sai, hết hạn sau 24 giờ, đã LOGOUT, hoặc server đã khởi động lại).
status_t session_resume(const char *token, conn_t *conn, session_user_t *user);

// Kết thúc phiên của `conn` (LOGOUT). Không làm gì nếu phiên đã bị kết nối khác chiếm.
// PHẢI gọi trước conn_destroy và trước khi đóng socket, vì luồng khác có thể gửi vào hoặc ngắt kết nối này bất cứ lúc nào.
void session_close(int64_t user_id, const conn_t *conn);

// Gọi khi kết nối rớt mà chưa LOGOUT: giữ lại phiên (chờ RESUME) nhưng gỡ nó khỏi `conn`.
// Cũng PHẢI gọi trước conn_destroy và trước khi đóng socket. Không làm gì nếu phiên đã bị kết nối khác chiếm.
void session_detach(int64_t user_id, const conn_t *conn);

// Hủy mọi phiên của user_id, cả phiên chờ RESUME. Kết nối đang mở nhận PUSH|SESSION|KICKED|<reason> rồi bị ngắt.
// reason không được chứa ký tự phải thoát (docs/protocol.md mục 3).
void session_kick_user(int64_t user_id, const char *reason);

// Cập nhật email và phone trong phiên đang mở để RESUME trả giá trị mới.
void session_update_contact(int64_t user_id, const char *email, const char *phone);

// Gửi một dòng giao thức (đã có LF cuối) tới kết nối đang đăng nhập của user_id, dùng cho tin PUSH.
// Không chờ client chậm (xem conn_try_send): không gửi được thì bỏ tin (tin vẫn nằm trong bảng notifications). Trả true nếu đã gửi đủ;
// false nếu người dùng không online hoặc không gửi được.
bool session_send_line(int64_t user_id, const char *line, size_t length);

#endif
