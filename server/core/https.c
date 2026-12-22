#define _GNU_SOURCE   // strcasestr
#include <errno.h>
#include <netdb.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "https.h"
#include "log.h"

#define HOST_SIZE 256
#define PORT_SIZE 8
#define PATH_SIZE 1024
#define REQUEST_SIZE 4096
#define RAW_RESPONSE_SIZE 16384   // header + thân phản hồi; querydr trả dưới 1 KB

typedef struct {
    char host[HOST_SIZE];
    char port[PORT_SIZE];
    char path[PATH_SIZE];
} parsed_url_t;

// Một kết nối đang mở
typedef struct {
    int fd;
} connection_t;

// ---------- Phân tích url ----------

static bool is_all_digits(const char *text) {
    if (*text == '\0') return false;
    for (; *text != '\0'; text++) {
        if (*text < '0' || *text > '9') return false;
    }
    return true;
}

// Chỉ nhận http:// (https:// chưa hỗ trợ) với host là tên hoặc IPv4; không hỗ trợ user:pass@ và IPv6 dạng [::1]
static status_t parse_url(const char *url, parsed_url_t *parsed) {
    const char *rest;
    const char *default_port;
    if (strncmp(url, "http://", 7) == 0) {
        rest = url + 7;
        default_port = "80";
    }
    else {
        return STATUS_INVALID_VALUE;
    }

    size_t authority_length = strcspn(rest, "/");
    if (authority_length == 0 || authority_length >= HOST_SIZE + PORT_SIZE) return STATUS_INVALID_VALUE;
    char authority[HOST_SIZE + PORT_SIZE];
    memcpy(authority, rest, authority_length);
    authority[authority_length] = '\0';
    if (strpbrk(authority, "@[]") != NULL) return STATUS_INVALID_VALUE;

    char *colon = strchr(authority, ':');
    if (colon != NULL) {
        *colon = '\0';
        if (!is_all_digits(colon + 1) || strlen(colon + 1) >= PORT_SIZE) return STATUS_INVALID_VALUE;
        snprintf(parsed->port, sizeof(parsed->port), "%s", colon + 1);
    }
    else {
        snprintf(parsed->port, sizeof(parsed->port), "%s", default_port);
    }
    size_t host_length = strlen(authority);
    if (host_length == 0 || host_length >= HOST_SIZE) return STATUS_INVALID_VALUE;
    memcpy(parsed->host, authority, host_length + 1);

    const char *path = rest + authority_length;
    int written = snprintf(parsed->path, sizeof(parsed->path), "%s", *path == '\0' ? "/" : path);
    if (written < 0 || (size_t)written >= sizeof(parsed->path)) return STATUS_INVALID_VALUE;
    return STATUS_OK;
}

// ---------- Kết nối ----------

