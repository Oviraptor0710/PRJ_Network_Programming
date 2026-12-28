#include <errno.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "client_core.h"
#include "codec.h"
#include "framer.h"
#include "protocol.h"
#include "status.h"

#define CONNECT_TIMEOUT_SECONDS 5
#define DEFAULT_HOLD_SECONDS 900

struct cc_client {
    int fd;
    _Atomic bool connected;          // cc_is_connected đọc từ luồng khác mà không cần khóa
    pthread_t receiver;
    bool receiver_started;
    cc_push_fn on_push;
    cc_closed_fn on_closed;
    void *user;

    pthread_mutex_t request_mutex;   // một yêu cầu chờ tại một thời điểm
    pthread_mutex_t send_mutex;      // một luồng gửi tại một thời điểm
    pthread_mutex_t state_mutex;     // bảo vệ mọi trường dưới đây và connected
    pthread_cond_t state_changed;
    int next_request_id;

    // Yêu cầu đang chờ
    bool waiting;
    int waiting_id;
    bool have_head;
    long expected_rows;              // số dòng ROW còn phải nhận kể từ khi có dòng RES; -1: chưa biết
    bool complete;
    cc_response_t pending;

    int hold_seconds;
    int64_t clock_offset;
    bool closed_notified;

    // Để kết nối lại (cc_reconnect)
    char host[256];
    int port;
    char client_name[32];
    char token[TOKEN_HEX_SIZE];      // rỗng: không có phiên để RESUME
    bool reconnecting;
    pthread_t reconnecting_thread;   // chỉ luồng này được gửi yêu cầu khi reconnecting
};

// ---------- Dòng và phản hồi ----------

// Tách một dòng (không có LF) thành trường; line.buffer thuộc về hàm gọi nếu trả true
static bool line_parse(cc_line_t *line, const char *text) {
    line->buffer = strdup(text);
    if (line->buffer == NULL) return false;
    if (codec_split(line->buffer, line->fields, MAX_FIELD_COUNT, &line->count) != STATUS_OK) {
        free(line->buffer);
        line->buffer = NULL;
        line->count = 0;
        return false;
    }
    return true;
}

static void line_free(cc_line_t *line) {
    free(line->buffer);
    line->buffer = NULL;
    line->count = 0;
}

const char *cc_field(const cc_response_t *response, size_t index) {
    size_t position = 4 + index;
    return position < response->head.count ? response->head.fields[position] : "";
}

const char *cc_text(const cc_response_t *response) {
    return response->head.count > 3 ? response->head.fields[3] : "";
}

const char *cc_row_field(const cc_response_t *response, size_t row, size_t index) {
    if (row >= response->row_count) return "";
    size_t position = 2 + index;
    return position < response->rows[row].count ? response->rows[row].fields[position] : "";
}

void cc_response_free(cc_response_t *response) {
    line_free(&response->head);
    for (size_t i = 0; i < response->row_count; i++) line_free(&response->rows[i]);
    free(response->rows);
    response->rows = NULL;
    response->row_count = 0;
    response->code = 0;
}

// ---------- Luồng nhận ----------

static void notify_closed(cc_client_t *client) {
    pthread_mutex_lock(&client->state_mutex);
    bool first = !client->closed_notified;
    client->closed_notified = true;
    client->connected = false;
    pthread_cond_broadcast(&client->state_changed);
    pthread_mutex_unlock(&client->state_mutex);
    if (first && client->on_closed != NULL) client->on_closed(client->user);
}

// Xử lý RES hoặc ROW cho yêu cầu đang chờ (nếu khớp request id). Mọi dòng khác bị bỏ.
static void handle_reply(cc_client_t *client, const char *text, const cc_line_t *line) {
    bool is_res = strcmp(line->fields[0], "RES") == 0;
    if (line->count < 2) return;
    int id = atoi(line->fields[1]);

    pthread_mutex_lock(&client->state_mutex);
    if (!client->waiting || client->waiting_id != id || client->complete) {
        pthread_mutex_unlock(&client->state_mutex);
        return;
    }
    if (is_res && !client->have_head && line->count >= 4) {
        if (line_parse(&client->pending.head, text)) {
            client->have_head = true;
            client->pending.code = atoi(line->fields[2]);
            if (client->pending.code == 101) {
                client->expected_rows = line->count > 4 ? atol(line->fields[4]) : 0;
            }
            else {
                client->expected_rows = 0;
            }
        }
    }
    else if (!is_res && client->have_head && client->expected_rows > 0) {
        cc_line_t *grown = realloc(client->pending.rows, (client->pending.row_count + 1) * sizeof(cc_line_t));
        if (grown != NULL) {
            client->pending.rows = grown;
            if (line_parse(&grown[client->pending.row_count], text)) {
                client->pending.row_count++;
                client->expected_rows--;
            }
        }
    }
    if (client->have_head && client->expected_rows <= 0) {
        client->complete = true;
        pthread_cond_broadcast(&client->state_changed);
    }
    pthread_mutex_unlock(&client->state_mutex);
}

