#include <arpa/inet.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "client_core.h"
#include "codec.h"
#include "status.h"

// ---------- UDP discovery ----------

int cc_discover(const char *broadcast_address, int udp_port, int timeout_ms, char *host, size_t host_size,
                int *tcp_port) {
    int udp_socket = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp_socket == -1) return -1;
    int enable = 1;
    setsockopt(udp_socket, SOL_SOCKET, SO_BROADCAST, &enable, sizeof(enable));

    struct sockaddr_in target;
    memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_port = htons((uint16_t)udp_port);
    if (inet_pton(AF_INET, broadcast_address == NULL ? "255.255.255.255" : broadcast_address, &target.sin_addr) != 1) {
        close(udp_socket);
        return -1;
    }

    static const char request[] = "DISCOVER|1\n";
    if (sendto(udp_socket, request, sizeof(request) - 1, 0, (struct sockaddr *)&target, sizeof(target)) == -1) {
        close(udp_socket);
        return -1;
    }

    int result = -1;
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    while (1) {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed_ms = (now.tv_sec - start.tv_sec) * 1000 + (now.tv_nsec - start.tv_nsec) / 1000000;
        if (elapsed_ms >= timeout_ms) break;
        long remaining_ms = timeout_ms - elapsed_ms;

        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(udp_socket, &readable);
        struct timeval timeout = { .tv_sec = remaining_ms / 1000, .tv_usec = (remaining_ms % 1000) * 1000 };
        if (select(udp_socket + 1, &readable, NULL, NULL, &timeout) <= 0) break;

        char reply[128];
        struct sockaddr_in sender;
        socklen_t sender_length = sizeof(sender);
        ssize_t count = recvfrom(udp_socket, reply, sizeof(reply) - 1, 0, (struct sockaddr *)&sender, &sender_length);
        if (count <= 0) continue;
        reply[count] = '\0';

        char *fields[MAX_FIELD_COUNT];
        size_t field_count = 0;
        if (codec_split(reply, fields, MAX_FIELD_COUNT, &field_count) != STATUS_OK) continue;
        // Chỉ nhận đúng dạng RES|1|100|OK|<cổng>; gói khác trên cùng cổng UDP thì bỏ qua
        bool valid = field_count >= 5 && strcmp(fields[0], "RES") == 0 && strcmp(fields[1], "1") == 0
                  && strcmp(fields[2], "100") == 0 && atoi(fields[4]) > 0 && atoi(fields[4]) <= 65535;
        if (valid) {
            *tcp_port = atoi(fields[4]);
            inet_ntop(AF_INET, &sender.sin_addr, host, (socklen_t)host_size);
            result = 0;
            break;
        }
    }
    close(udp_socket);
    return result;
}

