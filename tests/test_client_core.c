#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "client_core.h"
#include "discovery.h"

// Kiểm thử client_core: định dạng giờ, tiền, vé HTML, tự kết nối lại (cc_reconnect) và cc_discover với server UDP thật (discovery_start) qua loopback.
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

static void test_format(void) {
    char out[64];
    cc_format_time("1700000000", out, sizeof(out));
    check_text("giờ Unix theo GMT+7", out, "15/11/2023 05:13");
    cc_format_time("abc", out, sizeof(out));
    check_text("không phải số thì giữ nguyên", out, "abc");
    cc_format_money("1250000", out, sizeof(out));
    check_text("tiền có dấu chấm ngăn nhóm", out, "1.250.000 đ");
    cc_format_money("500", out, sizeof(out));
    check_text("tiền dưới nghìn", out, "500 đ");
    cc_format_money("0", out, sizeof(out));
    check_text("tiền bằng không", out, "0 đ");
}

// Dựng phản hồi TICKET giả từ một dòng RES
static void make_ticket(cc_response_t *response, const char *name) {
    char line[512];
    snprintf(line, sizeof(line), "RES|5|100|OK|7380000000001|K7Q2MX|%s|001204000123|Vietjet Air|VJ123|HAN|SGN|1700000000|"
             "1700007800|12A|ECONOMY|1250000|ISSUED|1699990000", name);
    memset(response, 0, sizeof(*response));
    response->head.buffer = strdup(line);
    char *cursor = response->head.buffer;
    response->head.count = 0;
    while (1) {
        response->head.fields[response->head.count++] = cursor;
        char *separator = strchr(cursor, '|');
        if (separator == NULL) break;
        *separator = '\0';
        cursor = separator + 1;
    }
    response->code = 100;
}

static void test_ticket_html(void) {
    cc_response_t response;
    make_ticket(&response, "Nguyễn <Văn> & An");
    char html[8192];
    check_true("dựng HTML", cc_ticket_to_html(&response, html, sizeof(html)) == 0);
    check_true("có số vé", strstr(html, "7380000000001") != NULL);
    check_true("có giờ đi theo giờ Việt Nam", strstr(html, "15/11/2023 05:13") != NULL);
    check_true("có giá có định dạng", strstr(html, "1.250.000 đ") != NULL);
    check_true("thoát ký tự HTML trong tên", strstr(html, "Nguyễn &lt;Văn&gt; &amp; An") != NULL);
    check_true("không để lọt thẻ trong tên", strstr(html, "<Văn>") == NULL);
    check_true("bộ đệm nhỏ bị từ chối", cc_ticket_to_html(&response, html, 100) == -1);
    response.code = 223;
    check_true("phản hồi lỗi không dựng được vé", cc_ticket_to_html(&response, html, sizeof(html)) == -1);
    free(response.head.buffer);
}

// Server UDP thật (thread của discovery_start) và cc_discover qua loopback
static void test_discovery_roundtrip(void) {
    if (discovery_start(45678, 5599) != 0) {
        printf("FAIL không mở được cổng UDP thử\n");
        failures++;
        return;
    }
    char host[64] = "";
    int port = 0;
    check_true("cc_discover tìm thấy server", cc_discover("127.0.0.1", 45678, 1000, host, sizeof(host), &port) == 0);
    check_text("địa chỉ server", host, "127.0.0.1");
    check_true("cổng TCP server báo", port == 5599);
    check_true("không có ai trả lời thì thất bại", cc_discover("127.0.0.1", 45679, 300, host, sizeof(host), &port) == -1);
}

// ---------- Tự kết nối lại: server giả trả lời theo kịch bản rồi ngắt kết nối ----------

// Mỗi phần tử là một kết nối: ngắt ngay sau khi trả lời lệnh thứ command_count (0: ngắt ngay khi vừa accept)
typedef struct {
    int command_count;
    const char *resume_reply;        // phần sau "RES|<id>|" cho LOGIN và RESUME
} fake_connection_t;

