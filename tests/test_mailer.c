#include <arpa/inet.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "fixture.h"
#include "mailer.h"

// Kiểm thử gửi email qua SMTP với máy chủ SMTP giả (không mã hóa, SMTP_TLS=0) và hàng đợi email_outbox.
// Chạy từ thư mục gốc của dự án: make test

#define TEST_DB_PATH "build/test_mailer.db"

typedef struct {
    int listen_fd;
    int port;
    volatile bool stop;
    pthread_t thread;
    char transcript[16384];       // mọi dòng client gửi, của kết nối gần nhất
    const char *reject_rcpt;      // địa chỉ bị từ chối ở RCPT TO (550), hoặc NULL
} smtp_mock_t;

static void send_line(int fd, const char *text) {
    send(fd, text, strlen(text), MSG_NOSIGNAL);
}

static bool read_line(int fd, char *line, size_t size) {
    size_t used = 0;
    while (used + 1 < size) {
        char c;
        if (recv(fd, &c, 1, 0) <= 0) return false;
        line[used++] = c;
        if (c == '\n') break;
    }
    line[used] = '\0';
    return used > 0;
}

static void serve_connection(smtp_mock_t *mock, int fd) {
    mock->transcript[0] = '\0';
    send_line(fd, "220 mock ready\r\n");
    char line[1024];
    bool in_data = false;
    while (read_line(fd, line, sizeof(line))) {
        strncat(mock->transcript, line, sizeof(mock->transcript) - strlen(mock->transcript) - 1);
        if (in_data) {
            if (strcmp(line, ".\r\n") == 0) {
                in_data = false;
                send_line(fd, "250 queued\r\n");
            }
            continue;
        }
        if (strncmp(line, "EHLO", 4) == 0) send_line(fd, "250-mock\r\n250 AUTH LOGIN\r\n");
        else if (strncmp(line, "AUTH LOGIN", 10) == 0) send_line(fd, "334 VXNlcm5hbWU6\r\n");
        else if (strncmp(line, "MAIL FROM", 9) == 0) send_line(fd, "250 ok\r\n");
        else if (strncmp(line, "RCPT TO", 7) == 0) {
            if (mock->reject_rcpt != NULL && strstr(line, mock->reject_rcpt) != NULL) send_line(fd, "550 no such user\r\n");
            else send_line(fd, "250 ok\r\n");
        }
        else if (strncmp(line, "DATA", 4) == 0) {
            send_line(fd, "354 go ahead\r\n");
            in_data = true;
        }
        else if (strncmp(line, "QUIT", 4) == 0) {
            send_line(fd, "221 bye\r\n");
            return;
        }
        else {
            // Dòng không phải lệnh: tên đăng nhập hoặc mật khẩu base64 của AUTH LOGIN
            if (strstr(mock->transcript, "AUTH LOGIN") != NULL && strstr(line, "c2VjcmV0") != NULL) send_line(fd, "235 ok\r\n");
            else send_line(fd, "334 UGFzc3dvcmQ6\r\n");
        }
    }
}

static void *smtp_thread(void *argument) {
    smtp_mock_t *mock = argument;
    while (!mock->stop) {
        int fd = accept(mock->listen_fd, NULL, NULL);
        if (fd == -1) break;
        if (!mock->stop) serve_connection(mock, fd);
        close(fd);
    }
    return NULL;
}

