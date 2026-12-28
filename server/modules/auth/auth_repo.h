// include guard
#ifndef SERVER_MODULES_AUTH_AUTH_REPO_H
#define SERVER_MODULES_AUTH_AUTH_REPO_H

// Tầng dữ liệu của module auth: mọi câu SQL của module nằm ở auth_repo.c, không chứa luật nghiệp vụ.
// Chỉ các file .c của module này được #include. Mọi hàm có thể trả thêm STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.

#include <sqlite3.h>
#include "auth.h"

#define SALT_BYTES 16
#define HASH_BYTES 32

typedef struct {
    const char *username;
    const char *email;              // đã đổi sang chữ thường
    const char *phone;              // rỗng thì lưu NULL
    const unsigned char *hash;      // HASH_BYTES byte
    const unsigned char *salt;      // SALT_BYTES byte
    int64_t created_at;
} new_user_t;

// Lỗi: STATUS_USERNAME_TAKEN, STATUS_EMAIL_TAKEN.
status_t auth_repo_insert_user(sqlite3 *db, const new_user_t *user, int64_t *user_id);

// Đọc người dùng theo tên (không điền user->token). Lỗi: STATUS_NOT_FOUND.
status_t auth_repo_find_user(sqlite3 *db, const char *username, session_user_t *user,
                             unsigned char hash[HASH_BYTES], unsigned char salt[SALT_BYTES]);

// email đã đổi sang chữ thường. Lỗi: STATUS_NOT_FOUND.
status_t auth_repo_find_user_by_email(sqlite3 *db, const char *email, int64_t *user_id, char username[USERNAME_SIZE]);

status_t auth_repo_update_password(sqlite3 *db, int64_t user_id, const unsigned char hash[HASH_BYTES],
                                   const unsigned char salt[SALT_BYTES]);

// Đọc hồ sơ tài khoản theo id. Lỗi: STATUS_NOT_FOUND.
status_t auth_repo_find_profile(sqlite3 *db, int64_t user_id, auth_profile_t *profile);

// Cập nhật hồ sơ (update->email đã đổi sang chữ thường; chuỗi rỗng ở các trường tùy chọn lưu NULL).
// Lỗi: STATUS_EMAIL_TAKEN.
status_t auth_repo_update_profile(sqlite3 *db, int64_t user_id, const auth_profile_update_t *update);

// Đọc hash và salt hiện tại của user_id để kiểm tra mật khẩu cũ. Lỗi: STATUS_NOT_FOUND.
status_t auth_repo_get_password(sqlite3 *db, int64_t user_id, unsigned char hash[HASH_BYTES],
                                unsigned char salt[SALT_BYTES]);

#endif