static void handle_line(cc_client_t *client, const char *text) {
    cc_line_t line = { NULL, { NULL }, 0 };
    if (!line_parse(&line, text)) return;   // dòng sai cú pháp: bỏ qua (server không bao giờ gửi)
    if (strcmp(line.fields[0], "PUSH") == 0) {
        // Bị đẩy ra vì đăng nhập ở nơi khác: bỏ token để không tự kết nối lại rồi đẩy ngược kết nối kia
        if (line.count >= 3 && strcmp(line.fields[1], "SESSION") == 0 && strcmp(line.fields[2], "KICKED") == 0) {
            pthread_mutex_lock(&client->state_mutex);
            client->token[0] = '\0';
            pthread_mutex_unlock(&client->state_mutex);
        }
        // Loại tin không biết vẫn đến hàm gọi lại; giao diện tự bỏ qua (protocol.md mục 8)
        if (client->on_push != NULL && line.count >= 2) {
            client->on_push((const char *const *)line.fields, line.count, client->user);
        }
    }
    else if (strcmp(line.fields[0], "RES") == 0 || strcmp(line.fields[0], "ROW") == 0) {
        handle_reply(client, text, &line);
    }
    line_free(&line);
}

static void *receiver_thread(void *argument) {
    cc_client_t *client = argument;
    framer_t framer;
    framer_init(&framer, false);
    char buffer[RECV_BUFFER_SIZE];
    char line[MAX_LINE_SIZE + 1];

    while (1) {
        size_t free_size = framer_free_size(&framer);
        ssize_t count = recv(client->fd, buffer, free_size, 0);
        if (count <= 0) break;
        if (framer_feed(&framer, buffer, (size_t)count) != STATUS_OK) break;
        while (1) {
            size_t length;
            framer_result_t result = framer_next_line(&framer, line, sizeof(line), &length);
            if (result == FRAMER_NEED_MORE_DATA) break;
            if (result == FRAMER_LINE_TOO_LONG) continue;
            handle_line(client, line);
        }
    }
    notify_closed(client);
    return NULL;
}

// ---------- Tạo, kết nối, đóng ----------

cc_client_t *cc_create(cc_push_fn on_push, cc_closed_fn on_closed, void *user) {
    cc_client_t *client = calloc(1, sizeof(*client));
    if (client == NULL) return NULL;
    client->fd = -1;
    client->on_push = on_push;
    client->on_closed = on_closed;
    client->user = user;
    client->next_request_id = 1;
    client->hold_seconds = DEFAULT_HOLD_SECONDS;
    pthread_mutex_init(&client->request_mutex, NULL);
    pthread_mutex_init(&client->send_mutex, NULL);
    pthread_mutex_init(&client->state_mutex, NULL);
    pthread_cond_init(&client->state_changed, NULL);
    return client;
}

static int open_tcp(const char *host, int port) {
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *list = NULL;
    if (getaddrinfo(host, port_text, &hints, &list) != 0) return -1;

    int fd = -1;
    for (struct addrinfo *item = list; item != NULL; item = item->ai_next) {
        fd = socket(item->ai_family, item->ai_socktype, item->ai_protocol);
        if (fd == -1) continue;
        struct timeval timeout = { .tv_sec = CONNECT_TIMEOUT_SECONDS, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));   // giới hạn cả thời gian connect trên Linux
        if (connect(fd, item->ai_addr, item->ai_addrlen) == 0) {
            struct timeval no_timeout = { 0, 0 };
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &no_timeout, sizeof(no_timeout));
            break;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(list);
    return fd;
}

// Bỏ kết nối cũ (đã rớt hoặc im lặng) để mở kết nối mới: đánh thức yêu cầu đang chờ, đợi nó xong rồi mới đóng socket
static void drop_connection(cc_client_t *client) {
    pthread_mutex_lock(&client->state_mutex);
    if (client->fd != -1) shutdown(client->fd, SHUT_RDWR);
    pthread_mutex_unlock(&client->state_mutex);
    pthread_mutex_lock(&client->request_mutex);
    cc_close(client);
    pthread_mutex_unlock(&client->request_mutex);
}

