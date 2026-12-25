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
#include "auth_repo.h"
#include "config.h"
#include "db.h"
#include "log.h"
#include "mailer.h"

#define PBKDF2_ITERATIONS 100000

#define SESSION_TTL_SECONDS (24 * 60 * 60)   // docs/protocol.md mục 5.2: token hết hạn sau 24 giờ

// Mã đặt lại mật khẩu (docs/business-rules.md mục 1)
#define RESET_CODE_TTL_SECONDS (10 * 60)
#define RESET_CODE_COOLDOWN_SECONDS 60       // giữa hai lần gửi mã cho cùng một tài khoản
#define MAX_RESET_ATTEMPTS 5
#define MAX_RESET_CODES 256                  // số tài khoản có mã cùng lúc; đầy thì bỏ mã cũ nhất

// Phiên của một tài khoản. Khi kết nối rớt, phiên được giữ lại (socket = -1) để client RESUME.
typedef struct {
    bool in_use;
    int64_t user_id;
    char username[USERNAME_SIZE];   // chép từ lúc đăng nhập để RESUME không phải đọc lại database
    bool is_admin;
    char email[EMAIL_SIZE];
    char phone[PHONE_NUMBER_SIZE];
    int socket;                     // -1: kết nối đã rớt, phiên chỉ còn chờ RESUME
    time_t expires_at;              // giờ Unix; quá mốc này thì token không dùng được nữa
    char token[TOKEN_HEX_SIZE];
} session_t;

static session_t sessions[MAX_CLIENTS];
static pthread_mutex_t sessions_lock = PTHREAD_MUTEX_INITIALIZER;

// Mã chỉ nằm trong bộ nhớ như phiên đăng nhập: khởi động lại server thì phải xin mã mới
typedef struct {
    int64_t user_id;                // 0: ô trống
    time_t created_at;
    int attempts;                   // số lần nhập sai
    char code[RESET_CODE_SIZE];
} reset_code_t;

static reset_code_t reset_codes[MAX_RESET_CODES];
static pthread_mutex_t reset_codes_lock = PTHREAD_MUTEX_INITIALIZER;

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

// Rỗng, hoặc chữ số có thể bắt đầu bằng '+'
bool auth_is_valid_phone(const char *phone) {
    size_t len = strlen(phone);
    if (len > (PHONE_NUMBER_SIZE - 1)) return false;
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

// ---------- Mật khẩu và token ----------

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
    if (!is_valid_username(username) || !auth_is_valid_email(email) || !auth_is_valid_phone(phone)) {
        return STATUS_INVALID_VALUE;
    }
    status_t status = check_new_password(password);
    if (status != STATUS_OK) return status;

    char email_lower[EMAIL_SIZE];
    lower_email(email, email_lower);

    unsigned char salt[SALT_BYTES], hash[HASH_BYTES];
    status = make_password_hash(password, salt, hash);
    if (status != STATUS_OK) return status;

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;

    new_user_t new_user = { .username = username, .email = email_lower, .phone = phone, .hash = hash, .salt = salt,
                            .created_at = (int64_t)time(NULL) };
    return auth_repo_insert_user(db, &new_user, user_id);
}

// ---------- LOGIN ----------

static const char KICKED_BY_LOGIN[] = "PUSH|SESSION|KICKED|Tai khoan dang nhap o noi khac\n";
static const char KICKED_BY_RESET[] = "PUSH|SESSION|KICKED|Mat khau vua duoc dat lai\n";

// Gọi khi đang giữ sessions_lock: ngắt kết nối cũ của cùng tài khoản. line là tin PUSH nói lý do.
static void kick_session(session_t *old_session, const char *line) {
    if (old_session->socket < 0) return;   // đang chờ RESUME, không có kết nối để ngắt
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
    snprintf(session->email, sizeof(session->email), "%s", user->email);
    snprintf(session->phone, sizeof(session->phone), "%s", user->phone);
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
            if (session->socket != socket) kick_session(session, KICKED_BY_LOGIN);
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
        if (found->socket != socket) kick_session(found, KICKED_BY_LOGIN);
        found->socket = socket;
        found->expires_at = now + SESSION_TTL_SECONDS;
        snprintf(found->token, sizeof(found->token), "%s", new_token);   // token cũ hết hiệu lực

        user->user_id = found->user_id;
        snprintf(user->username, sizeof(user->username), "%s", found->username);
        user->is_admin = found->is_admin;
        snprintf(user->email, sizeof(user->email), "%s", found->email);
        snprintf(user->phone, sizeof(user->phone), "%s", found->phone);
        snprintf(user->token, sizeof(user->token), "%s", new_token);
    }
    pthread_mutex_unlock(&sessions_lock);
    return status;
}

// ---------- Đặt lại mật khẩu ----------

// 6 chữ số ngẫu nhiên. Bỏ các giá trị ở phần dư cuối để mọi mã có xác suất bằng nhau.
static bool make_reset_code(char out[RESET_CODE_SIZE]) {
    uint32_t value;
    do {
        if (RAND_bytes((unsigned char *)&value, sizeof(value)) != 1) return false;
    } while (value >= UINT32_MAX - UINT32_MAX % 1000000);
    snprintf(out, RESET_CODE_SIZE, "%06u", (unsigned)(value % 1000000));
    return true;
}

// Gọi khi đang giữ reset_codes_lock.
static reset_code_t *find_reset_code(int64_t user_id) {
    for (int i = 0; i < MAX_RESET_CODES; i++) {
        if (reset_codes[i].user_id == user_id) return &reset_codes[i];
    }
    return NULL;
}

