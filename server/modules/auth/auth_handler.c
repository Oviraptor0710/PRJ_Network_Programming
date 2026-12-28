#include <stdio.h>
#include "auth_handler.h"
#include "auth.h"
#include "session.h"

// Số trường mong đợi, tính cả tên lệnh và request id (docs/protocol.md)
enum {
    VERIFY_EMAIL_EXPECTED_FIELD_COUNT = 3,   // VERIFY_EMAIL, id, email
    REGISTER_EXPECTED_FIELD_COUNT = 7,   // REGISTER, id, username, email, password, phone, code
    LOGIN_EXPECTED_FIELD_COUNT    = 4,   // LOGIN, id, username, password
    RESUME_EXPECTED_FIELD_COUNT   = 3,   // RESUME, id, token
    LOGOUT_EXPECTED_FIELD_COUNT   = 2,   // LOGOUT, id
    PROFILE_EXPECTED_FIELD_COUNT  = 2,   // PROFILE, id
    UPDATE_PROFILE_EXPECTED_FIELD_COUNT  = 9,   // UPDATE_PROFILE, id, email, phone, title, full_name, birth_date, id_number, code
    CHANGE_PASSWORD_EXPECTED_FIELD_COUNT = 4,   // CHANGE_PASSWORD, id, old_password, new_password
    FORGOT_PASSWORD_EXPECTED_FIELD_COUNT = 3,   // FORGOT_PASSWORD, id, email
    RESET_PASSWORD_EXPECTED_FIELD_COUNT  = 5    // RESET_PASSWORD, id, email, code, new password
};

// Chữ tiếng Việt cho mã lỗi của auth
static const char *account_error_text(status_t status) {
    switch (status) {
        case STATUS_INVALID_VALUE: return "Giá trị sai định dạng";
        case STATUS_USERNAME_TAKEN: return "Tên đăng nhập đã có";
        case STATUS_EMAIL_TAKEN: return "Email đã có";
        case STATUS_BAD_CREDENTIALS: return "Sai tên đăng nhập hoặc mật khẩu";
        case STATUS_WEAK_PASSWORD: return "Mật khẩu phải có ít nhất 8 ký tự";
        case STATUS_SESSION_INVALID: return "Phiên không hợp lệ hoặc đã hết hạn";
        case STATUS_EMAIL_CODE_INVALID: return "Mã trong email sai hoặc đã hết hạn";
        case STATUS_GATEWAY_UNAVAILABLE: return "Server chưa cấu hình gửi email";
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        default: return "Lỗi hệ thống";
    }
}

// VERIFY_EMAIL|<id>|<email>: trước khi đăng nhập (đăng ký) và sau khi đăng nhập (đổi email)
void auth_handle_verify_email(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, VERIFY_EMAIL_EXPECTED_FIELD_COUNT)) return;

    status_t status = auth_request_email_verification(fields[2]);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), account_error_text(status));
        return;
    }
    send_response(client, request, REPLY_OK, "Mã xác thực được gửi tới email, mỗi phút chỉ gửi một mã", NULL, 0);
}

// REGISTER|<id>|<username>|<email>|<password>|[phone]|<mã xác thực email>
void auth_handle_register(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_READY)) return;
    if (!check_field_count(client, request, field_count, REGISTER_EXPECTED_FIELD_COUNT)) return;

    int64_t user_id;
    status_t status = auth_register(fields[2], fields[3], fields[4], fields[5], fields[6], &user_id);
    if (status != STATUS_OK) {
        // Lỗi nội bộ (OpenSSL, SQLite) không lộ chi tiết: gửi 900
        send_error(client, request, status < 300 || status == STATUS_DATABASE_BUSY ? status : STATUS_INTERNAL_ERROR,
                   account_error_text(status));
        return;
    }
    char user_id_text[24];
    snprintf(user_id_text, sizeof(user_id_text), "%lld", (long long)user_id);
    const char *extra[] = { user_id_text };
    send_response(client, request, REPLY_OK, "OK", extra, 1);
}

// LOGIN|<id>|<username>|<password>
void auth_handle_login(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_READY)) return;
    if (!check_field_count(client, request, field_count, LOGIN_EXPECTED_FIELD_COUNT)) return;

    session_user_t user;
    status_t status = auth_login(fields[2], fields[3], &client->conn, &user);
    if (status != STATUS_OK) {
        send_error(client, request, status < 300 || status == STATUS_DATABASE_BUSY ? status : STATUS_INTERNAL_ERROR,
                   account_error_text(status));
        return;
    }
    client->state = STATE_AUTHENTICATED;
    client->user_id = user.user_id;
    client->is_admin = user.is_admin;

    char user_id_text[24];
    snprintf(user_id_text, sizeof(user_id_text), "%lld", (long long)user.user_id);
    const char *extra[] = { user_id_text, user.username, user.is_admin ? "1" : "0", user.token, user.email, user.phone };
    send_response(client, request, REPLY_OK, "OK", extra, 6);
}

