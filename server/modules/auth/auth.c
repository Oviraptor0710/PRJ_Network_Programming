#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include "auth.h"
#include "auth_code.h"
#include "auth_repo.h"
#include "config.h"
#include "db.h"
#include "log.h"
#include "mailer.h"
#include "session.h"

#define PBKDF2_ITERATIONS 100000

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
bool auth_is_valid_email(const char *email) {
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

// Email không phân biệt hoa thường: lưu và tìm bằng chữ thường để UNIQUE bắt được trùng. email đã qua auth_is_valid_email.
static void lower_email(const char *email, char out[EMAIL_SIZE]) {
    size_t length = strlen(email);
    for (size_t i = 0; i <= length; i++) {
        out[i] = (char)tolower((unsigned char)email[i]);
    }
}

static status_t check_new_password(const char *password) {
    size_t length = strlen(password);
    if (length > (PASSWORD_SIZE - 1) || !is_printable_password(password)) return STATUS_INVALID_VALUE;
    if (length < MIN_PASSWORD_LEN) return STATUS_WEAK_PASSWORD;
    return STATUS_OK;
}

#define VIETNAM_UTC_OFFSET_SECONDS (7 * 3600)

// Rỗng, hoặc chữ số có thể bắt đầu bằng '+' (chỉ có dấu '+' thì không phải số điện thoại)
bool auth_is_valid_phone(const char *phone) {
    size_t len = strlen(phone);
    if (len > (PHONE_NUMBER_SIZE - 1) || strcmp(phone, "+") == 0) return false;
    for (size_t i = 0; i < len; i++) {
        if (!isdigit((unsigned char)phone[i]) && !(i == 0 && phone[i] == '+')) return false;
    }
    return true;
}

// Ngày sinh dạng YYYY-MM-DD có thật, từ 1900-01-01 đến hôm nay (giờ Việt Nam)
static bool is_valid_birth_date(const char *text) {
    if (strlen(text) != DATE_SIZE - 1) return false;
    for (int i = 0; i < DATE_SIZE - 1; i++) {
        if (i == 4 || i == 7) {
            if (text[i] != '-') return false;
        }
        else if (!isdigit((unsigned char)text[i])) {
            return false;
        }
    }
    int year, month, day;
    if (sscanf(text, "%4d-%2d-%2d", &year, &month, &day) != 3) return false;

    struct tm parts = { .tm_year = year - 1900, .tm_mon = month - 1, .tm_mday = day };
    time_t utc = timegm(&parts);
    if (utc == (time_t)-1 || parts.tm_mday != day || parts.tm_mon != month - 1) return false;

    int64_t day_start = (int64_t)utc - VIETNAM_UTC_OFFSET_SECONDS;
    return strcmp(text, "1900-01-01") >= 0 && day_start <= (int64_t)time(NULL);
}

static bool is_valid_profile_update(const auth_profile_update_t *update) {
    if (!auth_is_valid_email(update->email) || !auth_is_valid_phone(update->phone)) return false;
    if (update->title[0] != '\0' && strcmp(update->title, "MR") != 0 && strcmp(update->title, "MS") != 0) return false;
    if (strlen(update->full_name) >= FULL_NAME_SIZE) return false;
    if (update->birth_date[0] != '\0' && !is_valid_birth_date(update->birth_date)) return false;
    if (strlen(update->identity_number) >= IDENTITY_NUMBER_SIZE) return false;
    return true;
}

// ---------- Mật khẩu ----------

// Băm mật khẩu bằng PBKDF2-HMAC-SHA256. Trả false nếu OpenSSL lỗi.
static bool hash_password(const char *password, const unsigned char *salt, unsigned char *hash) {
    return PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, SALT_BYTES,
                             PBKDF2_ITERATIONS, EVP_sha256(), HASH_BYTES, hash) == 1;
}

// Sinh salt mới rồi băm mật khẩu để lưu vào database
static status_t make_password_hash(const char *password, unsigned char salt[SALT_BYTES], unsigned char hash[HASH_BYTES]) {
    if (RAND_bytes(salt, SALT_BYTES) != 1 || !hash_password(password, salt, hash)) {
        log_info("auth: OpenSSL lỗi khi băm mật khẩu");
        return STATUS_INTERNAL_ERROR;
    }
    return STATUS_OK;
}

// ---------- Xác thực email ----------

static bool can_send_email(void) {
    return config_smtp_host() != NULL && config_smtp_from() != NULL;
}

// Xếp thư chứa mã vào hàng đợi của mailer; không xếp được thì hủy mã để cho xin lại ngay
static status_t queue_code_email(sqlite3 *db, code_purpose_t purpose, const char *email, const char *subject, const char *body) {
    status_t status = mailer_queue_email(db, email, subject, body, (int64_t)time(NULL));
    if (status != STATUS_OK) auth_code_forget(purpose, email);
    return status;
}

