#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include "auth.h"
#include "db.h"
#include "log.h"

#define PBKDF2_ITERATIONS 100000
#define SALT_BYTES 16
#define HASH_BYTES 32

#define SESSION_TTL_SECONDS (24 * 60 * 60)   // docs/protocol.md mục 5.2: token hết hạn sau 24 giờ

// Phiên của một tài khoản. Khi kết nối rớt, phiên được giữ lại (socket = -1) để client RESUME.
typedef struct {
    bool in_use;
    int64_t user_id;
    char username[USERNAME_SIZE];   // chép từ lúc đăng nhập để RESUME không phải đọc lại database
    bool is_admin;
    int socket;                     // -1: kết nối đã rớt, phiên chỉ còn chờ RESUME
    time_t expires_at;              // giờ Unix; quá mốc này thì token không dùng được nữa
    char token[TOKEN_HEX_SIZE];
} session_t;

static session_t sessions[MAX_CLIENTS];
static pthread_mutex_t sessions_lock = PTHREAD_MUTEX_INITIALIZER;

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

static bool make_token(char *out) {
    unsigned char bytes[TOKEN_HEX_SIZE / 2];
    if (RAND_bytes(bytes, sizeof(bytes)) != 1) return false;
    for (size_t i = 0; i < sizeof(bytes); i++) {
        snprintf(out + i * 2, 3, "%02x", bytes[i]);
    }
    return true;
}

// ---------- REGISTER ----------

status_t auth_register(const char *username, const char *email, const char *password,
                       const char *phone, int64_t *user_id) {
    if (!is_valid_username(username) || !auth_is_valid_email(email) || !is_valid_phone(phone)) {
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
        status = db_status_from_sqlite(rc);
    }

cleanup:
    sqlite3_finalize(stmt);
    return status;
}

// ---------- LOGIN ----------

// Đọc người dùng theo tên. Trả STATUS_NOT_FOUND nếu không có.
static status_t find_user(const char *username, auth_user_t *user, unsigned char *hash, unsigned char *salt) {
    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    status_t status = STATUS_OK;
    sqlite3_stmt *stmt = NULL;
    const char *sql = "SELECT id, username, is_admin, password_hash, password_salt FROM users WHERE username = ?1";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        log_info("auth: prepare SELECT users: %s", sqlite3_errmsg(db));
        status = STATUS_INTERNAL_ERROR;
        goto cleanup;
    }
    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        status = STATUS_NOT_FOUND;
    }
    else if (rc != SQLITE_ROW) {
        log_info("auth: step SELECT users: %s", sqlite3_errmsg(db));
        status = db_status_from_sqlite(rc);
    }
    else if (sqlite3_column_bytes(stmt, 3) != HASH_BYTES || sqlite3_column_bytes(stmt, 4) != SALT_BYTES) {
        log_info("auth: hash hoặc salt của '%s' sai độ dài", username);
        status = STATUS_INTERNAL_ERROR;
    }
    else {
        // Con trỏ từ sqlite3_column_* chỉ sống đến lần step/finalize tiếp theo: chép ra
        user->user_id = sqlite3_column_int64(stmt, 0);
        snprintf(user->username, sizeof(user->username), "%s", (const char*)sqlite3_column_text(stmt, 1));
        user->is_admin = sqlite3_column_int(stmt, 2) != 0;
        memcpy(hash, sqlite3_column_blob(stmt, 3), HASH_BYTES);
        memcpy(salt, sqlite3_column_blob(stmt, 4), SALT_BYTES);
    }

cleanup:
    sqlite3_finalize(stmt);
    return status;
}

// Gọi khi đang giữ sessions_lock: ngắt kết nối cũ của cùng tài khoản.
static void kick_session(session_t *old_session) {
    if (old_session->socket < 0) return;   // đang chờ RESUME, không có kết nối để ngắt
    const char *line = "PUSH|SESSION|KICKED|Tai khoan dang nhap o noi khac\n";
    // Không chặn nếu máy kia chậm; shutdown làm recv của luồng cũ trả 0 nên luồng đó tự dọn dẹp
    send(old_session->socket, line, strlen(line), MSG_NOSIGNAL | MSG_DONTWAIT);
    shutdown(old_session->socket, SHUT_RDWR);
    log_info("fd=%d KICKED user_id=%lld", old_session->socket, (long long)old_session->user_id);
}

// Gọi khi đang giữ sessions_lock.
static void fill_session(session_t *session, const auth_user_t *user, int socket, time_t now) {
    session->in_use = true;
    session->user_id = user->user_id;
    snprintf(session->username, sizeof(session->username), "%s", user->username);
    session->is_admin = user->is_admin;
    session->socket = socket;
    session->expires_at = now + SESSION_TTL_SECONDS;
    snprintf(session->token, sizeof(session->token), "%s", user->token);
}