int cc_connect(cc_client_t *client, const char *host, int port, const char *client_name) {
    if (client->connected) return -2;
    drop_connection(client);   // kết nối trước do server đóng: luồng nhận và socket cũ còn chưa được dọn
    if (host != client->host) snprintf(client->host, sizeof(client->host), "%s", host);
    if (client_name != client->client_name) snprintf(client->client_name, sizeof(client->client_name), "%s", client_name);
    client->port = port;
    // send() vào socket đã đóng không được giết cả chương trình: dùng MSG_NOSIGNAL; thêm bỏ qua SIGPIPE cho chắc
    signal(SIGPIPE, SIG_IGN);

    int fd = open_tcp(host, port);
    if (fd == -1) return -1;

    pthread_mutex_lock(&client->state_mutex);
    client->fd = fd;
    client->connected = true;
    client->closed_notified = false;
    pthread_mutex_unlock(&client->state_mutex);
    if (pthread_create(&client->receiver, NULL, receiver_thread, client) != 0) {
        close(fd);
        client->fd = -1;
        client->connected = false;
        return -1;
    }
    client->receiver_started = true;

    const char *args[] = { PROTOCOL_VERSION, client_name };
    cc_response_t response;
    memset(&response, 0, sizeof(response));
    if (cc_request(client, "HELLO", args, 2, &response, CC_REQUEST_TIMEOUT_SECONDS) != 0) {
        cc_close(client);
        return -1;
    }
    int code = response.code;
    if (code == 100) {
        int64_t server_time = atoll(cc_field(&response, 1));
        int hold = atoi(cc_field(&response, 2));
        pthread_mutex_lock(&client->state_mutex);
        client->clock_offset = server_time == 0 ? 0 : server_time - (int64_t)time(NULL);
        if (hold > 0) client->hold_seconds = hold;
        pthread_mutex_unlock(&client->state_mutex);
    }
    cc_response_free(&response);
    if (code != 100) {
        cc_close(client);
        return code;
    }
    return 0;
}

bool cc_has_session(cc_client_t *client) {
    pthread_mutex_lock(&client->state_mutex);
    bool has_session = client->token[0] != '\0';
    pthread_mutex_unlock(&client->state_mutex);
    return has_session;
}

// Một lần thử: kết nối, HELLO rồi RESUME
static cc_reconnect_t try_reconnect(cc_client_t *client, cc_response_t *session) {
    drop_connection(client);
    if (cc_connect(client, client->host, client->port, client->client_name) != 0) return CC_RECONNECT_FAILED;

    char token[TOKEN_HEX_SIZE];
    pthread_mutex_lock(&client->state_mutex);
    memcpy(token, client->token, sizeof(token));
    pthread_mutex_unlock(&client->state_mutex);
    if (token[0] == '\0') return CC_RECONNECT_LOGIN_REQUIRED;

    const char *args[] = { token };
    if (cc_request(client, "RESUME", args, 1, session, CC_REQUEST_TIMEOUT_SECONDS) != 0) return CC_RECONNECT_FAILED;
    if (session->code == 100) return CC_RECONNECT_OK;
    bool is_rejected = session->code == STATUS_SESSION_INVALID;
    cc_response_free(session);
    return is_rejected ? CC_RECONNECT_LOGIN_REQUIRED : CC_RECONNECT_FAILED;
}

cc_reconnect_t cc_reconnect(cc_client_t *client, cc_response_t *session) {
    memset(session, 0, sizeof(*session));
    pthread_mutex_lock(&client->state_mutex);
    client->reconnecting = true;
    client->reconnecting_thread = pthread_self();
    pthread_mutex_unlock(&client->state_mutex);

    cc_reconnect_t result = CC_RECONNECT_FAILED;
    for (int attempt = 0; attempt < CC_RECONNECT_ATTEMPTS && result == CC_RECONNECT_FAILED; attempt++) {
        if (attempt > 0) sleep(CC_RECONNECT_DELAY_SECONDS);
        result = try_reconnect(client, session);
    }

    pthread_mutex_lock(&client->state_mutex);
    client->reconnecting = false;
    pthread_mutex_unlock(&client->state_mutex);
    return result;
}

bool cc_is_connected(const cc_client_t *client) {
    return client->connected;
}

int cc_hold_seconds(cc_client_t *client) {
    pthread_mutex_lock(&client->state_mutex);
    int hold_seconds = client->hold_seconds;
    pthread_mutex_unlock(&client->state_mutex);
    return hold_seconds;
}

int64_t cc_clock_offset(cc_client_t *client) {
    pthread_mutex_lock(&client->state_mutex);
    int64_t clock_offset = client->clock_offset;
    pthread_mutex_unlock(&client->state_mutex);
    return clock_offset;
}