status_t auth_request_email_verification(const char *email) {
    if (!auth_is_valid_email(email)) return STATUS_INVALID_VALUE;
    if (!can_send_email()) return STATUS_GATEWAY_UNAVAILABLE;
    char email_lower[EMAIL_SIZE];
    lower_email(email, email_lower);

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    int64_t user_id;
    char username[USERNAME_SIZE];
    status_t status = auth_repo_find_user_by_email(db, email_lower, &user_id, username);
    if (status == STATUS_OK) return STATUS_EMAIL_TAKEN;
    if (status != STATUS_NOT_FOUND) return status;

    char code[EMAIL_CODE_SIZE];
    bool is_too_soon = false;
    status = auth_code_create(CODE_FOR_VERIFY_EMAIL, email_lower, code, &is_too_soon);
    if (status != STATUS_OK || is_too_soon) return status;

    char body[512];
    snprintf(body, sizeof(body),
             "Mã xác thực email: %s\n\n"
             "Mã có hiệu lực trong %d phút. Nhập mã này vào ứng dụng đặt vé để xác nhận email là của bạn.\n"
             "Nếu bạn không yêu cầu, hãy bỏ qua email này.\n",
             code, EMAIL_CODE_TTL_SECONDS / 60);
    return queue_code_email(db, CODE_FOR_VERIFY_EMAIL, email_lower, "Mã xác thực email", body);
}

// ---------- REGISTER ----------

status_t auth_register(const char *username, const char *email, const char *password,
                       const char *phone, const char *code, int64_t *user_id) {
    if (!is_valid_username(username) || !auth_is_valid_email(email) || !auth_is_valid_phone(phone)) {
        return STATUS_INVALID_VALUE;
    }
    status_t status = check_new_password(password);
    if (status != STATUS_OK) return status;

    char email_lower[EMAIL_SIZE];
    lower_email(email, email_lower);
    // Mã chỉ bị hủy khi tạo xong tài khoản: trùng tên đăng nhập thì đổi tên rồi gửi lại cùng mã
    if (!auth_code_matches(CODE_FOR_VERIFY_EMAIL, email_lower, code)) return STATUS_EMAIL_CODE_INVALID;

    unsigned char salt[SALT_BYTES], hash[HASH_BYTES];
    status = make_password_hash(password, salt, hash);
    if (status != STATUS_OK) return status;

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    new_user_t new_user = { .username = username, .email = email_lower, .phone = phone, .hash = hash, .salt = salt,
                            .created_at = (int64_t)time(NULL) };
    status = auth_repo_insert_user(db, &new_user, user_id);
    if (status == STATUS_OK) auth_code_forget(CODE_FOR_VERIFY_EMAIL, email_lower);
    return status;
}

// ---------- LOGIN ----------

status_t auth_login(const char *username, const char *password, conn_t *conn, session_user_t *user) {
    if (!is_valid_username(username) || strlen(password) > (PASSWORD_SIZE - 1)) {
        return STATUS_BAD_CREDENTIALS;
    }

    unsigned char stored_hash[HASH_BYTES], salt[SALT_BYTES], given_hash[HASH_BYTES];
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    status_t status = auth_repo_find_user(db, username, user, stored_hash, salt);
    if (status == STATUS_NOT_FOUND) {
        // Vẫn băm một lần để tên không tồn tại và sai mật khẩu tốn thời gian như nhau
        memset(salt, 0, sizeof(salt));
        hash_password(password, salt, given_hash);
        return STATUS_BAD_CREDENTIALS;
    }
    if (status != STATUS_OK) return status;

    if (!hash_password(password, salt, given_hash)) return STATUS_INTERNAL_ERROR;
    if (CRYPTO_memcmp(given_hash, stored_hash, HASH_BYTES) != 0) return STATUS_BAD_CREDENTIALS;

    return session_open(user, conn);
}

// ---------- Đặt lại mật khẩu ----------

status_t auth_request_password_reset(const char *email) {
    if (!auth_is_valid_email(email)) return STATUS_INVALID_VALUE;
    if (!can_send_email()) return STATUS_GATEWAY_UNAVAILABLE;
    char email_lower[EMAIL_SIZE];
    lower_email(email, email_lower);

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    int64_t user_id;
    char username[USERNAME_SIZE];
    status_t status = auth_repo_find_user_by_email(db, email_lower, &user_id, username);
    if (status == STATUS_NOT_FOUND) return STATUS_OK;
    if (status != STATUS_OK) return status;

    char code[EMAIL_CODE_SIZE];
    bool is_too_soon = false;
    status = auth_code_create(CODE_FOR_RESET_PASSWORD, email_lower, code, &is_too_soon);
    if (status != STATUS_OK || is_too_soon) return status;

    char body[512];
    snprintf(body, sizeof(body),
             "Tên đăng nhập của bạn: %s\n"
             "Mã đặt lại mật khẩu: %s\n\n"
             "Mã có hiệu lực trong %d phút. Nếu bạn không yêu cầu, hãy bỏ qua email này; mật khẩu không thay đổi.\n",
             username, code, EMAIL_CODE_TTL_SECONDS / 60);
    return queue_code_email(db, CODE_FOR_RESET_PASSWORD, email_lower, "Mã đặt lại mật khẩu", body);
}