// RESUME|<id>|<token>
void auth_handle_resume(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_READY)) return;
    if (!check_field_count(client, request, field_count, RESUME_EXPECTED_FIELD_COUNT)) return;

    session_user_t user;
    status_t status = session_resume(fields[2], &client->conn, &user);
    if (status != STATUS_OK) {
        send_error(client, request, status < 300 || status == STATUS_DATABASE_BUSY ? status : STATUS_INTERNAL_ERROR,
                   account_error_text(status));
        return;
    }
    client->state = STATE_AUTHENTICATED;
    client->user_id = user.user_id;
    client->is_admin = user.is_admin;

    char user_id_text[24];
    snprintf(user_id_text, sizeof(user_id_text), "%lld", (long long)user.user_id);
    const char *extra[] = { user_id_text, user.username, user.is_admin ? "1" : "0", user.token, user.email, user.phone };
    send_response(client, request, REPLY_OK, "OK", extra, 6);
}

// FORGOT_PASSWORD|<id>|<email>
void auth_handle_forgot_password(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_READY)) return;
    if (!check_field_count(client, request, field_count, FORGOT_PASSWORD_EXPECTED_FIELD_COUNT)) return;

    status_t status = auth_request_password_reset(fields[2]);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), account_error_text(status));
        return;
    }
    send_response(client, request, REPLY_OK, "Nếu email đã đăng ký, mã đặt lại mật khẩu sẽ được gửi tới", NULL, 0);
}

// RESET_PASSWORD|<id>|<email>|<code>|<new password>
void auth_handle_reset_password(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_READY)) return;
    if (!check_field_count(client, request, field_count, RESET_PASSWORD_EXPECTED_FIELD_COUNT)) return;

    status_t status = auth_reset_password(fields[2], fields[3], fields[4]);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), account_error_text(status));
        return;
    }
    send_response(client, request, REPLY_OK, "OK", NULL, 0);
}

// LOGOUT|<id>
void auth_handle_logout(client_t *client, const request_t *request, size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, LOGOUT_EXPECTED_FIELD_COUNT)) return;

    session_close(client->user_id, &client->conn);
    client->state = STATE_READY;
    client->is_admin = false;
    send_response(client, request, REPLY_OK, "OK", NULL, 0);
}

// PROFILE|<id>
void auth_handle_profile(client_t *client, const request_t *request, size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, PROFILE_EXPECTED_FIELD_COUNT)) return;

    auth_profile_t profile;
    status_t status = auth_get_profile(client->user_id, &profile);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), account_error_text(status));
        return;
    }
    char user_id_text[24];
    snprintf(user_id_text, sizeof(user_id_text), "%lld", (long long)profile.user_id);
    const char *extra[] = { user_id_text, profile.username, profile.email, profile.phone,
                            profile.title, profile.full_name, profile.birth_date, profile.identity_number };
    send_response(client, request, REPLY_OK, "OK", extra, 8);
}

// UPDATE_PROFILE|<id>|<email>|[phone]|[danh xưng]|[họ tên]|[ngày sinh]|[số giấy tờ]|[mã xác thực email mới]
void auth_handle_update_profile(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, UPDATE_PROFILE_EXPECTED_FIELD_COUNT)) return;

    auth_profile_update_t update = {
        .email = fields[2], .phone = fields[3], .title = fields[4],
        .full_name = fields[5], .birth_date = fields[6], .identity_number = fields[7],
        .email_code = fields[8]
    };
    status_t status = auth_update_profile(client->user_id, &update);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), account_error_text(status));
        return;
    }
    send_response(client, request, REPLY_OK, "OK", NULL, 0);
}

// CHANGE_PASSWORD|<id>|<mật khẩu cũ>|<mật khẩu mới>
void auth_handle_change_password(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, CHANGE_PASSWORD_EXPECTED_FIELD_COUNT)) return;

    status_t status = auth_change_password(client->user_id, fields[2], fields[3]);
    if (status != STATUS_OK) {
        const char *text = status == STATUS_BAD_CREDENTIALS ? "Mật khẩu cũ không đúng" : account_error_text(status);
        send_error(client, request, client_visible_status(status), text);
        return;
    }
    send_response(client, request, REPLY_OK, "OK", NULL, 0);
}
