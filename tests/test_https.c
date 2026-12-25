#define _GNU_SOURCE   // strcasestr, dùng trong mock_server.h
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "https.h"
#include "mock_server.h"

// Kiểm thử máy khách HTTPS tự cài với máy chủ giả trên 127.0.0.1 (HTTP thường và TLS với chứng chỉ tự ký).
// Chạy từ thư mục gốc của dự án: make test

static int failures = 0;

static void check_true(const char *name, bool condition) {
    if (!condition) {
        printf("FAIL %s\n", name);
        failures++;
    }
}

static void check_int(const char *name, long long actual, long long expected) {
    if (actual != expected) {
        printf("FAIL %s: nhận %lld, cần %lld\n", name, actual, expected);
        failures++;
    }
}

static void check_text(const char *name, const char *actual, const char *expected) {
    if (strcmp(actual, expected) != 0) {
        printf("FAIL %s: nhận \"%s\", cần \"%s\"\n", name, actual, expected);
        failures++;
    }
}

static void echo_reply(const char *request_body, char *reply, size_t reply_size) {
    snprintf(reply, reply_size, "{\"echo\":%zu}", strlen(request_body));
}

// ---------- Kiểm thử https_post ----------

static void test_https_post(void) {
    char url[128], response[512];
    mock_t mock;

    mock_start(&mock, false, echo_reply);
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/api/x", mock.port);
    status_t status = https_post(url, "application/json", "{\"a\":1}", 3, response, sizeof(response));
    check_int("http: thành công", status, STATUS_OK);
    check_text("http: thân phản hồi (Content-Length)", response, "{\"echo\":7}");
    check_true("http: request có dòng POST đúng đường dẫn", strstr(mock.last_request, "POST /api/x HTTP/1.1\r\n") != NULL);
    check_true("http: request có Host", strstr(mock.last_request, "Host: 127.0.0.1\r\n") != NULL);
    check_true("http: request có Content-Type", strstr(mock.last_request, "Content-Type: application/json\r\n") != NULL);
    check_true("http: request có Content-Length 7", strstr(mock.last_request, "Content-Length: 7\r\n") != NULL);
    check_true("http: request có User-Agent (thiếu thì VNPAY trả 403)", strstr(mock.last_request, "\r\nUser-Agent: ") != NULL);

    mock.chunked = true;
    status = https_post(url, "application/json", "{\"a\":1}", 3, response, sizeof(response));
    check_int("http chunked: thành công", status, STATUS_OK);
    check_text("http chunked: ghép đúng các chunk", response, "{\"echo\":7}");

    mock.http_status = 500;
    status = https_post(url, "application/json", "{}", 3, response, sizeof(response));
    check_int("http: mã 500 là lỗi cổng thanh toán", status, STATUS_GATEWAY_UNAVAILABLE);

    mock.http_status = 200;
    mock.chunked = false;
    status = https_post(url, "application/json", "{}", 3, response, 5);
    check_int("http: thân không vừa buffer", status, STATUS_TRUNCATED);
    mock_stop(&mock);

    status = https_post(url, "application/json", "{}", 2, response, sizeof(response));
    check_int("http: cổng đã đóng", status, STATUS_GATEWAY_UNAVAILABLE);
    check_int("url sai scheme", https_post("ftp://x/y", "a/b", "{}", 2, response, sizeof(response)), STATUS_INVALID_VALUE);
    check_int("url thiếu host", https_post("https:///y", "a/b", "{}", 2, response, sizeof(response)), STATUS_INVALID_VALUE);
    check_int("url cổng không phải số", https_post("http://h:80a/y", "a/b", "{}", 2, response, sizeof(response)),
              STATUS_INVALID_VALUE);
}

static void test_tls(void) {
    char url[128], response[512];
    mock_t mock;
    int rc = system("openssl req -x509 -newkey rsa:2048 -nodes -keyout " KEY_PATH " -out " CERT_PATH
                    " -days 2 -subj /CN=localhost -addext subjectAltName=DNS:localhost >/dev/null 2>&1");
    if (rc != 0) {
        printf("FAIL không tạo được chứng chỉ thử (cần lệnh openssl)\n");
        failures++;
        return;
    }
    mock_start(&mock, true, echo_reply);

    snprintf(url, sizeof(url), "https://localhost:%d/api", mock.port);
    setenv("SSL_CERT_FILE", CERT_PATH, 1);   // tin chứng chỉ tự ký của máy chủ giả
    status_t status = https_post(url, "application/json", "{\"a\":1}", 3, response, sizeof(response));
    check_int("tls: thành công khi tin chứng chỉ và đúng tên host", status, STATUS_OK);
    check_text("tls: thân phản hồi", response, "{\"echo\":7}");

    mock.chunked = true;
    status = https_post(url, "application/json", "{\"a\":1}", 3, response, sizeof(response));
    check_int("tls chunked: thành công", status, STATUS_OK);
    check_text("tls chunked: thân phản hồi", response, "{\"echo\":7}");

    snprintf(url, sizeof(url), "https://127.0.0.1:%d/api", mock.port);
    status = https_post(url, "application/json", "{}", 3, response, sizeof(response));
    check_int("tls: từ chối khi chứng chỉ không ghi địa chỉ 127.0.0.1", status, STATUS_GATEWAY_UNAVAILABLE);

    snprintf(url, sizeof(url), "https://localhost:%d/api", mock.port);
    setenv("SSL_CERT_FILE", "/dev/null", 1);   // không còn tin chứng chỉ tự ký
    status = https_post(url, "application/json", "{}", 3, response, sizeof(response));
    check_int("tls: từ chối chứng chỉ không được tin", status, STATUS_GATEWAY_UNAVAILABLE);

    mock_stop(&mock);
    unsetenv("SSL_CERT_FILE");
}

int main(void) {
    mkdir("build", 0755);
    test_https_post();
    test_tls();

    if (failures == 0) {
        printf("test_https: tất cả đạt\n");
        return 0;
    }
    printf("test_https: %d lỗi\n", failures);
    return 1;
}
