#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "client_core.h"
#include "discovery.h"

// Kiểm thử client_core: định dạng giờ, tiền, vé HTML và cc_discover với server UDP thật (discovery_start) qua loopback.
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
    for (;;) {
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

int main(void) {
    test_format();
    test_ticket_html();
    test_discovery_roundtrip();
    if (failures == 0) printf("test_client_core: tất cả đạt\n");
    return failures == 0 ? 0 : 1;
}
