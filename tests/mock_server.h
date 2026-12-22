// include guard
#ifndef TESTS_MOCK_SERVER_H
#define TESTS_MOCK_SERVER_H

#include <arpa/inet.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>
#include <openssl/ssl.h>

// Máy chủ HTTP/HTTPS giả chạy trên 127.0.0.1 cổng tự chọn, dùng thay cho VNPAY trong kiểm thử. Mỗi kết nối được xử lý
// lần lượt trên một luồng riêng; make_reply soạn phần thân trả lời từ phần thân của request.
// Chế độ TLS dùng chứng chỉ tự ký ở CERT_PATH và KEY_PATH (test tự tạo bằng lệnh openssl).

#define CERT_PATH "build/test_mock_cert.pem"
#define KEY_PATH "build/test_mock_key.pem"

typedef void (*reply_fn)(const char *request_body, char *reply, size_t reply_size);

typedef struct {
    int listen_fd;
    int port;
    bool tls;
    bool chunked;
    int http_status;
    reply_fn make_reply;
    char last_request[4096];   // toàn bộ request của lần gọi gần nhất
    volatile bool stop;
    pthread_t thread;
} mock_t;

static void read_request(int fd, SSL *ssl, char *request, size_t size) {
    size_t used = 0;
    size_t need = 0;
    while (used + 1 < size) {
        int count = ssl != NULL ? SSL_read(ssl, request + used, (int)(size - 1 - used))
                                : (int)recv(fd, request + used, size - 1 - used, 0);
        if (count <= 0) break;
        used += (size_t)count;
        request[used] = '\0';
        char *header_end = strstr(request, "\r\n\r\n");
        if (header_end != NULL) {
            const char *length = strcasestr(request, "content-length:");
            size_t body_length = length == NULL ? 0 : (size_t)atoi(length + 15);
            need = (size_t)(header_end - request) + 4 + body_length;
            if (used >= need) break;
        }
    }
    request[used] = '\0';
}

static void write_all(int fd, SSL *ssl, const char *data, size_t size) {
    size_t sent = 0;
    while (sent < size) {
        int count = ssl != NULL ? SSL_write(ssl, data + sent, (int)(size - sent))
                                : (int)send(fd, data + sent, size - sent, MSG_NOSIGNAL);
        if (count <= 0) return;
        sent += (size_t)count;
    }
}

static void serve_one(mock_t *mock, int fd, SSL_CTX *tls_context) {
    SSL *ssl = NULL;
    if (mock->tls) {
        ssl = SSL_new(tls_context);
        SSL_set_fd(ssl, fd);
        if (SSL_accept(ssl) != 1) {   // máy khách từ chối chứng chỉ là chuyện bình thường trong test
            SSL_free(ssl);
            return;
        }
    }
    read_request(fd, ssl, mock->last_request, sizeof(mock->last_request));
    const char *body_start = strstr(mock->last_request, "\r\n\r\n");
    char reply[2048] = "";
    if (mock->make_reply != NULL) mock->make_reply(body_start == NULL ? "" : body_start + 4, reply, sizeof(reply));

    char message[4096];
    if (mock->chunked) {
        size_t half = strlen(reply) / 2;   // chia làm hai chunk để thử việc ghép
        snprintf(message, sizeof(message),
                 "HTTP/1.1 %d X\r\nTransfer-Encoding: chunked\r\nContent-Type: application/json\r\n\r\n"
                 "%zx\r\n%.*s\r\n%zx\r\n%s\r\n0\r\n\r\n",
                 mock->http_status, half, (int)half, reply, strlen(reply) - half, reply + half);
    }
    else {
        snprintf(message, sizeof(message), "HTTP/1.1 %d X\r\nContent-Length: %zu\r\nContent-Type: application/json\r\n\r\n%s",
                 mock->http_status, strlen(reply), reply);
    }
    write_all(fd, ssl, message, strlen(message));
    if (ssl != NULL) {
        SSL_shutdown(ssl);
        SSL_free(ssl);
    }
}

static void *mock_thread(void *argument) {
    mock_t *mock = argument;
    SSL_CTX *tls_context = NULL;
    if (mock->tls) {
        tls_context = SSL_CTX_new(TLS_server_method());
        if (SSL_CTX_use_certificate_file(tls_context, CERT_PATH, SSL_FILETYPE_PEM) != 1
            || SSL_CTX_use_PrivateKey_file(tls_context, KEY_PATH, SSL_FILETYPE_PEM) != 1) {
            printf("máy chủ giả không nạp được chứng chỉ\n");
            exit(1);
        }
    }
    while (!mock->stop) {
        int fd = accept(mock->listen_fd, NULL, NULL);
        if (fd == -1) break;
        if (!mock->stop) serve_one(mock, fd, tls_context);
        close(fd);
    }
    if (tls_context != NULL) SSL_CTX_free(tls_context);
    return NULL;
}

static void mock_start(mock_t *mock, bool tls, reply_fn make_reply) {
    memset(mock, 0, sizeof(*mock));
    mock->tls = tls;
    mock->http_status = 200;
    mock->make_reply = make_reply;
    mock->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(mock->listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in address = { .sin_family = AF_INET, .sin_port = 0 };
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (bind(mock->listen_fd, (struct sockaddr *)&address, sizeof(address)) != 0 || listen(mock->listen_fd, 8) != 0) {
        printf("máy chủ giả không mở được cổng\n");
        exit(1);
    }
    socklen_t length = sizeof(address);
    getsockname(mock->listen_fd, (struct sockaddr *)&address, &length);
    mock->port = ntohs(address.sin_port);
    pthread_create(&mock->thread, NULL, mock_thread, mock);
}

static void mock_stop(mock_t *mock) {
    mock->stop = true;
    int fd = socket(AF_INET, SOCK_STREAM, 0);   // kết nối giả để accept() thoát ra
    struct sockaddr_in address = { .sin_family = AF_INET, .sin_port = htons((uint16_t)mock->port) };
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    connect(fd, (struct sockaddr *)&address, sizeof(address));
    close(fd);
    pthread_join(mock->thread, NULL);
    close(mock->listen_fd);
}

#endif
