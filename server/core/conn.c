#include <sys/socket.h>
#include <time.h>
#include "conn.h"
#include "log.h"

// Bình thường luồng của client chỉ giữ khóa vài micro giây, nên chờ ngắn là đủ để không mất tin PUSH vô ích.
// Không chờ lâu hơn vì người gọi đang giữ sessions_lock.
#define CONN_PUSH_WAIT_MS 50

void conn_init(conn_t *conn, int socket) {
    conn->socket = socket;
    pthread_mutex_init(&conn->send_mutex, NULL);
}

void conn_destroy(conn_t *conn) {
    pthread_mutex_destroy(&conn->send_mutex);
}

int conn_send(conn_t *conn, const char *data, size_t size) {
    int result = 0;
    size_t sent = 0;
    pthread_mutex_lock(&conn->send_mutex);
    while (sent < size) {
        ssize_t bytes_sent = send(conn->socket, data + sent, size - sent, MSG_NOSIGNAL);
        if (bytes_sent <= 0) {
            result = -1;
            break;
        }
        sent += (size_t)bytes_sent;
    }
    pthread_mutex_unlock(&conn->send_mutex);
    return result;
}

bool conn_try_send(conn_t *conn, const char *line, size_t length) {
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);   // pthread_mutex_timedlock tính theo đồng hồ này
    deadline.tv_nsec += CONN_PUSH_WAIT_MS * 1000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }
    if (pthread_mutex_timedlock(&conn->send_mutex, &deadline) != 0) return false;

    ssize_t bytes_sent = send(conn->socket, line, length, MSG_NOSIGNAL | MSG_DONTWAIT);
    bool is_partial = bytes_sent > 0 && (size_t)bytes_sent < length;
    if (is_partial) {
        // shutdown làm recv của luồng client trả 0, nên luồng đó tự dọn dẹp
        shutdown(conn->socket, SHUT_RDWR);
        log_info("fd=%d chỉ gửi được một phần tin PUSH, ngắt kết nối", conn->socket);
    }
    pthread_mutex_unlock(&conn->send_mutex);
    return bytes_sent >= 0 && !is_partial;
}
