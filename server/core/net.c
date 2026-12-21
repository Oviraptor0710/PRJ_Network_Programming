#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <pthread.h>
#include "log.h"
#include "net.h"
#include "size_limits.h"
#include "status.h"

#define LISTEN_BACKLOG 64

static int active_clients = 0;
static pthread_mutex_t active_clients_mutex = PTHREAD_MUTEX_INITIALIZER;

int net_send_all(int socket, const char *data, size_t size) {
    size_t sent = 0;
    while (sent < size) {
        ssize_t bytes_sent = send(socket, data + sent, size - sent, MSG_NOSIGNAL);
        if (bytes_sent <= 0) return -1;
        sent += (size_t)bytes_sent;
    }
    return 0;
}

// Giữ một chỗ cho client mới. Trả false nếu đã đủ max_clients.
static bool reserve_slot(int max_clients) {
    bool reserved = false;
    pthread_mutex_lock(&active_clients_mutex);
    if (active_clients < max_clients) {
        active_clients++;
        reserved = true;
    }
    pthread_mutex_unlock(&active_clients_mutex);
    return reserved;
}

static void release_slot(void) {
    pthread_mutex_lock(&active_clients_mutex);
    active_clients--;
    pthread_mutex_unlock(&active_clients_mutex);
}

static void *client_thread(void *arg) {
    int client_socket = *(int*)arg;
    free(arg);
    handle_client(client_socket);
    close(client_socket);
    release_slot();
    return NULL;
}

// Gửi 903 rồi đóng. Gửi ngoài vùng khóa để client chậm không chặn luồng khác.
static void reject_full(int client_socket) {
    char message[STATUS_TEXT_SIZE + 32];
    int length = snprintf(message, sizeof(message), "RES|0|%d|%s\n",
                          STATUS_SERVER_FULL, "Server da du so client toi da");
    log_info("fd=%d SEND RES|0|%d|%s (đủ số client tối đa, đóng kết nối)", client_socket, STATUS_SERVER_FULL, "Server da du so client toi da");
    net_send_all(client_socket, message, (size_t)length);
    close(client_socket);
}

int net_serve(int port, int max_clients) {
    int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == -1) {
        perror("socket");
        return -1;
    }

    int enable = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(listener, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        perror("bind");
        close(listener);
        return -1;
    }
    if (listen(listener, LISTEN_BACKLOG) == -1) {
        perror("listen");
        close(listener);
        return -1;
    }

    while (1) {
        int client_socket = accept(listener, NULL, NULL);
        if (client_socket == -1) {
            perror("accept");
            // Hết file descriptor thì accept lỗi liên tục; nghỉ để khỏi chiếm CPU
            if (errno != EINTR && errno != ECONNABORTED) usleep(100000);
            continue;
        }

        if (!reserve_slot(max_clients)) {
            reject_full(client_socket);
            continue;
        }

        int *arg = malloc(sizeof(int));
        if (arg == NULL) {
            release_slot();
            close(client_socket);
            continue;
        }
        *arg = client_socket;

        pthread_t thread;
        if (pthread_create(&thread, NULL, client_thread, arg) != 0) {
            free(arg);
            release_slot();
            close(client_socket);
            continue;
        }
        pthread_detach(thread);
    }
}
