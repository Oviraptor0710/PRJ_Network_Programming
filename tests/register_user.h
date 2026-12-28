// include guard
#ifndef TESTS_REGISTER_USER_H
#define TESTS_REGISTER_USER_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sqlite3.h>
#include "auth.h"
#include "db.h"

// Đăng ký như người dùng thật: xin mã, đọc mã trong thư ở hàng đợi, rồi tạo tài khoản. Thư được xóa để test tự đếm thư của mình.

// Mã trong thư mới nhất: 6 ký tự sau label trong nội dung thư; "" nếu không có
static void read_latest_code(const char *label, char code[EMAIL_CODE_SIZE]) {
    sqlite3_stmt *stmt = NULL;
    code[0] = '\0';
    sqlite3_prepare_v2(db_get(), "SELECT body FROM email_outbox ORDER BY id DESC LIMIT 1", -1, &stmt, NULL);
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        const char *found = strstr((const char *)sqlite3_column_text(stmt, 0), label);
        if (found != NULL) snprintf(code, EMAIL_CODE_SIZE, "%s", found + strlen(label));
    }
    sqlite3_finalize(stmt);
}

__attribute__((unused)) static status_t register_user(const char *username, const char *email, const char *password, int64_t *user_id) {
    setenv("SMTP_HOST", "127.0.0.1", 1);
    setenv("SMTP_FROM", "noreply@x.vn", 1);
    status_t status = auth_request_email_verification(email);
    unsetenv("SMTP_HOST");
    unsetenv("SMTP_FROM");
    if (status != STATUS_OK) return status;

    char code[EMAIL_CODE_SIZE];
    read_latest_code("Mã xác thực email: ", code);
    sqlite3_exec(db_get(), "DELETE FROM email_outbox", NULL, NULL, NULL);
    return auth_register(username, email, password, "", code, user_id);
}

#endif
