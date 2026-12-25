/*
 * Spike: kiểm tra đường đi HTTPS công khai -> tunnel -> chương trình C.
 * Không phải IPN handler thật: không đọc, không xác minh dữ liệu thanh toán.
 */
#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_PORT 8080
#define MAX_REQUEST_SIZE 8192
#define IPN_PATH "/vnpay/ipn"

/* send() có thể chỉ gửi một phần, nên lặp đến khi hết. */
static int send_all(int fd, const char *data, size_t length)
{
    while (length > 0) {
        ssize_t sent = send(fd, data, length, 0);
        if (sent < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        data += sent;
        length -= (size_t)sent;
    }
    return 0;
}

/* Đọc đến hết phần header (\r\n\r\n); TCP có thể chia request thành nhiều gói. */
static int read_request_headers(int client_fd, char *buffer, size_t buffer_size)
{
    size_t used = 0;

    while (used < buffer_size - 1) {
        ssize_t received = recv(client_fd, buffer + used, buffer_size - 1 - used, 0);
        if (received < 0 && errno == EINTR)
            continue;
        if (received <= 0)
            return -1;
        used += (size_t)received;
        buffer[used] = '\0';
        if (strstr(buffer, "\r\n\r\n") != NULL)
            return 0;
    }
    return -1;
}

static void send_json_response(int client_fd, const char *status_line, const char *body)
{
    char response[512];
    int response_length = snprintf(response, sizeof response,
                          "HTTP/1.1 %s\r\n"
                          "Content-Type: application/json\r\n"
                          "Content-Length: %zu\r\n"
                          "Connection: close\r\n"
                          "\r\n"
                          "%s",
                          status_line, strlen(body), body);

    if (response_length > 0 && (size_t)response_length < sizeof response)
        send_all(client_fd, response, (size_t)response_length);
}

static void handle_client(int client_fd)
{
    char request[MAX_REQUEST_SIZE];
    char method[8];
    char target[MAX_REQUEST_SIZE];
    char timestamp[32];
    const char *status_line;
    time_t now = time(NULL);

    if (read_request_headers(client_fd, request, sizeof request) != 0 ||
        sscanf(request, "%7s %8191s", method, target) != 2)
        return;

    /* Bỏ query string để chữ ký và dữ liệu giao dịch không lọt vào log. */
    target[strcspn(target, "?")] = '\0';

    if (strcmp(target, IPN_PATH) != 0) {
        status_line = "404 Not Found";
        send_json_response(client_fd, status_line, "{\"status\":\"not-found\"}");
    } else if (strcmp(method, "GET") != 0) {
        status_line = "405 Method Not Allowed";
        send_json_response(client_fd, status_line, "{\"status\":\"method-not-allowed\"}");
    } else {
        status_line = "200 OK";
        send_json_response(client_fd, status_line, "{\"status\":\"spike-ok\"}");
    }

    strftime(timestamp, sizeof timestamp, "%Y-%m-%dT%H:%M:%SZ", gmtime(&now));
    /* Không in đường dẫn lạ: nội dung do bên ngoài gửi vào. */
    printf("%s %s %s -> %s\n", timestamp,
           strcmp(method, "GET") == 0 ? "GET" : "OTHER",
           strcmp(target, IPN_PATH) == 0 ? IPN_PATH : "(other)", status_line);
    fflush(stdout);
}

int main(int argc, char *argv[])
{
    long port = DEFAULT_PORT;
    int listener;
    int reuse = 1;
    struct sockaddr_in address;
    struct timeval receive_timeout = { .tv_sec = 5, .tv_usec = 0 };

    if (argc > 1) {
        char *end_ptr;
        port = strtol(argv[1], &end_ptr, 10);
        if (*argv[1] == '\0' || *end_ptr != '\0' || port < 1 || port > 65535) {
            fprintf(stderr, "Usage: %s [port]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }

    signal(SIGPIPE, SIG_IGN);

    listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);

    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* chỉ tunnel cục bộ */
    address.sin_port = htons((uint16_t)port);

    if (bind(listener, (struct sockaddr *)&address, sizeof address) < 0 ||
        listen(listener, 16) < 0) {
        perror("bind/listen");
        close(listener);
        return EXIT_FAILURE;
    }

    printf("Listening on 127.0.0.1:%ld, path %s\n", port, IPN_PATH);
    fflush(stdout);

    while (1) {
        int client_fd = accept(listener, NULL, NULL);
        if (client_fd < 0) {
            if (errno != EINTR)
                perror("accept");
            continue;
        }
        /* Một kết nối treo không được chặn server mãi. */
        setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &receive_timeout, sizeof receive_timeout);
        handle_client(client_fd);
        close(client_fd);
    }
}
