// include guard
#ifndef SERVER_MODULES_AUTH_AUTH_HANDLER_H
#define SERVER_MODULES_AUTH_AUTH_HANDLER_H

// Tầng giao thức của module auth: đọc trường, gọi nghiệp vụ (auth.h) và gửi phản hồi.
// Chỉ dispatch.c gọi các hàm handle; fields[0] là tên lệnh, fields[1] là request id.

#include <stddef.h>
#include "response.h"

// VERIFY_EMAIL|<id>|<email>
void auth_handle_verify_email(client_t *client, const request_t *request, char *fields[], size_t field_count);

// REGISTER|<id>|<username>|<email>|<password>|[phone]|<mã xác thực email>
void auth_handle_register(client_t *client, const request_t *request, char *fields[], size_t field_count);

// LOGIN|<id>|<username>|<password>
void auth_handle_login(client_t *client, const request_t *request, char *fields[], size_t field_count);

// RESUME|<id>|<token>
void auth_handle_resume(client_t *client, const request_t *request, char *fields[], size_t field_count);

// FORGOT_PASSWORD|<id>|<email>
void auth_handle_forgot_password(client_t *client, const request_t *request, char *fields[], size_t field_count);

// RESET_PASSWORD|<id>|<email>|<code>|<new password>
void auth_handle_reset_password(client_t *client, const request_t *request, char *fields[], size_t field_count);

// LOGOUT|<id>
void auth_handle_logout(client_t *client, const request_t *request, size_t field_count);

// PROFILE|<id>
void auth_handle_profile(client_t *client, const request_t *request, size_t field_count);

// UPDATE_PROFILE|<id>|<email>|[phone]|[danh xưng]|[họ tên]|[ngày sinh]|[số giấy tờ]|[mã xác thực email mới]
void auth_handle_update_profile(client_t *client, const request_t *request, char *fields[], size_t field_count);

// CHANGE_PASSWORD|<id>|<mật khẩu cũ>|<mật khẩu mới>
void auth_handle_change_password(client_t *client, const request_t *request, char *fields[], size_t field_count);

#endif
