#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "http.h"
#include "log.h"

#define LISTEN_BACKLOG 128
#define MAX_HTTP_CONNECTIONS 128         // request đang xử lý cùng lúc; mỗi IPN có thể phải chờ lượt ghi database
#define REQUEST_BUFFER_SIZE 8192         // request-line và header; IPN dài khoảng 700 byte
#define RECEIVE_TIMEOUT_SECONDS 5        // client chậm không giữ luồng quá lâu
#define PATH_SIZE 256
#define QUERY_SIZE 4096

typedef struct {
    int listener;
    http_handler_t handler;
} acceptor_t;

typedef struct {
    int socket;
    http_handler_t handler;
} request_arg_t;

static int active_requests = 0;
static pthread_mutex_t active_requests_mutex = PTHREAD_MUTEX_INITIALIZER;

static bool reserve_slot(void) {
    bool reserved = false;
    pthread_mutex_lock(&active_requests_mutex);
    if (active_requests < MAX_HTTP_CONNECTIONS) {
        active_requests++;
        reserved = true;
    }
    pthread_mutex_unlock(&active_requests_mutex);
    return reserved;
}

static void release_slot(void) {
    pthread_mutex_lock(&active_requests_mutex);
    active_requests--;
    pthread_mutex_unlock(&active_requests_mutex);
}

bool http_parse_request_line(const char *line, char *path, size_t path_size, char *query, size_t query_size) {
    if (strncmp(line, "GET ", 4) != 0) return false;
    const char *target = line + 4;
    size_t target_length = strcspn(target, " \r\n");
    if (target_length == 0 || target[0] != '/') return false;
    // Phần sau target phải là " HTTP/1.x"
    if (strncmp(target + target_length, " HTTP/1.", 8) != 0) return false;

    size_t path_length = strcspn(target, "?");
    if (path_length > target_length) path_length = target_length;
    if (path_length + 1 > path_size) return false;
    memcpy(path, target, path_length);
    path[path_length] = '\0';

    query[0] = '\0';
    if (path_length < target_length) {
        size_t query_length = target_length - path_length - 1;
        if (query_length + 1 > query_size) return false;
        memcpy(query, target + path_length + 1, query_length);
        query[query_length] = '\0';
    }
    return true;
}

static const char *reason_phrase(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 414: return "URI Too Long";
        case 503: return "Service Unavailable";
        default: return "Internal Server Error";
    }
}

// Gửi đủ size byte (send có thể gửi thiếu); false nếu socket lỗi
static bool send_all(int socket, const char *data, size_t size) {
    size_t sent = 0;
    while (sent < size) {
        ssize_t count = send(socket, data + sent, size - sent, MSG_NOSIGNAL);
        if (count <= 0) return false;
        sent += (size_t)count;
    }
    return true;
}

static void send_response(int socket, int status, const char *content_type, const char *body) {
    char header[256];
    size_t body_length = strlen(body);
    int header_length = snprintf(header, sizeof(header),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
        status, reason_phrase(status), content_type, body_length);
    if (header_length < 0 || (size_t)header_length >= sizeof(header)) return;
    if (!send_all(socket, header, (size_t)header_length)) return;
    send_all(socket, body, body_length);
}

// Đọc đến hết header (CRLF CRLF) hoặc đầy bộ đệm. Trả số byte đã đọc, -1 nếu lỗi/quá hạn trước khi đủ header,
// -2 nếu header dài hơn bộ đệm.
static ssize_t read_request_head(int socket, char *buffer, size_t size) {
    size_t used = 0;
    while (used + 1 < size) {
        ssize_t count = recv(socket, buffer + used, size - 1 - used, 0);
        if (count <= 0) return -1;
        used += (size_t)count;
        buffer[used] = '\0';
        if (strstr(buffer, "\r\n\r\n") != NULL || strstr(buffer, "\n\n") != NULL) return (ssize_t)used;
    }
    return -2;
}

static void *request_thread(void *arg) {
    request_arg_t *request = arg;
    int client = request->socket;
    http_handler_t handler = request->handler;
    free(request);

    struct timeval timeout = { .tv_sec = RECEIVE_TIMEOUT_SECONDS, .tv_usec = 0 };
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

    char buffer[REQUEST_BUFFER_SIZE];
    ssize_t head = read_request_head(client, buffer, sizeof(buffer));
    if (head == -2) {
        send_response(client, 414, "text/plain", "Request too long");
    }
    else if (head > 0) {
        char path[PATH_SIZE], query[QUERY_SIZE];
        if (strncmp(buffer, "GET ", 4) != 0) {
            send_response(client, 405, "text/plain", "Only GET is supported");
        }
        else if (!http_parse_request_line(buffer, path, sizeof(path), query, sizeof(query))) {
            send_response(client, 400, "text/plain", "Bad request");
        }
        else {
            http_response_t *response = malloc(sizeof(*response));
            if (response == NULL) {
                send_response(client, 503, "text/plain", "Out of memory");
            }
            else {
                response->status = 404;
                response->content_type = "text/plain";
                snprintf(response->body, sizeof(response->body), "Not found");
                log_info("http: GET %s", path);
                handler(path, query, response);
                send_response(client, response->status, response->content_type, response->body);
                free(response);
            }
        }
    }
    close(client);
    release_slot();
    return NULL;
}

static void *accept_thread(void *arg) {
    acceptor_t *acceptor = arg;
    int listener = acceptor->listener;
    http_handler_t handler = acceptor->handler;
    free(acceptor);

    while (1) {
        int client = accept(listener, NULL, NULL);
        if (client == -1) {
            if (errno != EINTR && errno != ECONNABORTED) usleep(100000);   // hết fd thì accept lỗi liên tục
            continue;
        }
        if (!reserve_slot()) {
            send_response(client, 503, "text/plain", "Busy");
            close(client);
            continue;
        }
        request_arg_t *request = malloc(sizeof(*request));
        if (request == NULL) {
            release_slot();
            close(client);
            continue;
        }
        request->socket = client;
        request->handler = handler;

        pthread_t thread;
        if (pthread_create(&thread, NULL, request_thread, request) != 0) {
            free(request);
            release_slot();
            close(client);
            continue;
        }
        pthread_detach(thread);
    }
    return NULL;
}

int http_start(int port, http_handler_t handler) {
    if (port == 0) return 0;

    int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == -1) {
        perror("http socket");
        return -1;
    }
    int enable = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));

    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)port);
    address.sin_addr.s_addr = INADDR_ANY;
    if (bind(listener, (struct sockaddr *)&address, sizeof(address)) == -1 || listen(listener, LISTEN_BACKLOG) == -1) {
        perror("http bind/listen");
        close(listener);
        return -1;
    }

    acceptor_t *acceptor = malloc(sizeof(*acceptor));
    if (acceptor == NULL) {
        close(listener);
        return -1;
    }
    acceptor->listener = listener;
    acceptor->handler = handler;
    pthread_t thread;
    if (pthread_create(&thread, NULL, accept_thread, acceptor) != 0) {
        free(acceptor);
        close(listener);
        return -1;
    }
    pthread_detach(thread);
    log_info("http: nhận IPN và Return URL ở cổng %d", port);
    return 0;
}
