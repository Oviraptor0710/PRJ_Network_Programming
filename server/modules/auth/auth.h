// include guard
#ifndef SERVER_MODULES_AUTH_AUTH_H
#define SERVER_MODULES_AUTH_AUTH_H

#include <stdbool.h>
#include <stdint.h>
#include "status.h"

// Tạo tài khoản mới (không tự đăng nhập). phone có thể là chuỗi rỗng.
// Lỗi: STATUS_INVALID_VALUE, STATUS_WEAK_PASSWORD, STATUS_USERNAME_TAKEN, STATUS_EMAIL_TAKEN,
// STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t auth_register(const char *username, const char *email, const char *password,
                       const char *phone, int64_t *user_id);

#endif
