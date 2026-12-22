#include <ctype.h>
#include <signal.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <openssl/crypto.h>
#include "mailer.h"
#include "config.h"
#include "log.h"
#include "tls_conn.h"

#define SMTP_TIMEOUT_SECONDS 15
#define SMTP_IMPLICIT_TLS_PORT 465
#define REPLY_SIZE 1024
#define MESSAGE_SIZE 16384

// ---------- Base64 ----------

size_t mailer_base64(const unsigned char *src, size_t length, char *out, size_t out_size) {
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t needed = (length + 2) / 3 * 4;
    if (needed + 1 > out_size) return 0;
    size_t used = 0;
    for (size_t i = 0; i < length; i += 3) {
        unsigned value = (unsigned)src[i] << 16;
        if (i + 1 < length) value |= (unsigned)src[i + 1] << 8;
        if (i + 2 < length) value |= src[i + 2];
        out[used++] = alphabet[(value >> 18) & 63];
        out[used++] = alphabet[(value >> 12) & 63];
        out[used++] = i + 1 < length ? alphabet[(value >> 6) & 63] : '=';
        out[used++] = i + 2 < length ? alphabet[value & 63] : '=';
    }
    out[used] = '\0';
    return used;
}

// ---------- Hội thoại SMTP ----------

// Đọc phản hồi SMTP đầy đủ (có thể nhiều dòng "250-..." kết thúc bằng "250 ..."). Trả mã 3 chữ số, hoặc -1 nếu lỗi.
static int read_reply(tls_conn_t *conn, char *reply, size_t reply_size) {
    size_t used = 0;
    reply[0] = '\0';
    for (;;) {
        // Phản hồi đầy đủ khi dòng cuối có dạng "NNN " (không phải "NNN-")
        if (used > 0) {
            const char *last = reply;
            for (const char *cursor = reply; *cursor != '\0'; cursor++) {
                if (*cursor == '\n' && cursor[1] != '\0') last = cursor + 1;
            }
            size_t last_length = strlen(last);
            if (last_length >= 4 && reply[used - 1] == '\n' && isdigit((unsigned char)last[0])
                && isdigit((unsigned char)last[1]) && isdigit((unsigned char)last[2]) && last[3] == ' ') {
                return (last[0] - '0') * 100 + (last[1] - '0') * 10 + (last[2] - '0');
            }
        }
        if (used + 1 >= reply_size) return -1;
        ssize_t count = tls_conn_read(conn, reply + used, reply_size - 1 - used);
        if (count <= 0) return -1;
        used += (size_t)count;
        reply[used] = '\0';
    }
}

// Gửi một dòng lệnh kết thúc CRLF rồi đọc phản hồi; trả mã, -1 nếu lỗi
static int command(tls_conn_t *conn, const char *line, char *reply, size_t reply_size) {
    char buffer[512];
    int length = snprintf(buffer, sizeof(buffer), "%s\r\n", line);
    if (length < 0 || (size_t)length >= sizeof(buffer)) return -1;
    if (!tls_conn_write_all(conn, buffer, (size_t)length)) return -1;
    return read_reply(conn, reply, reply_size);
}

static bool expect(tls_conn_t *conn, const char *line, int expected, const char *what) {
    char reply[REPLY_SIZE];
    int code = line == NULL ? read_reply(conn, reply, sizeof(reply)) : command(conn, line, reply, sizeof(reply));
    if (code == expected) return true;
    // Không ghi dòng lệnh vào log: AUTH mang mật khẩu đã mã hóa base64
    log_info("mailer: %s: cần mã %d, nhận %d", what, expected, code);
    return false;
}

static bool is_safe_address(const char *address) {
    if (address[0] == '\0' || strlen(address) > 254) return false;
    for (const char *c = address; *c != '\0'; c++) {
        if ((unsigned char)*c < 0x21 || *c == 0x7f || *c == '<' || *c == '>') return false;
    }
    return strchr(address, '@') != NULL;
}

// Dựng thư: tiêu đề (base64 UTF-8) và thân (base64, dòng 76 ký tự) nên nội dung bất kỳ cũng không phá được giao thức
static status_t build_message(const char *from, const char *to, const char *subject, const char *body, char *out,
                              size_t out_size) {
    char encoded_subject[512];
    if (mailer_base64((const unsigned char *)subject, strlen(subject), encoded_subject, sizeof(encoded_subject)) == 0) {
        return STATUS_TRUNCATED;
    }
    size_t body_length = strlen(body);
    char *encoded_body = malloc((body_length + 2) / 3 * 4 + 1);
    if (encoded_body == NULL) return STATUS_OUT_OF_MEMORY;
    size_t encoded_length = mailer_base64((const unsigned char *)body, body_length, encoded_body,
                                          (body_length + 2) / 3 * 4 + 1);

    char date[64];
    time_t now = time(NULL);
    struct tm parts;
    gmtime_r(&now, &parts);
    strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S +0000", &parts);

    int used = snprintf(out, out_size,
        "From: <%s>\r\nTo: <%s>\r\nSubject: =?UTF-8?B?%s?=\r\nDate: %s\r\nMIME-Version: 1.0\r\n"
        "Content-Type: text/plain; charset=UTF-8\r\nContent-Transfer-Encoding: base64\r\n\r\n",
        from, to, encoded_subject, date);
    if (used < 0 || (size_t)used >= out_size) {
        free(encoded_body);
        return STATUS_TRUNCATED;
    }
    size_t position = (size_t)used;
    for (size_t offset = 0; offset < encoded_length; offset += 76) {
        size_t chunk = encoded_length - offset < 76 ? encoded_length - offset : 76;
        if (position + chunk + 3 > out_size) {
            free(encoded_body);
            return STATUS_TRUNCATED;
        }
        memcpy(out + position, encoded_body + offset, chunk);
        position += chunk;
        out[position++] = '\r';
        out[position++] = '\n';
    }
    out[position] = '\0';
    free(encoded_body);
    return STATUS_OK;
}

