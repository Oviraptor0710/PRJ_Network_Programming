#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include "auth.h"
#include "db.h"
#include "log.h"

#define PBKDF2_ITERATIONS 100000
#define SALT_BYTES 16
#define HASH_BYTES 32

// ---------- Kiểm tra giá trị ----------

static bool is_valid_username(const char *username) {
    size_t len = strlen(username);
    if (len < MIN_USERNAME_LEN || len > (USERNAME_SIZE - 1)) return false;
    for (size_t i = 0; i < len; i++) {
        if (!isalnum((unsigned char)username[i])) return false;
    }
    return true;
}

// Ký tự in được, không khoảng trắng (0x21..0x7E)
static bool is_printable_password(const char *password) {
    for (size_t i = 0; password[i] != '\0'; i++) {
        unsigned char ch = (unsigned char)password[i];
        if (ch < 0x21 || ch > 0x7E) return false;
    }
    return true;
}

// Kiểm tra gọn: có đúng một '@', phần trước và sau không rỗng, phần sau có dấu '.', không khoảng trắng
static bool is_valid_email(const char *email) {
    size_t len = strlen(email);
    if (len < 3 || len >= EMAIL_SIZE) return false;
    const char *at = strchr(email, '@');
    if (at == NULL || at == email || strchr(at + 1, '@') != NULL) return false;
    const char *dot = strchr(at + 1, '.');
    if (dot == NULL || dot == at + 1 || dot[1] == '\0') return false;
    for (size_t i = 0; i < len; i++) {
        if (isspace((unsigned char)email[i])) return false;
    }
    return true;
}

// Rỗng, hoặc chữ số có thể bắt đầu bằng '+'
static bool is_valid_phone(const char *phone) {
    size_t len = strlen(phone);
    if (len > (PHONE_NUMBER_SIZE - 1)) return false;
    for (size_t i = 0; i < len; i++) {
        if (!isdigit((unsigned char)phone[i]) && !(i == 0 && phone[i] == '+')) return false;
    }
    return true;
}

// ---------- Mật khẩu và token ----------

// Băm mật khẩu bằng PBKDF2-HMAC-SHA256. Trả false nếu OpenSSL lỗi.
static bool hash_password(const char *password, const unsigned char *salt, unsigned char *hash) {
    return PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, SALT_BYTES,
                             PBKDF2_ITERATIONS, EVP_sha256(), HASH_BYTES, hash) == 1;
}

static status_t status_from_sqlite(int rc) {
    return (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) ? STATUS_DATABASE_BUSY : STATUS_INTERNAL_ERROR;
}

// ---------- REGISTER ----------

status_t auth_register(const char *username, const char *email, const char *password,
                       const char *phone, int64_t *user_id) {
    if (!is_valid_username(username) || !is_valid_email(email) || !is_valid_phone(phone)) {
        return STATUS_INVALID_VALUE;
    }
    size_t password_len = strlen(password);
    if (password_len > (PASSWORD_SIZE - 1) || !is_printable_password(password)) return STATUS_INVALID_VALUE;
    if (password_len < MIN_PASSWORD_LEN) return STATUS_WEAK_PASSWORD;

    // Email không phân biệt hoa thường: lưu chữ thường để UNIQUE bắt được trùng
    char email_lower[EMAIL_SIZE];
    for (size_t i = 0; i <= strlen(email); i++) {
        email_lower[i] = (char)tolower((unsigned char)email[i]);
    }

    unsigned char salt[SALT_BYTES], hash[HASH_BYTES];
    if (RAND_bytes(salt, sizeof(salt)) != 1 || !hash_password(password, salt, hash)) {
        log_info("auth: OpenSSL lỗi khi băm mật khẩu");
        return STATUS_INTERNAL_ERROR;
    }

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    status_t status = STATUS_OK;
    sqlite3_stmt *stmt = NULL;
    const char *sql = "INSERT INTO users (username, email, phone, password_hash, password_salt, created_at) "
                      "VALUES (?1, ?2, ?3, ?4, ?5, ?6)";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        log_info("auth: prepare INSERT users: %s", sqlite3_errmsg(db));
        status = STATUS_INTERNAL_ERROR;
        goto cleanup;
    }
    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, email_lower, -1, SQLITE_TRANSIENT);
    if (phone[0] == '\0') {
        sqlite3_bind_null(stmt, 3);
    }
    else {
        sqlite3_bind_text(stmt, 3, phone, -1, SQLITE_TRANSIENT);
    }
    sqlite3_bind_blob(stmt, 4, hash, HASH_BYTES, SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt, 5, salt, SALT_BYTES, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, (sqlite3_int64)time(NULL));

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        *user_id = sqlite3_last_insert_rowid(db);
    }
    else if (sqlite3_extended_errcode(db) == SQLITE_CONSTRAINT_UNIQUE) {
        // Thông báo có dạng "UNIQUE constraint failed: users.email"
        status = strstr(sqlite3_errmsg(db), "users.email") != NULL ? STATUS_EMAIL_TAKEN : STATUS_USERNAME_TAKEN;
    }
    else {
        log_info("auth: step INSERT users: %s", sqlite3_errmsg(db));
        status = status_from_sqlite(rc);
    }

cleanup:
    sqlite3_finalize(stmt);
    return status;
}
