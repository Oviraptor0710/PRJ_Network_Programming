#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include "log.h"
#include "tls_conn.h"

// Kết nối TCP và TLS dùng chung cho https.c (gọi VNPAY) và mailer (gửi SMTP). Tách ra từ https.c, không đổi hành vi.

static void set_timeouts(int fd, int timeout_seconds) {
    struct timeval timeout = { .tv_sec = timeout_seconds, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
}

// Thử lần lượt từng địa chỉ getaddrinfo trả về. Trả socket đã connect, hoặc -1.
int tls_conn_connect_tcp(const char *host, const char *port, int timeout_seconds) {
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *list = NULL;
    int rc = getaddrinfo(host, port, &hints, &list);
    if (rc != 0) {
        log_info("https: getaddrinfo %s: %s", host, gai_strerror(rc));
        return -1;
    }

    int fd = -1;
    for (struct addrinfo *item = list; item != NULL; item = item->ai_next) {
        fd = socket(item->ai_family, item->ai_socktype, item->ai_protocol);
        if (fd == -1) continue;
        set_timeouts(fd, timeout_seconds);   // SO_SNDTIMEO cũng giới hạn thời gian connect trên Linux
        if (connect(fd, item->ai_addr, item->ai_addrlen) == 0) break;
        log_info("https: connect %s:%s: %s", host, port, strerror(errno));
        close(fd);
        fd = -1;
    }
    freeaddrinfo(list);
    return fd;
}

static bool is_ip_literal(const char *host) {
    unsigned char buffer[sizeof(struct in6_addr)];
    return inet_pton(AF_INET, host, buffer) == 1 || inet_pton(AF_INET6, host, buffer) == 1;
}

// Bắt tay TLS: kiểm tra chuỗi chứng chỉ theo kho tin cậy của hệ thống và kiểm tra chứng chỉ đúng với host.
bool tls_conn_start_tls(tls_conn_t *conn, const char *host) {
    conn->context = SSL_CTX_new(TLS_client_method());
    if (conn->context == NULL) return false;
    SSL_CTX_set_min_proto_version(conn->context, TLS1_2_VERSION);
#ifdef SSL_OP_IGNORE_UNEXPECTED_EOF
    SSL_CTX_set_options(conn->context, SSL_OP_IGNORE_UNEXPECTED_EOF);   // nhiều máy chủ đóng mà không gửi close_notify
#endif
    SSL_CTX_set_verify(conn->context, SSL_VERIFY_PEER, NULL);
    if (SSL_CTX_set_default_verify_paths(conn->context) != 1) {
        log_info("https: không nạp được kho chứng chỉ tin cậy");
        return false;
    }

    conn->ssl = SSL_new(conn->context);
    if (conn->ssl == NULL || SSL_set_fd(conn->ssl, conn->fd) != 1) return false;

    bool verified;
    if (is_ip_literal(host)) {
        verified = X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(conn->ssl), host) == 1;
    }
    else {
        SSL_set_tlsext_host_name(conn->ssl, host);   // SNI: để máy chủ chọn đúng chứng chỉ
        verified = SSL_set1_host(conn->ssl, host) == 1;
    }
    if (!verified) return false;

    if (SSL_connect(conn->ssl) != 1) {
        char reason[160];
        ERR_error_string_n(ERR_get_error(), reason, sizeof(reason));
        log_info("https: SSL_connect %s: %s (kết quả kiểm tra chứng chỉ: %s)", host, reason,
                 X509_verify_cert_error_string(SSL_get_verify_result(conn->ssl)));
        return false;
    }
    return true;
}

void tls_conn_close(tls_conn_t *conn) {
    if (conn->ssl != NULL) {
        SSL_shutdown(conn->ssl);
        SSL_free(conn->ssl);
    }
    if (conn->context != NULL) SSL_CTX_free(conn->context);
    if (conn->fd != -1) close(conn->fd);
}

// Gửi hết data; trả false nếu lỗi hoặc quá hạn
bool tls_conn_write_all(tls_conn_t *conn, const char *data, size_t size) {
    size_t sent = 0;
    while (sent < size) {
        if (conn->ssl != NULL) {
            int written = SSL_write(conn->ssl, data + sent, (int)(size - sent));
            if (written <= 0) return false;
            sent += (size_t)written;
        }
        else {
            ssize_t written = send(conn->fd, data + sent, size - sent, MSG_NOSIGNAL);
            if (written < 0 && errno == EINTR) continue;
            if (written <= 0) return false;
            sent += (size_t)written;
        }
    }
    return true;
}

// Đọc một đoạn. Trả số byte (> 0), 0 khi bên kia đóng bình thường, -1 khi lỗi hoặc quá hạn.
ssize_t tls_conn_read(tls_conn_t *conn, char *buffer, size_t size) {
    if (conn->ssl != NULL) {
        int count = SSL_read(conn->ssl, buffer, (int)size);
        if (count > 0) return count;
        int error = SSL_get_error(conn->ssl, count);
        if (error == SSL_ERROR_ZERO_RETURN) return 0;
        if (error == SSL_ERROR_SYSCALL && errno == 0) return 0;   // OpenSSL 1.1: đóng không có close_notify
        return -1;
    }
    for (;;) {
        ssize_t count = recv(conn->fd, buffer, size, 0);
        if (count < 0 && errno == EINTR) continue;
        return count;
    }
}

