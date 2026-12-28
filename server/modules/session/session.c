#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include "session.h"
#include "log.h"

#define SESSION_TTL_SECONDS (24 * 60 * 60)   // docs/protocol.md mục 5.2: token hết hạn sau 24 giờ

// Phiên của một tài khoản. Khi kết nối rớt, phiên được giữ lại (conn = NULL) để client RESUME.
typedef struct {
    bool in_use;
    session_user_t user;            // chép từ lúc đăng nhập để RESUME không phải đọc lại database; gồm cả token
    conn_t *conn;                   // NULL: kết nối đã rớt, phiên chỉ còn chờ RESUME
    time_t expires_at;              // giờ Unix; quá mốc này thì token không dùng được nữa
} session_t;

static const char KICKED_BY_LOGIN[] = "Tai khoan dang nhap o noi khac";

static session_t sessions[MAX_CLIENTS];
static pthread_mutex_t sessions_lock = PTHREAD_MUTEX_INITIALIZER;

static bool make_token(char *out) {
    unsigned char bytes[TOKEN_HEX_SIZE / 2];
    if (RAND_bytes(bytes, sizeof(bytes)) != 1) return false;
    for (size_t i = 0; i < sizeof(bytes); i++) {
        snprintf(out + i * 2, 3, "%02x", bytes[i]);
    }
    return true;
}

// Gọi khi đang giữ sessions_lock: ngắt kết nối cũ của cùng tài khoản. reason là lý do gửi cho máy đó.
static void kick_session(session_t *old_session, const char *reason) {
    if (old_session->conn == NULL) return;   // đang chờ RESUME, không có kết nối để ngắt
    char line[STATUS_TEXT_SIZE];
    snprintf(line, sizeof(line), "PUSH|SESSION|KICKED|%s\n", reason);
    // Không chặn nếu máy kia chậm; shutdown làm recv của luồng cũ trả 0 nên luồng đó tự dọn dẹp
    conn_try_send(old_session->conn, line, strlen(line));
    shutdown(old_session->conn->socket, SHUT_RDWR);
    log_info("fd=%d KICKED user_id=%lld", old_session->conn->socket, (long long)old_session->user.user_id);
}

// Gọi khi đang giữ sessions_lock.
static void fill_session(session_t *session, const session_user_t *user, conn_t *conn, time_t now) {
    session->in_use = true;
    session->user = *user;
    session->conn = conn;
    session->expires_at = now + SESSION_TTL_SECONDS;
}

// ---------- Mở phiên và RESUME ----------

status_t session_open(session_user_t *user, conn_t *conn) {
    if (!make_token(user->token)) return STATUS_INTERNAL_ERROR;

    time_t now = time(NULL);
    status_t status = STATUS_OK;
    session_t *free_slot = NULL;
    session_t *oldest_waiting = NULL;   // phiên chờ RESUME sắp hết hạn nhất, nhường chỗ khi bảng đầy
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        session_t *session = &sessions[i];
        if (session->in_use && session->conn == NULL && session->expires_at <= now) {
            session->in_use = false;   // phiên chờ RESUME đã hết hạn
        }
        if (!session->in_use) {
            if (free_slot == NULL) free_slot = session;
        }
        else if (session->user.user_id == user->user_id) {
            if (session->conn != conn) kick_session(session, KICKED_BY_LOGIN);
            session->in_use = false;
            if (free_slot == NULL) free_slot = session;
        }
        else if (session->conn == NULL && (oldest_waiting == NULL || session->expires_at < oldest_waiting->expires_at)) {
            oldest_waiting = session;
        }
    }
    if (free_slot == NULL) free_slot = oldest_waiting;
    if (free_slot == NULL) {
        status = STATUS_INTERNAL_ERROR;
    }
    else {
        fill_session(free_slot, user, conn, now);
    }
    pthread_mutex_unlock(&sessions_lock);
    return status;
}

status_t session_resume(const char *token, conn_t *conn, session_user_t *user) {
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
        if (sessions[i].in_use && CRYPTO_memcmp(sessions[i].user.token, token, TOKEN_HEX_SIZE - 1) == 0) {
            found = &sessions[i];
        }
    }
    if (found == NULL) {
        status = STATUS_SESSION_INVALID;
    }
    else if (found->expires_at <= now) {
        if (found->conn == NULL) found->in_use = false;   // phiên chờ đã hết hạn thì dọn luôn
        status = STATUS_SESSION_INVALID;
    }
    else {
        // Kết nối cũ có thể chưa biết mình đã rớt: ngắt nó, rồi chuyển phiên sang kết nối này
        if (found->conn != conn) kick_session(found, KICKED_BY_LOGIN);
        found->conn = conn;
        found->expires_at = now + SESSION_TTL_SECONDS;
        snprintf(found->user.token, sizeof(found->user.token), "%s", new_token);   // token cũ hết hiệu lực
        *user = found->user;
    }
    pthread_mutex_unlock(&sessions_lock);
    return status;
}

// ---------- Kết thúc và cập nhật phiên ----------

void session_close(int64_t user_id, const conn_t *conn) {
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && sessions[i].user.user_id == user_id && sessions[i].conn == conn) {
            sessions[i].in_use = false;
            break;
        }
    }
    pthread_mutex_unlock(&sessions_lock);
}

void session_detach(int64_t user_id, const conn_t *conn) {
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && sessions[i].user.user_id == user_id && sessions[i].conn == conn) {
            sessions[i].conn = NULL;   // giữ phiên và token để client RESUME
            break;
        }
    }
    pthread_mutex_unlock(&sessions_lock);
}

void session_kick_user(int64_t user_id, const char *reason) {
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && sessions[i].user.user_id == user_id) {
            kick_session(&sessions[i], reason);
            sessions[i].in_use = false;
        }
    }
    pthread_mutex_unlock(&sessions_lock);
}

void session_update_contact(int64_t user_id, const char *email, const char *phone) {
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && sessions[i].user.user_id == user_id) {
            snprintf(sessions[i].user.email, sizeof(sessions[i].user.email), "%s", email);
            snprintf(sessions[i].user.phone, sizeof(sessions[i].user.phone), "%s", phone);
        }
    }
    pthread_mutex_unlock(&sessions_lock);
}

// ---------- Gửi tin ----------

bool session_send_line(int64_t user_id, const char *line, size_t length) {
    bool sent = false;
    pthread_mutex_lock(&sessions_lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (sessions[i].in_use && sessions[i].user.user_id == user_id && sessions[i].conn != NULL) {
            // Giữ sessions_lock trong lúc gửi để luồng của client không hủy conn giữa chừng
            sent = conn_try_send(sessions[i].conn, line, length);
            break;
        }
    }
    pthread_mutex_unlock(&sessions_lock);
    return sent;
}
