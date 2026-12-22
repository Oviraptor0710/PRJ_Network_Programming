// include guard
#ifndef SERVER_CORE_TLS_CONN_H
#define SERVER_CORE_TLS_CONN_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include <openssl/ssl.h>

// Một kết nối TCP, có thể được bọc TLS (docs/project-plan.md mục 3: getaddrinfo, connect, SSL_connect, SSL_write,
// SSL_read). Dùng chung cho https.c và mailer. Mỗi kết nối thuộc một luồng, không chia sẻ giữa các luồng.
typedef struct {
    int fd;               // -1 nếu chưa mở
    SSL_CTX *context;     // NULL nếu chưa bọc TLS
    SSL *ssl;             // NULL: socket thường
} tls_conn_t;

// Thử lần lượt từng địa chỉ getaddrinfo trả về. Trả socket đã connect (đã đặt timeout gửi/nhận), hoặc -1.
int tls_conn_connect_tcp(const char *host, const char *port, int timeout_seconds);

// Bọc TLS lên conn->fd: kiểm tra chuỗi chứng chỉ theo kho tin cậy của hệ thống (đặt SSL_CERT_FILE để tin thêm một
// chứng chỉ riêng khi kiểm thử) và kiểm tra chứng chỉ đúng với host. Trả false nếu bắt tay thất bại.
bool tls_conn_start_tls(tls_conn_t *conn, const char *host);

// Đóng TLS (nếu có) và socket. An toàn khi gọi trên kết nối chưa mở hết.
void tls_conn_close(tls_conn_t *conn);

// Gửi hết data; trả false nếu lỗi hoặc quá hạn.
bool tls_conn_write_all(tls_conn_t *conn, const char *data, size_t size);

// Đọc một đoạn. Trả số byte (> 0), 0 khi bên kia đóng bình thường, -1 khi lỗi hoặc quá hạn.
ssize_t tls_conn_read(tls_conn_t *conn, char *buffer, size_t size);

#endif
