#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "discovery.h"
#include "log.h"

#define DATAGRAM_SIZE 128
#define MAX_REQUEST_ID_DIGITS 10

typedef struct {
    int socket;
    int tcp_port;
} responder_t;

size_t discovery_build_reply(const char *request, size_t request_length, int tcp_port, char *reply, size_t reply_size) {
    static const char prefix[] = "DISCOVER|";
    size_t prefix_length = sizeof(prefix) - 1;
    if (request_length <= prefix_length || memcmp(request, prefix, prefix_length) != 0) return 0;

    // Bỏ LF (và CR) cuối; phần còn lại là request id: 1 đến 10 chữ số, không bắt đầu bằng 0
    size_t end = request_length;
    while (end > prefix_length && (request[end - 1] == '\n' || request[end - 1] == '\r')) end--;
    size_t id_length = end - prefix_length;
    if (id_length == 0 || id_length > MAX_REQUEST_ID_DIGITS || request[prefix_length] == '0') return 0;
    for (size_t i = prefix_length; i < end; i++) {
        if (request[i] < '0' || request[i] > '9') return 0;
    }
    int length = snprintf(reply, reply_size, "RES|%.*s|100|OK|%d\n", (int)id_length, request + prefix_length, tcp_port);
    return length < 0 || (size_t)length >= reply_size ? 0 : (size_t)length;
}

static void *responder_thread(void *arg) {
    responder_t *responder = arg;
    int udp_socket = responder->socket;
    int tcp_port = responder->tcp_port;
    free(responder);

    while (1) {
        char request[DATAGRAM_SIZE];
        struct sockaddr_in sender;
        socklen_t sender_length = sizeof(sender);
        ssize_t received = recvfrom(udp_socket, request, sizeof(request), 0, (struct sockaddr *)&sender,
                                    &sender_length);
        if (received <= 0) continue;

        char reply[DATAGRAM_SIZE];
        size_t reply_length = discovery_build_reply(request, (size_t)received, tcp_port, reply, sizeof(reply));
        if (reply_length == 0) continue;
        if (sendto(udp_socket, reply, reply_length, 0, (struct sockaddr *)&sender, sender_length) == -1) {
            log_info("discovery: không trả lời được client");
        }
    }
    return NULL;
}

int discovery_start(int udp_port, int tcp_port) {
    if (udp_port == 0) return 0;

    int udp_socket = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp_socket == -1) {
        perror("discovery socket");
        return -1;
    }
    int enable = 1;
    setsockopt(udp_socket, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));

    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)udp_port);
    address.sin_addr.s_addr = INADDR_ANY;
    if (bind(udp_socket, (struct sockaddr *)&address, sizeof(address)) == -1) {
        perror("discovery bind");
        close(udp_socket);
        return -1;
    }

    responder_t *responder = malloc(sizeof(*responder));
    if (responder == NULL) {
        close(udp_socket);
        return -1;
    }
    responder->socket = udp_socket;
    responder->tcp_port = tcp_port;
    pthread_t thread;
    if (pthread_create(&thread, NULL, responder_thread, responder) != 0) {
        free(responder);
        close(udp_socket);
        return -1;
    }
    pthread_detach(thread);
    log_info("discovery: trả lời tin tìm server ở cổng UDP %d", udp_port);
    return 0;
}