static const fake_connection_t SCRIPT[] = {
    { 2, "100|OK|7|hien|0|aaaa" },          // HELLO, LOGIN rồi rớt
    { 0, "" },                              // lần thử đầu: rớt ngay, client phải thử tiếp
    { 2, "100|OK|7|hien|0|bbbb" },          // HELLO, RESUME được, rồi rớt lần nữa
    { 2, "205|Phiên không hợp lệ" },        // server không nhận token nữa
};
#define SCRIPT_LENGTH (sizeof(SCRIPT) / sizeof(SCRIPT[0]))

static char tokens_received[SCRIPT_LENGTH][40];   // đọc sau khi join luồng server giả

static void *fake_server(void *argument) {
    int listener = *(int *)argument;
    for (size_t i = 0; i < SCRIPT_LENGTH; i++) {
        int client_socket = accept(listener, NULL, NULL);
        if (client_socket == -1) break;
        char buffer[512];
        size_t used = 0;
        for (int answered = 0; answered < SCRIPT[i].command_count;) {
            ssize_t bytes_recv = recv(client_socket, buffer + used, sizeof(buffer) - 1 - used, 0);
            if (bytes_recv <= 0) break;
            used += (size_t)bytes_recv;
            buffer[used] = '\0';
            if (strchr(buffer, '\n') == NULL) continue;
            char command[16], id[16], argument_text[40] = "";
            sscanf(buffer, "%15[^|]|%15[^|\n]|%39[^|\n]", command, id, argument_text);
            bool is_hello = strcmp(command, "HELLO") == 0;
            if (strcmp(command, "RESUME") == 0) snprintf(tokens_received[i], sizeof(tokens_received[i]), "%s", argument_text);
            char reply[256];
            snprintf(reply, sizeof(reply), "RES|%s|%s\n", id, is_hello ? "100|OK|1.0|0|900" : SCRIPT[i].resume_reply);
            send(client_socket, reply, strlen(reply), MSG_NOSIGNAL);
            used = 0;
            answered++;
        }
        close(client_socket);
    }
    return NULL;
}

static void wait_closed(cc_client_t *client) {
    for (int i = 0; i < 100 && cc_is_connected(client); i++) usleep(20000);
}

static void test_reconnect(void) {
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t addr_len = sizeof(addr);
    if (bind(listener, (struct sockaddr*)&addr, sizeof(addr)) == -1 || listen(listener, 5) == -1
        || getsockname(listener, (struct sockaddr*)&addr, &addr_len) == -1) {
        printf("FAIL không mở được server giả\n");
        failures++;
        return;
    }
    pthread_t thread;
    pthread_create(&thread, NULL, fake_server, &listener);

    cc_client_t *client = cc_create(NULL, NULL, NULL);
    cc_response_t response;
    check_true("kết nối server giả", cc_connect(client, "127.0.0.1", ntohs(addr.sin_port), "test") == 0);
    check_true("chưa đăng nhập thì chưa có phiên", !cc_has_session(client));
    const char *args[] = { "hien", "matkhau123" };
    check_true("LOGIN", cc_request(client, "LOGIN", args, 2, &response, 5) == 0 && response.code == 100);
    cc_response_free(&response);
    check_true("nhớ token sau LOGIN", cc_has_session(client));

    wait_closed(client);
    check_true("rớt lần 1: nối lại được sau một lần thử hỏng", cc_reconnect(client, &response) == CC_RECONNECT_OK);
    check_text("phản hồi RESUME có tên đăng nhập", cc_field(&response, 1), "hien");
    cc_response_free(&response);

    wait_closed(client);
    check_true("rớt lần 2: token bị từ chối", cc_reconnect(client, &response) == CC_RECONNECT_LOGIN_REQUIRED);
    check_true("bỏ token đã bị từ chối", !cc_has_session(client));
    cc_destroy(client);
    pthread_join(thread, NULL);
    close(listener);
    check_text("RESUME lần 1 gửi token của LOGIN", tokens_received[2], "aaaa");
    check_text("RESUME lần 2 gửi token mới", tokens_received[3], "bbbb");
}

int main(void) {
    test_format();
    test_ticket_html();
    test_discovery_roundtrip();
    test_reconnect();
    if (failures == 0) printf("test_client_core: tất cả đạt\n");
    return failures == 0 ? 0 : 1;
}
