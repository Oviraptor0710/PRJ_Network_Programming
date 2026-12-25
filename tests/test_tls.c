#include <arpa/inet.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <openssl/ssl.h>
#include "tls_conn.h"

// Kiểm thử tls_conn (dùng khi gửi email): chỉ chấp nhận chứng chỉ được tin và đúng tên host.
// Máy chủ TLS giả trên 127.0.0.1 với chứng chỉ tự ký. Chạy từ thư mục gốc của dự án: make test

#define CERT_PATH "build/test_tls_cert.pem"
#define KEY_PATH "build/test_tls_key.pem"
#define CONNECTION_COUNT 3   // số lần gọi check_exchange

static int failures = 0;
static int listen_fd;
static char port_text[8];

// Trả lại đúng những gì nhận được. Máy khách từ chối chứng chỉ (SSL_accept lỗi) là chuyện bình thường trong test.
static void *echo_thread(void *argument) {
    SSL_CTX *context = argument;
    for (int i = 0; i < CONNECTION_COUNT; i++) {
        int fd = accept(listen_fd, NULL, NULL);
        SSL *ssl = SSL_new(context);
        SSL_set_fd(ssl, fd);
        char buffer[64];
        if (SSL_accept(ssl) == 1) {
            int count = SSL_read(ssl, buffer, sizeof(buffer));
            if (count > 0) SSL_write(ssl, buffer, count);
            SSL_shutdown(ssl);
        }
        SSL_free(ssl);
        close(fd);
    }
    return NULL;
}

static void check_exchange(const char *name, const char *host, bool expect_accepted) {
    tls_conn_t conn = { .fd = tls_conn_connect_tcp("127.0.0.1", port_text, 3), .context = NULL, .ssl = NULL };
    bool accepted = conn.fd != -1 && tls_conn_start_tls(&conn, host);
    if (accepted) {
        char reply[8] = "";
        accepted = tls_conn_write_all(&conn, "PING", 4) && tls_conn_read(&conn, reply, sizeof(reply)) == 4
                && memcmp(reply, "PING", 4) == 0;
    }
    tls_conn_close(&conn);
    if (accepted != expect_accepted) {
        printf("FAIL %s\n", name);
        failures++;
    }
}

int main(void) {
    mkdir("build", 0755);
    if (system("openssl req -x509 -newkey rsa:2048 -nodes -keyout " KEY_PATH " -out " CERT_PATH
               " -days 2 -subj /CN=localhost -addext subjectAltName=DNS:localhost >/dev/null 2>&1") != 0) {
        printf("FAIL không tạo được chứng chỉ thử (cần lệnh openssl)\n");
        return 1;
    }
    SSL_CTX *context = SSL_CTX_new(TLS_server_method());
    struct sockaddr_in address = { .sin_family = AF_INET, .sin_port = 0 };
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    socklen_t length = sizeof(address);
    listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (SSL_CTX_use_certificate_file(context, CERT_PATH, SSL_FILETYPE_PEM) != 1
        || SSL_CTX_use_PrivateKey_file(context, KEY_PATH, SSL_FILETYPE_PEM) != 1
        || bind(listen_fd, (struct sockaddr *)&address, sizeof(address)) != 0 || listen(listen_fd, 4) != 0
        || getsockname(listen_fd, (struct sockaddr *)&address, &length) != 0) {
        printf("FAIL không mở được máy chủ TLS giả\n");
        return 1;
    }
    snprintf(port_text, sizeof(port_text), "%d", ntohs(address.sin_port));
    pthread_t thread;
    pthread_create(&thread, NULL, echo_thread, context);

    setenv("SSL_CERT_FILE", CERT_PATH, 1);   // tin chứng chỉ tự ký
    check_exchange("chấp nhận chứng chỉ được tin, đúng tên host", "localhost", true);
    check_exchange("từ chối khi chứng chỉ không đúng tên host", "smtp.example.com", false);
    setenv("SSL_CERT_FILE", "/dev/null", 1);
    check_exchange("từ chối chứng chỉ không được tin", "localhost", false);

    pthread_join(thread, NULL);
    close(listen_fd);
    SSL_CTX_free(context);
    printf(failures == 0 ? "test_tls: tất cả đạt\n" : "test_tls: có lỗi\n");
    return failures == 0 ? 0 : 1;
}