static bool authenticate(tls_conn_t *conn, const char *username, const char *password) {
    char encoded[256];
    if (!expect(conn, "AUTH LOGIN", 334, "AUTH")) return false;
    if (mailer_base64((const unsigned char *)username, strlen(username), encoded, sizeof(encoded)) == 0) return false;
    if (!expect(conn, encoded, 334, "AUTH tên đăng nhập")) return false;
    if (mailer_base64((const unsigned char *)password, strlen(password), encoded, sizeof(encoded)) == 0) return false;
    bool ok = expect(conn, encoded, 235, "AUTH mật khẩu");
    OPENSSL_cleanse(encoded, sizeof(encoded));
    return ok;
}

// Toàn bộ cuộc hội thoại trên kết nối đã mở (TLS đã bắt tay nếu là cổng 465)
static bool converse(tls_conn_t *conn, const char *host, bool use_tls, bool implicit_tls, const char *from,
                     const char *to, const char *message) {
    char reply[REPLY_SIZE];
    if (!expect(conn, NULL, 220, "chào")) return false;
    if (!expect(conn, "EHLO localhost", 250, "EHLO")) return false;
    if (use_tls && !implicit_tls) {
        if (!expect(conn, "STARTTLS", 220, "STARTTLS")) return false;
        if (!tls_conn_start_tls(conn, host)) return false;
        if (!expect(conn, "EHLO localhost", 250, "EHLO sau STARTTLS")) return false;
    }
    const char *username = config_smtp_username();
    const char *password = config_smtp_password();
    if (username != NULL && password != NULL && !authenticate(conn, username, password)) return false;

    char line[512];
    snprintf(line, sizeof(line), "MAIL FROM:<%s>", from);
    if (!expect(conn, line, 250, "MAIL FROM")) return false;
    snprintf(line, sizeof(line), "RCPT TO:<%s>", to);
    int code = command(conn, line, reply, sizeof(reply));
    if (code != 250 && code != 251) {
        log_info("mailer: RCPT TO: nhận mã %d", code);
        return false;
    }
    if (!expect(conn, "DATA", 354, "DATA")) return false;

    // Thân thư chỉ có ký tự base64 và CRLF nên không có dòng nào bắt đầu bằng '.'; kết thúc bằng CRLF.CRLF
    if (!tls_conn_write_all(conn, message, strlen(message))) return false;
    if (!expect(conn, ".", 250, "kết thúc thư")) return false;
    command(conn, "QUIT", reply, sizeof(reply));
    return true;
}

status_t mailer_send(const char *to, const char *subject, const char *body) {
    const char *host = config_smtp_host();
    const char *from = config_smtp_from();
    if (host == NULL || from == NULL) {
        log_info("mailer: chưa cấu hình SMTP_HOST hoặc SMTP_FROM/SMTP_USERNAME, thư ở lại hàng đợi");
        return STATUS_GATEWAY_UNAVAILABLE;
    }
    if (!is_safe_address(to) || !is_safe_address(from)) return STATUS_INVALID_VALUE;

    char *message = malloc(MESSAGE_SIZE);
    if (message == NULL) return STATUS_OUT_OF_MEMORY;
    status_t status = build_message(from, to, subject, body, message, MESSAGE_SIZE);
    if (status != STATUS_OK) {
        free(message);
        return status;
    }

    // SSL_write dùng write() không có MSG_NOSIGNAL: chặn SIGPIPE ở luồng này như https_post
    sigset_t block, previous;
    sigemptyset(&block);
    sigaddset(&block, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &block, &previous);

    int port = config_smtp_port();
    bool use_tls = config_smtp_use_tls();
    bool implicit_tls = use_tls && port == SMTP_IMPLICIT_TLS_PORT;
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%d", port);

    status = STATUS_GATEWAY_UNAVAILABLE;
    tls_conn_t conn = { .fd = tls_conn_connect_tcp(host, port_text, SMTP_TIMEOUT_SECONDS), .context = NULL, .ssl = NULL };
    if (conn.fd != -1) {
        bool ready = !implicit_tls || tls_conn_start_tls(&conn, host);
        if (ready && converse(&conn, host, use_tls, implicit_tls, from, to, message)) status = STATUS_OK;
        tls_conn_close(&conn);
    }

    sigset_t pending;
    sigpending(&pending);
    if (sigismember(&pending, SIGPIPE) && !sigismember(&previous, SIGPIPE)) {
        struct timespec no_wait = { 0, 0 };
        sigtimedwait(&block, NULL, &no_wait);
    }
    pthread_sigmask(SIG_SETMASK, &previous, NULL);
    free(message);
    return status;
}