// Ghi nhớ mã mới, thay mã cũ của tài khoản. Trả false nếu vừa gửi mã chưa đầy RESET_CODE_COOLDOWN_SECONDS.
static bool store_reset_code(int64_t user_id, const char *code, time_t now) {
    pthread_mutex_lock(&reset_codes_lock);
    reset_code_t *slot = find_reset_code(user_id);
    bool accepted = slot == NULL || now - slot->created_at >= RESET_CODE_COOLDOWN_SECONDS;
    if (accepted) {
        if (slot == NULL) {
            slot = &reset_codes[0];
            for (int i = 1; i < MAX_RESET_CODES; i++) {   // ô trống có created_at 0 nên luôn được chọn trước
                if (reset_codes[i].created_at < slot->created_at) slot = &reset_codes[i];
            }
        }
        slot->user_id = user_id;
        slot->created_at = now;
        slot->attempts = 0;
        snprintf(slot->code, sizeof(slot->code), "%s", code);
    }
    pthread_mutex_unlock(&reset_codes_lock);
    return accepted;
}

static void forget_reset_code(int64_t user_id) {
    pthread_mutex_lock(&reset_codes_lock);
    reset_code_t *slot = find_reset_code(user_id);
    if (slot != NULL) memset(slot, 0, sizeof(*slot));
    pthread_mutex_unlock(&reset_codes_lock);
}

// Mã sai thì tính một lần nhập sai. Không xóa mã đã sai đủ số lần, để không xin được ngay mã mới mà đoán tiếp.
static bool reset_code_matches(int64_t user_id, const char *code, time_t now) {
    if (strlen(code) != RESET_CODE_SIZE - 1) return false;
    bool matches = false;
    pthread_mutex_lock(&reset_codes_lock);
    reset_code_t *slot = find_reset_code(user_id);
    if (slot != NULL && slot->attempts < MAX_RESET_ATTEMPTS && now - slot->created_at < RESET_CODE_TTL_SECONDS) {
        matches = CRYPTO_memcmp(slot->code, code, RESET_CODE_SIZE - 1) == 0;
        if (!matches) slot->attempts++;
    }
    pthread_mutex_unlock(&reset_codes_lock);
    return matches;
}

status_t auth_request_password_reset(const char *email) {
    if (!auth_is_valid_email(email)) return STATUS_INVALID_VALUE;
    if (config_smtp_host() == NULL || config_smtp_from() == NULL) return STATUS_GATEWAY_UNAVAILABLE;
    char email_lower[EMAIL_SIZE];
    lower_email(email, email_lower);

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    int64_t user_id;
    char username[USERNAME_SIZE];
    status_t status = auth_repo_find_user_by_email(db, email_lower, &user_id, username);
    if (status == STATUS_NOT_FOUND) return STATUS_OK;
    if (status != STATUS_OK) return status;

    char code[RESET_CODE_SIZE];
    if (!make_reset_code(code)) return STATUS_INTERNAL_ERROR;
    time_t now = time(NULL);
    if (!store_reset_code(user_id, code, now)) return STATUS_OK;

    char body[512];
    snprintf(body, sizeof(body),
             "Tên đăng nhập của bạn: %s\n"
             "Mã đặt lại mật khẩu: %s\n\n"
             "Mã có hiệu lực trong %d phút. Nếu bạn không yêu cầu, hãy bỏ qua email này; mật khẩu không thay đổi.\n",
             username, code, RESET_CODE_TTL_SECONDS / 60);
    status = mailer_queue_email(db, email_lower, "Mã đặt lại mật khẩu", body, (int64_t)now);
    if (status != STATUS_OK) forget_reset_code(user_id);   // thư không được gửi: cho xin lại ngay
    return status;
}

// Hủy phiên (cả phiên chờ RESUME) để người đang dùng mật khẩu cũ phải đăng nhập lại
static void close_user_session(int64_t user_id) {
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && sessions[i].user_id == user_id) {
            kick_session(&sessions[i], KICKED_BY_RESET);
            sessions[i].in_use = false;
        }
    }
    pthread_mutex_unlock(&sessions_lock);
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
    if (status == STATUS_NOT_FOUND) return STATUS_RESET_CODE_INVALID;
    if (status != STATUS_OK) return status;
    if (!reset_code_matches(user_id, code, time(NULL))) return STATUS_RESET_CODE_INVALID;

    unsigned char salt[SALT_BYTES], hash[HASH_BYTES];
    status = make_password_hash(new_password, salt, hash);
    if (status == STATUS_OK) status = auth_repo_update_password(db, user_id, hash, salt);
    if (status != STATUS_OK) return status;   // mã vẫn còn dùng được để thử lại

    forget_reset_code(user_id);
    close_user_session(user_id);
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

static void update_session_contact(int64_t user_id, const char *email, const char *phone) {
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && sessions[i].user_id == user_id) {
            snprintf(sessions[i].email, sizeof(sessions[i].email), "%s", email);
            snprintf(sessions[i].phone, sizeof(sessions[i].phone), "%s", phone);
        }
    }
    pthread_mutex_unlock(&sessions_lock);
}

status_t auth_update_profile(int64_t user_id, const auth_profile_update_t *update) {
    if (!is_valid_profile_update(update)) return STATUS_INVALID_VALUE;

    char email_lower[EMAIL_SIZE];
    lower_email(update->email, email_lower);
    auth_profile_update_t normalized = *update;
    normalized.email = email_lower;

    sqlite3 *db = db_get();
    if (db == NULL) return STATUS_INTERNAL_ERROR;
    status_t status = auth_repo_update_profile(db, user_id, &normalized);
    if (status == STATUS_OK) {
        update_session_contact(user_id, email_lower, update->phone);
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
        forget_reset_code(user_id);
        log_info("auth: đổi mật khẩu user_id=%lld", (long long)user_id);
    }
    return status;
}

// ---------- Kết thúc phiên và gửi tin ----------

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
