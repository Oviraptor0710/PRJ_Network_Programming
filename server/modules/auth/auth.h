// include guard
#ifndef SERVER_MODULES_AUTH_AUTH_H
#define SERVER_MODULES_AUTH_AUTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "size_limits.h"
#include "status.h"

// Người dùng vừa đăng nhập thành công
typedef struct {
    int64_t user_id;
    char username[USERNAME_SIZE];
    bool is_admin;
    char token[TOKEN_HEX_SIZE];   // 32 ký tự hex, dùng cho RESUME
} auth_user_t;

// Email có dạng gọn hợp lệ: một '@', có dấu '.' sau '@', không khoảng trắng, dưới EMAIL_SIZE byte.
// Công khai để module khác (booking) kiểm email liên hệ cùng một quy tắc.
bool auth_is_valid_email(const char *email);

// Tạo tài khoản mới (không tự đăng nhập). phone có thể là chuỗi rỗng.
// Lỗi: STATUS_INVALID_VALUE, STATUS_WEAK_PASSWORD, STATUS_USERNAME_TAKEN, STATUS_EMAIL_TAKEN,
// STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t auth_register(const char *username, const char *email, const char *password,
                       const char *phone, int64_t *user_id);

// Kiểm tra mật khẩu rồi ghi nhận kết nối `socket` là phiên của người dùng này.
// Nếu tài khoản đang đăng nhập ở kết nối khác thì kết nối cũ nhận PUSH|SESSION|KICKED và bị ngắt.
// Lỗi: STATUS_BAD_CREDENTIALS (sai tên hoặc mật khẩu, không nói rõ cái nào), STATUS_INVALID_VALUE, ...
status_t auth_login(const char *username, const char *password, int socket, auth_user_t *user);

// Kết thúc phiên của `socket`. Không làm gì nếu phiên đã bị kết nối khác chiếm.
// PHẢI gọi trước khi đóng socket, vì auth_login có thể ngắt socket này bất cứ lúc nào.
void auth_logout(int64_t user_id, int socket);

// Đăng nhập lại bằng token của lần LOGIN/RESUME trước. Thành công thì phiên chuyển sang `socket`,
// kết nối cũ (nếu còn) nhận PUSH|SESSION|KICKED, token cũ hết hiệu lực và user->token là token mới.
// Lỗi: STATUS_SESSION_INVALID (token sai, hết hạn sau 24 giờ, đã LOGOUT, hoặc server đã khởi động lại).
status_t auth_resume(const char *token, int socket, auth_user_t *user);

// Gọi khi kết nối rớt mà chưa LOGOUT: giữ lại phiên (chờ RESUME) nhưng gỡ nó khỏi `socket`.
// Cũng PHẢI gọi trước khi đóng socket. Không làm gì nếu phiên đã bị kết nối khác chiếm.
void auth_detach(int64_t user_id, int socket);

// Gửi một dòng giao thức (đã có LF cuối) tới kết nối đang đăng nhập của user_id, dùng cho tin PUSH.
// Không chặn: socket đầy thì bỏ tin (tin vẫn nằm trong bảng notifications). Trả true nếu đã gửi đủ;
// false nếu người dùng không online hoặc không gửi được.
bool auth_send_line(int64_t user_id, const char *line, size_t length);

#endif