static void set_timeouts(int fd, int timeout_seconds) {
    struct timeval timeout = { .tv_sec = timeout_seconds, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
}

// Thử lần lượt từng địa chỉ getaddrinfo trả về. Trả socket đã connect, hoặc -1.
static int connect_tcp(const char *host, const char *port, int timeout_seconds) {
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

static void connection_close(connection_t *conn) {
    if (conn->fd != -1) close(conn->fd);
}

// Gửi hết data; trả false nếu lỗi hoặc quá hạn
static bool connection_write_all(connection_t *conn, const char *data, size_t size) {
    size_t sent = 0;
    while (sent < size) {
        ssize_t written = send(conn->fd, data + sent, size - sent, MSG_NOSIGNAL);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return false;
        sent += (size_t)written;
    }
    return true;
}

// Đọc một đoạn. Trả số byte (> 0), 0 khi bên kia đóng bình thường, -1 khi lỗi hoặc quá hạn.
static ssize_t connection_read(connection_t *conn, char *buffer, size_t size) {
    for (;;) {
        ssize_t count = recv(conn->fd, buffer, size, 0);
        if (count < 0 && errno == EINTR) continue;
        return count;
    }
}

// ---------- Đọc phản hồi HTTP ----------

// Đọc đến khi bên kia đóng (request gửi Connection: close nên hết thân phản hồi = đóng kết nối).
static status_t read_until_close(connection_t *conn, char *raw, size_t raw_size, size_t *raw_length) {
    size_t used = 0;
    for (;;) {
        if (used + 1 >= raw_size) return STATUS_TRUNCATED;
        ssize_t count = connection_read(conn, raw + used, raw_size - 1 - used);
        if (count < 0) {
            log_info("https: đọc phản hồi lỗi hoặc quá hạn");
            return STATUS_GATEWAY_UNAVAILABLE;
        }
        if (count == 0) break;
        used += (size_t)count;
    }
    raw[used] = '\0';
    *raw_length = used;
    return STATUS_OK;
}

// raw là toàn bộ phản hồi (header + thân), đã kết thúc bằng '\0'. Ghi thân vào response nếu mã HTTP là 2xx.
static status_t extract_body(char *raw, size_t raw_length, char *response, size_t response_size) {
    int http_code = 0;
    if (sscanf(raw, "HTTP/%*d.%*d %d", &http_code) != 1) {
        log_info("https: phản hồi không phải HTTP");
        return STATUS_GATEWAY_UNAVAILABLE;
    }
    if (http_code < 200 || http_code > 299) {
        log_info("https: máy chủ trả mã HTTP %d", http_code);
        return STATUS_GATEWAY_UNAVAILABLE;
    }

    char *header_end = strstr(raw, "\r\n\r\n");
    if (header_end == NULL) return STATUS_GATEWAY_UNAVAILABLE;
    *header_end = '\0';   // để tìm header chỉ trong phần header
    const char *body = header_end + 4;
    size_t body_length = raw_length - (size_t)(body - raw);
    if (body_length + 1 > response_size) return STATUS_TRUNCATED;
    memcpy(response, body, body_length);
    response[body_length] = '\0';
    return STATUS_OK;
}

// ---------- Hàm công khai ----------

static status_t exchange(const parsed_url_t *url, const char *content_type, const char *body, int timeout_seconds,
                         char *response, size_t response_size) {
    char request[REQUEST_SIZE];
    int request_length = snprintf(request, sizeof(request),
        "POST %s HTTP/1.1\r\n"
        "Host: %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Accept: application/json\r\n"
        "Connection: close\r\n"
        "\r\n"
        "%s", url->path, url->host, content_type, strlen(body), body);
    if (request_length < 0 || (size_t)request_length >= sizeof(request)) return STATUS_TRUNCATED;

    connection_t conn = { .fd = connect_tcp(url->host, url->port, timeout_seconds) };
    if (conn.fd == -1) return STATUS_GATEWAY_UNAVAILABLE;

    status_t status = STATUS_GATEWAY_UNAVAILABLE;
    char *raw = malloc(RAW_RESPONSE_SIZE);
    if (raw == NULL) {
        connection_close(&conn);
        return STATUS_OUT_OF_MEMORY;
    }
    size_t raw_length = 0;
    if (!connection_write_all(&conn, request, (size_t)request_length)) {
        log_info("https: gửi request lỗi hoặc quá hạn");
        goto done;
    }
    status = read_until_close(&conn, raw, RAW_RESPONSE_SIZE, &raw_length);
    if (status == STATUS_OK) status = extract_body(raw, raw_length, response, response_size);
done:
    free(raw);
    connection_close(&conn);
    return status;
}

status_t https_post(const char *url, const char *content_type, const char *body, int timeout_seconds,
                    char *response, size_t response_size) {
    if (url == NULL || content_type == NULL || body == NULL || response == NULL || response_size == 0
        || timeout_seconds <= 0) {
        return STATUS_INVALID_VALUE;
    }
    response[0] = '\0';
    parsed_url_t parsed;
    status_t status = parse_url(url, &parsed);
    if (status != STATUS_OK) return status;

    status = exchange(&parsed, content_type, body, timeout_seconds, response, response_size);

    return status;
}