// Ghi nhận phiên mới (sinh token ghi vào user->token); nếu tài khoản đang có phiên ở kết nối khác
// thì ngắt kết nối đó, nếu đang có phiên chờ RESUME thì bỏ phiên đó.
static status_t open_session(auth_user_t *user, int socket) {
    if (!make_token(user->token)) return STATUS_INTERNAL_ERROR;

    time_t now = time(NULL);
    status_t status = STATUS_OK;
    session_t *free_slot = NULL;
    session_t *oldest_waiting = NULL;   // phiên chờ RESUME sắp hết hạn nhất, nhường chỗ khi bảng đầy
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        session_t *session = &sessions[i];
        if (session->in_use && session->socket < 0 && session->expires_at <= now) {
            session->in_use = false;   // phiên chờ RESUME đã hết hạn
        }
        if (!session->in_use) {
            if (free_slot == NULL) free_slot = session;
        }
        else if (session->user_id == user->user_id) {
            if (session->socket != socket) kick_session(session);
            session->in_use = false;
            if (free_slot == NULL) free_slot = session;
        }
        else if (session->socket < 0 && (oldest_waiting == NULL || session->expires_at < oldest_waiting->expires_at)) {
            oldest_waiting = session;
        }
    }
    if (free_slot == NULL) free_slot = oldest_waiting;
    if (free_slot == NULL) {
        status = STATUS_INTERNAL_ERROR;
    }
    else {
        fill_session(free_slot, user, socket, now);
    }
    pthread_mutex_unlock(&sessions_lock);
    return status;
}

status_t auth_login(const char *username, const char *password, int socket, auth_user_t *user) {
    if (!is_valid_username(username) || strlen(password) > (PASSWORD_SIZE - 1)) {
        return STATUS_BAD_CREDENTIALS;
    }

    unsigned char stored_hash[HASH_BYTES], salt[SALT_BYTES], given_hash[HASH_BYTES];
    status_t status = find_user(username, user, stored_hash, salt);
    if (status == STATUS_NOT_FOUND) {
        // Vẫn băm một lần để tên không tồn tại và sai mật khẩu tốn thời gian như nhau
        memset(salt, 0, sizeof(salt));
        hash_password(password, salt, given_hash);
        return STATUS_BAD_CREDENTIALS;
    }
    if (status != STATUS_OK) return status;

    if (!hash_password(password, salt, given_hash)) return STATUS_INTERNAL_ERROR;
    if (CRYPTO_memcmp(given_hash, stored_hash, HASH_BYTES) != 0) return STATUS_BAD_CREDENTIALS;

    return open_session(user, socket);
}

// ---------- RESUME ----------

status_t auth_resume(const char *token, int socket, auth_user_t *user) {
    // Token sai độ dài chắc chắn không khớp; cũng giữ cho CRYPTO_memcmp bên dưới không đọc quá buffer
    if (strlen(token) != TOKEN_HEX_SIZE - 1) return STATUS_SESSION_INVALID;

    char new_token[TOKEN_HEX_SIZE];
    if (!make_token(new_token)) return STATUS_INTERNAL_ERROR;

    time_t now = time(NULL);
    status_t status = STATUS_OK;
    pthread_mutex_lock(&sessions_lock);
    // Duyệt hết, không dừng sớm, để thời gian không tiết lộ token khớp ở ô nào
    session_t *found = NULL;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && CRYPTO_memcmp(sessions[i].token, token, TOKEN_HEX_SIZE - 1) == 0) {
            found = &sessions[i];
        }
    }
    if (found == NULL) {
        status = STATUS_SESSION_INVALID;
    }
    else if (found->expires_at <= now) {
        if (found->socket < 0) found->in_use = false;   // phiên chờ đã hết hạn thì dọn luôn
        status = STATUS_SESSION_INVALID;
    }
    else {
        // Kết nối cũ có thể chưa biết mình đã rớt: ngắt nó, rồi chuyển phiên sang kết nối này
        if (found->socket != socket) kick_session(found);
        found->socket = socket;
        found->expires_at = now + SESSION_TTL_SECONDS;
        snprintf(found->token, sizeof(found->token), "%s", new_token);   // token cũ hết hiệu lực

        user->user_id = found->user_id;
        snprintf(user->username, sizeof(user->username), "%s", found->username);
        user->is_admin = found->is_admin;
        snprintf(user->token, sizeof(user->token), "%s", new_token);
    }
    pthread_mutex_unlock(&sessions_lock);
    return status;
}

void auth_logout(int64_t user_id, int socket) {
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && sessions[i].user_id == user_id && sessions[i].socket == socket) {
            sessions[i].in_use = false;
            break;
        }
    }
    pthread_mutex_unlock(&sessions_lock);
}

void auth_detach(int64_t user_id, int socket) {
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && sessions[i].user_id == user_id && sessions[i].socket == socket) {
            sessions[i].socket = -1;   // giữ phiên và token để client RESUME
            break;
        }
    }
    pthread_mutex_unlock(&sessions_lock);
}

bool auth_send_line(int64_t user_id, const char *line, size_t length) {
    bool sent = false;
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && sessions[i].user_id == user_id && sessions[i].socket >= 0) {
            // Giữ khóa trong lúc gửi để luồng khác không đóng phiên giữa chừng; MSG_DONTWAIT để không chờ máy chậm
            ssize_t result = send(sessions[i].socket, line, length, MSG_NOSIGNAL | MSG_DONTWAIT);
            sent = result >= 0 && (size_t)result == length;
            break;
        }
    }
    pthread_mutex_unlock(&sessions_lock);
    return sent;
}
