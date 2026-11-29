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
#define REQUEST_MAX 8192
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
static int read_request(int fd, char *buffer, size_t size)
{
    size_t used = 0;

    while (used < size - 1) {
        ssize_t received = recv(fd, buffer + used, size - 1 - used, 0);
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

static void respond(int fd, const char *status, const char *body)
{
    char response[512];
    int length = snprintf(response, sizeof response,
                          "HTTP/1.1 %s\r\n"
                          "Content-Type: application/json\r\n"
                          "Content-Length: %zu\r\n"
                          "Connection: close\r\n"
                          "\r\n"
                          "%s",
                          status, strlen(body), body);

    if (length > 0 && (size_t)length < sizeof response)
        send_all(fd, response, (size_t)length);
}

static void handle_client(int fd)
{
    char request[REQUEST_MAX];
    char method[8];
    char target[REQUEST_MAX];
    char stamp[32];
    const char *status;
    time_t now = time(NULL);

    if (read_request(fd, request, sizeof request) != 0 ||
        sscanf(request, "%7s %8191s", method, target) != 2)
        return;

    /* Bỏ query string để chữ ký và dữ liệu giao dịch không lọt vào log. */
    target[strcspn(target, "?")] = '\0';

    if (strcmp(target, IPN_PATH) != 0) {
        status = "404 Not Found";
        respond(fd, status, "{\"status\":\"not-found\"}");
    } else if (strcmp(method, "GET") != 0) {
        status = "405 Method Not Allowed";
        respond(fd, status, "{\"status\":\"method-not-allowed\"}");
    } else {
        status = "200 OK";
        respond(fd, status, "{\"status\":\"spike-ok\"}");
    }

    strftime(stamp, sizeof stamp, "%Y-%m-%dT%H:%M:%SZ", gmtime(&now));
    /* Không in đường dẫn lạ: nội dung do bên ngoài gửi vào. */
    printf("%s %s %s -> %s\n", stamp,
           strcmp(method, "GET") == 0 ? "GET" : "OTHER",
           strcmp(target, IPN_PATH) == 0 ? IPN_PATH : "(other)", status);
    fflush(stdout);
}

int main(int argc, char *argv[])
{
    long port = DEFAULT_PORT;
    int listener;
    int reuse = 1;
    struct sockaddr_in address;
    struct timeval timeout = { .tv_sec = 5, .tv_usec = 0 };

    if (argc > 1) {
        char *end;
        port = strtol(argv[1], &end, 10);
        if (*argv[1] == '\0' || *end != '\0' || port < 1 || port > 65535) {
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

    for (;;) {
        int client = accept(listener, NULL, NULL);
        if (client < 0) {
            if (errno != EINTR)
                perror("accept");
            continue;
        }
        /* Một kết nối treo không được chặn server mãi. */
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
        handle_client(client);
        close(client);
    }
}