static bool send_all(cc_client_t *client, const char *data, size_t size) {
    pthread_mutex_lock(&client->send_mutex);
    size_t sent = 0;
    bool ok = true;
    while (sent < size) {
        ssize_t count = send(client->fd, data + sent, size - sent, MSG_NOSIGNAL);
        if (count <= 0) {
            ok = false;
            break;
        }
        sent += (size_t)count;
    }
    pthread_mutex_unlock(&client->send_mutex);
    return ok;
}

// Nhớ token sau LOGIN/RESUME, bỏ token sau LOGOUT hoặc khi server từ chối nó. Gọi khi đang giữ state_mutex.
static void remember_session(cc_client_t *client, const char *command, const cc_response_t *response) {
    bool is_resume = strcmp(command, "RESUME") == 0;
    if (response->code == 100 && (is_resume || strcmp(command, "LOGIN") == 0)) {
        snprintf(client->token, sizeof(client->token), "%s", cc_field(response, 3));
    }
    else if ((response->code == 100 && strcmp(command, "LOGOUT") == 0)
             || (is_resume && response->code == STATUS_SESSION_INVALID)) {
        client->token[0] = '\0';
    }
}

int cc_request(cc_client_t *client, const char *command, const char *const args[], size_t arg_count,
               cc_response_t *response, int timeout_seconds) {
    memset(response, 0, sizeof(*response));
    if (arg_count + 2 > MAX_FIELD_COUNT) return -2;

    pthread_mutex_lock(&client->request_mutex);
    pthread_mutex_lock(&client->state_mutex);
    bool is_blocked = client->reconnecting && !pthread_equal(client->reconnecting_thread, pthread_self());
    if (!client->connected || is_blocked) {
        pthread_mutex_unlock(&client->state_mutex);
        pthread_mutex_unlock(&client->request_mutex);
        return -2;
    }
    int id = client->next_request_id;
    client->next_request_id = id == 2147483647 ? 1 : id + 1;
    client->waiting = true;
    client->waiting_id = id;
    client->have_head = false;
    client->complete = false;
    client->expected_rows = -1;
    memset(&client->pending, 0, sizeof(client->pending));
    pthread_mutex_unlock(&client->state_mutex);

    char id_text[REQUEST_ID_SIZE];
    snprintf(id_text, sizeof(id_text), "%d", id);
    const char *fields[MAX_FIELD_COUNT];
    fields[0] = command;
    fields[1] = id_text;
    for (size_t i = 0; i < arg_count; i++) fields[2 + i] = args[i];
    char line[MAX_LINE_SIZE + 1];
    size_t line_length = 0;
    int result = -1;

    if (codec_join(fields, arg_count + 2, line, sizeof(line), &line_length) != STATUS_OK) {
        result = -2;
    }
    else if (send_all(client, line, line_length)) {
        struct timespec deadline;
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += timeout_seconds;
        pthread_mutex_lock(&client->state_mutex);
        while (!client->complete && client->connected) {
            if (pthread_cond_timedwait(&client->state_changed, &client->state_mutex, &deadline) == ETIMEDOUT) break;
        }
        if (client->complete) {
            *response = client->pending;
            memset(&client->pending, 0, sizeof(client->pending));
            remember_session(client, command, response);
            result = 0;
        }
        pthread_mutex_unlock(&client->state_mutex);
    }

    pthread_mutex_lock(&client->state_mutex);
    client->waiting = false;
    cc_response_free(&client->pending);   // phần dở dang nếu quá hạn hoặc mất kết nối
    pthread_mutex_unlock(&client->state_mutex);
    pthread_mutex_unlock(&client->request_mutex);
    return result;
}

void cc_close(cc_client_t *client) {
    pthread_mutex_lock(&client->state_mutex);
    int fd = client->fd;
    bool started = client->receiver_started;
    client->receiver_started = false;
    pthread_mutex_unlock(&client->state_mutex);
    if (fd != -1 && started) {
        shutdown(fd, SHUT_RDWR);   // đánh thức recv() của luồng nhận
        pthread_join(client->receiver, NULL);
    }
    pthread_mutex_lock(&client->state_mutex);
    if (client->fd != -1) {
        close(client->fd);
        client->fd = -1;
    }
    client->connected = false;
    pthread_cond_broadcast(&client->state_changed);
    pthread_mutex_unlock(&client->state_mutex);
}

void cc_destroy(cc_client_t *client) {
    if (client == NULL) return;
    cc_close(client);
    pthread_mutex_destroy(&client->request_mutex);
    pthread_mutex_destroy(&client->send_mutex);
    pthread_mutex_destroy(&client->state_mutex);
    pthread_cond_destroy(&client->state_changed);
    free(client);
}