status_t auth_reset_password(const char *email, const char *code, const char *new_password) {
    if (!auth_is_valid_email(email)) return STATUS_INVALID_VALUE;
    // Kiểm mật khẩu trước mã, để mật khẩu yếu không làm mất một lần nhập mã
    status_t status = check_new_password(new_password);
    if (status != STATUS_OK) return status;
    char email_lower[EMAIL_SIZE];
    lower_email(email, email_lower);

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    int64_t user_id;
    char username[USERNAME_SIZE];
    status = auth_repo_find_user_by_email(db, email_lower, &user_id, username);
    if (status == STATUS_NOT_FOUND) return STATUS_EMAIL_CODE_INVALID;
    if (status != STATUS_OK) return status;
    if (!auth_code_matches(CODE_FOR_RESET_PASSWORD, email_lower, code)) return STATUS_EMAIL_CODE_INVALID;

    unsigned char salt[SALT_BYTES], hash[HASH_BYTES];
    status = make_password_hash(new_password, salt, hash);
    if (status == STATUS_OK) status = auth_repo_update_password(db, user_id, hash, salt);
    if (status != STATUS_OK) return status;   // mã vẫn còn dùng được để thử lại

    auth_code_forget(CODE_FOR_RESET_PASSWORD, email_lower);
    // Người đang dùng mật khẩu cũ phải đăng nhập lại
    session_kick_user(user_id, "Mat khau vua duoc dat lai");
    log_info("auth: đặt lại mật khẩu user_id=%lld", (long long)user_id);
    return STATUS_OK;
}

// ---------- Hồ sơ và đổi mật khẩu ----------

status_t auth_get_profile(int64_t user_id, auth_profile_t *profile) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    status_t status = auth_repo_find_profile(db, user_id, profile);
    return status == STATUS_NOT_FOUND ? STATUS_INTERNAL_ERROR : status;
}

status_t auth_update_profile(int64_t user_id, const auth_profile_update_t *update) {
    if (!is_valid_profile_update(update)) return STATUS_INVALID_VALUE;

    char email_lower[EMAIL_SIZE];
    lower_email(update->email, email_lower);
    auth_profile_update_t normalized = *update;
    normalized.email = email_lower;

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    auth_profile_t current;
    status_t status = auth_get_profile(user_id, &current);
    if (status != STATUS_OK) return status;
    // Đổi email thì phải chứng minh email mới là của mình; giữ email cũ thì không cần mã
    bool is_new_email = strcmp(current.email, email_lower) != 0;
    if (is_new_email && !auth_code_matches(CODE_FOR_VERIFY_EMAIL, email_lower, update->email_code)) {
        return STATUS_EMAIL_CODE_INVALID;
    }
    status = auth_repo_update_profile(db, user_id, &normalized);
    if (status == STATUS_OK) {
        if (is_new_email) auth_code_forget(CODE_FOR_VERIFY_EMAIL, email_lower);
        session_update_contact(user_id, email_lower, update->phone);
    }
    return status;
}

status_t auth_change_password(int64_t user_id, const char *old_password, const char *new_password) {
    if (strlen(old_password) > (PASSWORD_SIZE - 1)) return STATUS_BAD_CREDENTIALS;
    status_t status = check_new_password(new_password);
    if (status != STATUS_OK) return status;

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    unsigned char stored_hash[HASH_BYTES], salt[SALT_BYTES], given_hash[HASH_BYTES];
    unsigned char new_salt[SALT_BYTES], new_hash[HASH_BYTES];
    status = auth_repo_get_password(db, user_id, stored_hash, salt);
    if (status == STATUS_NOT_FOUND) status = STATUS_INTERNAL_ERROR;
    if (status == STATUS_OK) {
        if (!hash_password(old_password, salt, given_hash)) {
            status = STATUS_INTERNAL_ERROR;
        }
        else if (CRYPTO_memcmp(given_hash, stored_hash, HASH_BYTES) != 0) {
            status = STATUS_BAD_CREDENTIALS;
        }
        else {
            status = make_password_hash(new_password, new_salt, new_hash);
            if (status == STATUS_OK) status = auth_repo_update_password(db, user_id, new_hash, new_salt);
        }
    }
    OPENSSL_cleanse(stored_hash, sizeof(stored_hash));
    OPENSSL_cleanse(salt, sizeof(salt));
    OPENSSL_cleanse(given_hash, sizeof(given_hash));
    OPENSSL_cleanse(new_salt, sizeof(new_salt));
    OPENSSL_cleanse(new_hash, sizeof(new_hash));

    if (status == STATUS_OK) {
        // Mã đặt lại mật khẩu đang chờ (nếu có) không được đổi tiếp mật khẩu vừa đặt
        auth_profile_t profile;
        if (auth_get_profile(user_id, &profile) == STATUS_OK) auth_code_forget(CODE_FOR_RESET_PASSWORD, profile.email);
        log_info("auth: đổi mật khẩu user_id=%lld", (long long)user_id);
    }
    return status;
}
