// include guard
#ifndef SERVER_MODULES_AUTH_AUTH_H
#define SERVER_MODULES_AUTH_AUTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "conn.h"
#include "session.h"
#include "size_limits.h"
#include "status.h"

// Hồ sơ tài khoản đầy đủ (PROFILE, docs/protocol.md mục 7.1). Các trường không bắt buộc là chuỗi rỗng nếu chưa khai.
typedef struct {
    int64_t user_id;
    char username[USERNAME_SIZE];
    char email[EMAIL_SIZE];
    char phone[PHONE_NUMBER_SIZE];
    char title[TITLE_SIZE];                 // "", "MR" hoặc "MS"
    char full_name[FULL_NAME_SIZE];
    char birth_date[DATE_SIZE];             // "" hoặc "YYYY-MM-DD"
    char identity_number[IDENTITY_NUMBER_SIZE];
} auth_profile_t;

// Dữ liệu cập nhật hồ sơ (UPDATE_PROFILE). Các con trỏ do người gọi sở hữu; trường không bắt buộc là "".
typedef struct {
    const char *email;                      // bắt buộc
    const char *phone;                      // không bắt buộc
    const char *title;                      // "", "MR" hoặc "MS"
    const char *full_name;                  // không bắt buộc
    const char *birth_date;                 // "" hoặc "YYYY-MM-DD"
    const char *identity_number;            // không bắt buộc
    const char *email_code;                 // mã xác thực email mới; "" khi giữ nguyên email
} auth_profile_update_t;

// Email có dạng gọn hợp lệ: một '@', có dấu '.' sau '@', không khoảng trắng, dưới EMAIL_SIZE byte.
// Công khai để module khác (booking) kiểm email liên hệ cùng một quy tắc.
bool auth_is_valid_email(const char *email);

// Rỗng, hoặc chữ số có thể bắt đầu bằng '+', dưới PHONE_NUMBER_SIZE byte. Công khai vì cùng lý do.
bool auth_is_valid_phone(const char *phone);

// Gửi mã xác thực 6 chữ số tới một email chưa có tài khoản, để đăng ký hoặc đổi email trong hồ sơ. Mã sống 10 phút.
// Vừa xin mã chưa đầy 60 giây thì vẫn trả STATUS_OK mà không gửi thêm; mã trước vẫn dùng được.
// Lỗi: STATUS_INVALID_VALUE, STATUS_EMAIL_TAKEN, STATUS_GATEWAY_UNAVAILABLE (chưa cấu hình SMTP), STATUS_DATABASE_BUSY,
// STATUS_INTERNAL_ERROR.
status_t auth_request_email_verification(const char *email);

// Tạo tài khoản mới (không tự đăng nhập). phone có thể là chuỗi rỗng. code: mã từ auth_request_email_verification.
// Lỗi: STATUS_EMAIL_CODE_INVALID (mã sai, hết hạn, đã sai 5 lần, hoặc chưa xin mã cho email này), STATUS_INVALID_VALUE, STATUS_WEAK_PASSWORD, STATUS_USERNAME_TAKEN, STATUS_EMAIL_TAKEN,
// STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t auth_register(const char *username, const char *email, const char *password,
                       const char *phone, const char *code, int64_t *user_id);

// Kiểm tra mật khẩu rồi mở phiên của người dùng này trên kết nối `conn` (session_open).
// Nếu tài khoản đang đăng nhập ở kết nối khác thì kết nối cũ nhận PUSH|SESSION|KICKED và bị ngắt.
// Lỗi: STATUS_BAD_CREDENTIALS (sai tên hoặc mật khẩu, không nói rõ cái nào), STATUS_INVALID_VALUE, ...
status_t auth_login(const char *username, const char *password, conn_t *conn, session_user_t *user);

// Gửi mã đặt lại mật khẩu 6 chữ số tới email của tài khoản (qua hàng đợi của mailer). Mã sống 10 phút, chỉ giữ trong bộ nhớ.
// Email không có tài khoản, hoặc vừa xin mã chưa đầy 60 giây, vẫn trả STATUS_OK mà không gửi gì, để người ngoài
// không dò được email nào đã đăng ký.
// Lỗi: STATUS_INVALID_VALUE, STATUS_GATEWAY_UNAVAILABLE (chưa cấu hình SMTP), STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t auth_request_password_reset(const char *email);

// Đổi mật khẩu bằng mã đã gửi qua email. Thành công thì mã hết hiệu lực và phiên đang mở của tài khoản bị ngắt.
// Lỗi: STATUS_EMAIL_CODE_INVALID (mã sai, hết hạn, đã sai 5 lần, hoặc email không có tài khoản: không nói rõ),
// STATUS_INVALID_VALUE, STATUS_WEAK_PASSWORD, STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t auth_reset_password(const char *email, const char *code, const char *new_password);

// Đọc hồ sơ tài khoản hiện tại của user_id.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t auth_get_profile(int64_t user_id, auth_profile_t *profile);

// Cập nhật hồ sơ tài khoản của user_id (username không đổi). Cập nhật luôn email/phone trong phiên đang mở để RESUME
// trả giá trị mới. Không thay đổi thông tin trên các đặt chỗ hoặc vé đã tạo.
// Email khác email hiện tại thì phải kèm update->email_code, không thì STATUS_EMAIL_CODE_INVALID.
// Lỗi khác: STATUS_INVALID_VALUE, STATUS_EMAIL_TAKEN, STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t auth_update_profile(int64_t user_id, const auth_profile_update_t *update);

// Đổi mật khẩu khi đang đăng nhập. Không ngắt phiên hiện tại; hủy mã đặt lại mật khẩu cũ (nếu có).
// Lỗi: STATUS_BAD_CREDENTIALS (sai mật khẩu cũ), STATUS_WEAK_PASSWORD, STATUS_INVALID_VALUE,
// STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t auth_change_password(int64_t user_id, const char *old_password, const char *new_password);

#endif
