#include <arpa/inet.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "discovery.h"

// Kiểm thử trả lời tin tìm server bằng UDP: soạn phản hồi từ datagram và một vòng gửi/nhận thật qua loopback.
// Chạy từ thư mục gốc của dự án: make test

static int failures = 0;

static void check_true(const char *name, bool condition) {
    if (!condition) {
        printf("FAIL %s\n", name);
        failures++;
    }
}

static void check_text(const char *name, const char *actual, const char *expected) {
    if (strcmp(actual, expected) != 0) {
        printf("FAIL %s: nhận \"%s\", cần \"%s\"\n", name, actual, expected);
        failures++;
    }
}

static void test_reply(void) {
    char reply[64];
    size_t length = discovery_build_reply("DISCOVER|1\n", 11, 5500, reply, sizeof(reply));
    check_true("trả lời DISCOVER hợp lệ", length > 0);
    check_text("nội dung trả lời", reply, "RES|1|100|OK|5500\n");
    check_true("chấp nhận CRLF", discovery_build_reply("DISCOVER|42\r\n", 13, 5500, reply, sizeof(reply)) > 0);
    check_true("bỏ qua gói lạ (không phản xạ)", discovery_build_reply("HELLO|1\n", 8, 5500, reply, sizeof(reply)) == 0);
    check_true("bỏ qua request id sai", discovery_build_reply("DISCOVER|abc\n", 13, 5500, reply, sizeof(reply)) == 0);
    check_true("bỏ qua request id bắt đầu bằng 0", discovery_build_reply("DISCOVER|01\n", 12, 5500, reply, sizeof(reply)) == 0);
    check_true("bỏ qua request id quá dài", discovery_build_reply("DISCOVER|123456789012\n", 22, 5500, reply, sizeof(reply)) == 0);
    check_true("bỏ qua gói thiếu request id", discovery_build_reply("DISCOVER|\n", 10, 5500, reply, sizeof(reply)) == 0);
    check_true("bộ đệm phản hồi nhỏ", discovery_build_reply("DISCOVER|1\n", 11, 5500, reply, 5) == 0);
}

// Gửi một datagram tới 127.0.0.1:port và chờ phản hồi tối đa timeout_ms; trả số byte nhận được (0 nếu hết hạn)
static ssize_t exchange(int port, const char *request, char *reply, size_t reply_size, int timeout_ms) {
    int udp_socket = socket(AF_INET, SOCK_DGRAM, 0);
    struct timeval timeout = { .tv_sec = timeout_ms / 1000, .tv_usec = (timeout_ms % 1000) * 1000 };
    setsockopt(udp_socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    struct sockaddr_in target = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    inet_pton(AF_INET, "127.0.0.1", &target.sin_addr);
    sendto(udp_socket, request, strlen(request), 0, (struct sockaddr *)&target, sizeof(target));
    ssize_t count = recvfrom(udp_socket, reply, reply_size - 1, 0, NULL, NULL);
    close(udp_socket);
    if (count < 0) return 0;
    reply[count] = '\0';
    return count;
}

static void test_roundtrip(void) {
    if (discovery_start(45680, 5599) != 0) {
        printf("FAIL không mở được cổng UDP thử\n");
        failures++;
        return;
    }
    char reply[64];
    check_true("có phản hồi cho DISCOVER", exchange(45680, "DISCOVER|7\n", reply, sizeof(reply), 1000) > 0);
    check_text("phản hồi báo cổng TCP", reply, "RES|7|100|OK|5599\n");
    check_true("gói lạ không được trả lời", exchange(45680, "HELLO|1\n", reply, sizeof(reply), 300) == 0);
    check_true("cổng 0 tắt discovery", discovery_start(0, 5599) == 0);
}

int main(void) {
    test_reply();
    test_roundtrip();
    if (failures == 0) printf("test_discovery: tất cả đạt\n");
    return failures == 0 ? 0 : 1;
}
