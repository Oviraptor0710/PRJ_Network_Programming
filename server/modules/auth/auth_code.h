// include guard
#ifndef SERVER_MODULES_AUTH_AUTH_CODE_H
#define SERVER_MODULES_AUTH_AUTH_CODE_H

// Mã 6 chữ số gửi qua email (docs/business-rules.md mục 1): sinh, ghi nhớ và so khớp. Không gửi thư, không đọc database.
// Mã chỉ nằm trong bộ nhớ như phiên đăng nhập: khởi động lại server thì phải xin mã mới.
// Chỉ các file .c của module auth được #include. Mọi email truyền vào đã đổi sang chữ thường.

#include <stdbool.h>
#include "size_limits.h"
#include "status.h"

#define EMAIL_CODE_TTL_SECONDS (10 * 60)

// Mã xin cho việc này không dùng được cho việc kia
typedef enum {
    CODE_FOR_RESET_PASSWORD,
    CODE_FOR_VERIFY_EMAIL,
    CODE_PURPOSE_COUNT
} code_purpose_t;

// Sinh và ghi nhớ mã mới, thay mã cũ của email. *is_too_soon = true: vừa gửi mã chưa đầy 60 giây, không có mã mới.
// Lỗi: STATUS_INTERNAL_ERROR.
status_t auth_code_create(code_purpose_t purpose, const char *email, char code[EMAIL_CODE_SIZE], bool *is_too_soon);

// Mã đúng, còn hạn và chưa nhập sai 5 lần? Sai thì tính một lần nhập sai. Mã đúng vẫn dùng lại được đến khi auth_code_forget.
bool auth_code_matches(code_purpose_t purpose, const char *email, const char *code);

// Hủy mã sau khi dùng xong, hoặc khi thư không gửi được để cho xin lại ngay.
void auth_code_forget(code_purpose_t purpose, const char *email);

#endif