static void smtp_start(smtp_mock_t *mock) {
    memset(mock, 0, sizeof(*mock));
    mock->listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int yes = 1;
    setsockopt(mock->listen_fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in address = { .sin_family = AF_INET, .sin_port = 0 };
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (bind(mock->listen_fd, (struct sockaddr *)&address, sizeof(address)) != 0 || listen(mock->listen_fd, 4) != 0) {
        printf("SMTP giả không mở được cổng\n");
        exit(1);
    }
    socklen_t length = sizeof(address);
    getsockname(mock->listen_fd, (struct sockaddr *)&address, &length);
    mock->port = ntohs(address.sin_port);
    pthread_create(&mock->thread, NULL, smtp_thread, mock);
}

static void smtp_stop(smtp_mock_t *mock) {
    mock->stop = true;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address = { .sin_family = AF_INET, .sin_port = htons((uint16_t)mock->port) };
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    connect(fd, (struct sockaddr *)&address, sizeof(address));
    close(fd);
    pthread_join(mock->thread, NULL);
    close(mock->listen_fd);
}

static void test_base64(void) {
    struct { const char *plain; const char *encoded; } cases[] = {
        { "", "" }, { "f", "Zg==" }, { "fo", "Zm8=" }, { "foo", "Zm9v" }, { "foobar", "Zm9vYmFy" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char out[32];
        mailer_base64((const unsigned char *)cases[i].plain, strlen(cases[i].plain), out, sizeof(out));
        check_text("base64 theo RFC 4648", out, cases[i].encoded);
    }
    char small[4];
    check_int("base64 vào bộ đệm nhỏ", (long long)mailer_base64((const unsigned char *)"foobar", 6, small, sizeof(small)), 0);
}

static void test_send(smtp_mock_t *mock) {
    check_int("chưa cấu hình SMTP", mailer_send("khach@x.vn", "Tiêu đề", "Nội dung"), STATUS_GATEWAY_UNAVAILABLE);

    char port[16];
    snprintf(port, sizeof(port), "%d", mock->port);
    setenv("SMTP_HOST", "127.0.0.1", 1);
    setenv("SMTP_PORT", port, 1);
    setenv("SMTP_TLS", "0", 1);
    setenv("SMTP_USERNAME", "user", 1);
    setenv("SMTP_APP_PASSWORD", "secret", 1);
    setenv("SMTP_FROM", "noreply@x.vn", 1);

    check_int("gửi thành công", mailer_send("khach@x.vn", "Vé điện tử", "Mã vé: 7380000000001\nGhế 12A"), STATUS_OK);
    check_true("đăng nhập AUTH LOGIN", strstr(mock->transcript, "AUTH LOGIN") != NULL);
    check_true("tên đăng nhập base64", strstr(mock->transcript, "dXNlcg==") != NULL);
    check_true("người gửi", strstr(mock->transcript, "MAIL FROM:<noreply@x.vn>") != NULL);
    check_true("người nhận", strstr(mock->transcript, "RCPT TO:<khach@x.vn>") != NULL);
    check_true("tiêu đề UTF-8 mã hóa base64", strstr(mock->transcript, "Subject: =?UTF-8?B?VsOpIMSRaeG7h24gdOG7rQ==?=") != NULL);
    check_true("thân thư base64", strstr(mock->transcript, "Content-Transfer-Encoding: base64") != NULL);
    check_true("kết thúc bằng dấu chấm", strstr(mock->transcript, "\r\n.\r\n") != NULL);
    check_true("thoát bằng QUIT", strstr(mock->transcript, "QUIT") != NULL);

    mock->reject_rcpt = "tu-choi@x.vn";
    check_int("máy chủ từ chối người nhận", mailer_send("tu-choi@x.vn", "A", "B"), STATUS_GATEWAY_UNAVAILABLE);
    mock->reject_rcpt = NULL;

    check_int("địa chỉ có xuống dòng bị từ chối", mailer_send("a@x.vn\r\nBcc: b@x.vn", "A", "B"), STATUS_INVALID_VALUE);
    check_int("địa chỉ có < > bị từ chối", mailer_send("<a@x.vn>", "A", "B"), STATUS_INVALID_VALUE);
    check_int("địa chỉ không có @ bị từ chối", mailer_send("a", "A", "B"), STATUS_INVALID_VALUE);

    // Máy chủ không nghe: lỗi kết nối
    setenv("SMTP_PORT", "1", 1);
    check_int("không kết nối được", mailer_send("khach@x.vn", "A", "B"), STATUS_GATEWAY_UNAVAILABLE);
    setenv("SMTP_PORT", port, 1);
}

static void insert_email(const char *to, long next_try_at) {
    char sql[512];
    snprintf(sql, sizeof(sql),
             "INSERT INTO email_outbox (to_email, subject, body, next_try_at, created_at) VALUES ('%s', 'Tiêu đề', 'Nội dung', %ld, 1)",
             to, next_try_at);
    run_sql(db_get(), sql);
}

static void test_outbox(smtp_mock_t *mock) {
    fixture_create(TEST_DB_PATH);
    if (db_init(TEST_DB_PATH) != 0) {
        printf("không mở được %s\n", TEST_DB_PATH);
        exit(1);
    }
    long now = (long)time(NULL);
    insert_email("tot@x.vn", 1);                 // 1: gửi được
    insert_email("tu-choi@x.vn", 1);             // 2: máy chủ từ chối
    insert_email("chua-den-han@x.vn", now + 3600);   // 3: chưa đến hạn
    mock->reject_rcpt = "tu-choi@x.vn";

    mailer_send_pending();
    char state[32];
    query_text("SELECT status FROM email_outbox WHERE id = 1", state, sizeof(state));
    check_text("email 1 đã gửi", state, "SENT");
    check_int("email 1: một lần thử", query_int("SELECT attempts FROM email_outbox WHERE id = 1"), 1);
    query_text("SELECT status FROM email_outbox WHERE id = 2", state, sizeof(state));
    check_text("email 2 bị từ chối: vẫn chờ", state, "PENDING");
    check_int("email 2: một lần thử", query_int("SELECT attempts FROM email_outbox WHERE id = 2"), 1);
    check_true("email 2: hẹn thử lại sau", query_int("SELECT next_try_at FROM email_outbox WHERE id = 2") > now);
    check_true("email 2: ghi lỗi", query_int("SELECT last_error IS NOT NULL FROM email_outbox WHERE id = 2") == 1);
    check_int("email 3: chưa đến hạn nên chưa thử", query_int("SELECT attempts FROM email_outbox WHERE id = 3"), 0);

    // Chạy lại ngay: email 2 chưa đến hạn thử lại
    mailer_send_pending();
    check_int("không thử lại trước hạn", query_int("SELECT attempts FROM email_outbox WHERE id = 2"), 1);

    // Đủ 5 lần lỗi thì FAILED
    for (int i = 0; i < 4; i++) {
        run_sql(db_get(), "UPDATE email_outbox SET next_try_at = 1 WHERE id = 2");
        mailer_send_pending();
    }
    query_text("SELECT status FROM email_outbox WHERE id = 2", state, sizeof(state));
    check_text("sau 5 lần lỗi: FAILED", state, "FAILED");
    check_int("sau 5 lần lỗi: 5 lần thử", query_int("SELECT attempts FROM email_outbox WHERE id = 2"), 5);

    // Không cấu hình SMTP: thư ở lại hàng đợi, không đếm lần thử
    unsetenv("SMTP_HOST");
    run_sql(db_get(), "UPDATE email_outbox SET next_try_at = 1 WHERE id = 3");
    mailer_send_pending();
    check_int("chưa cấu hình: không tăng lần thử", query_int("SELECT attempts FROM email_outbox WHERE id = 3"), 0);
}

int main(void) {
    test_base64();
    smtp_mock_t mock;
    smtp_start(&mock);
    test_send(&mock);
    test_outbox(&mock);
    smtp_stop(&mock);
    if (failures == 0) printf("test_mailer: tất cả đạt\n");
    return failures == 0 ? 0 : 1;
}
