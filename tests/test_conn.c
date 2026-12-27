#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "conn.h"

// Kiểm thử khóa gửi (server/core/conn.c): phản hồi nhiều dòng và tin PUSH gửi từ hai luồng vào cùng một socket không
// chen nhau, tin PUSH không chờ client chậm, tin gửi thiếu thì kết nối bị ngắt. Chạy: make test

#define REPLY_COUNT 100
#define ROW_COUNT 2000               // phản hồi khoảng 36 KB, dài hơn bộ đệm gửi nên phải gửi thành nhiều phần
#define SMALL_BUFFER_BYTES 4096      // bộ đệm gửi nhỏ để conn_send thường xuyên phải chờ giữa chừng
#define PUSH_LINE "PUSH|ORDER|12|PAID|34|Don 12 da thanh toan\n"

static int failures = 0;

static void check_true(const char *name, bool condition) {
    if (!condition) {
        printf("FAIL %s\n", name);
        failures++;
    }
}

static void open_pair(int pair[2]) {
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
        printf("không tạo được socketpair\n");
        exit(1);
    }
    int size = SMALL_BUFFER_BYTES;
    setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
}

static double elapsed_seconds(const struct timespec *start) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)(now.tv_sec - start->tv_sec) + (double)(now.tv_nsec - start->tv_nsec) / 1e9;
}

// ---------- Hai luồng cùng gửi ----------

typedef struct {
    conn_t *conn;
    atomic_bool is_done;     // luồng gửi phản hồi đã xong
    int pushed;              // số tin PUSH đã gửi đủ; đọc sau pthread_join
} senders_t;

static void *reply_thread(void *arg) {
    senders_t *senders = arg;
    static char reply[ROW_COUNT * 32];
    size_t length = (size_t)snprintf(reply, sizeof(reply), "RES|5|101|OK|%d\n", ROW_COUNT);
    for (int i = 0; i < ROW_COUNT; i++) {
        length += (size_t)snprintf(reply + length, sizeof(reply) - length, "ROW|5|%d|FREE\n", i);
    }
    for (int i = 0; i < REPLY_COUNT; i++) {
        if (conn_send(senders->conn, reply, length) != 0) break;
        usleep(100);         // chừa chỗ cho luồng PUSH lấy khóa
    }
    atomic_store(&senders->is_done, true);
    return NULL;
}

static void *push_thread(void *arg) {
    senders_t *senders = arg;
    while (!atomic_load(&senders->is_done)) {
        if (conn_try_send(senders->conn, PUSH_LINE, strlen(PUSH_LINE))) senders->pushed++;
        usleep(20);
    }
    return NULL;
}

static void *close_after_senders(void *arg) {
    pthread_t *threads = ((void **)arg)[0];
    int *socket = ((void **)arg)[1];
    pthread_join(threads[0], NULL);
    pthread_join(threads[1], NULL);
    shutdown(*socket, SHUT_WR);   // người đọc nhận EOF
    return NULL;
}

static void test_no_interleaving(void) {
    int pair[2];
    open_pair(pair);
    conn_t conn;
    conn_init(&conn, pair[0]);
    senders_t senders = { .conn = &conn, .pushed = 0 };
    atomic_init(&senders.is_done, false);

    pthread_t threads[2], closer;
    pthread_create(&threads[0], NULL, reply_thread, &senders);
    pthread_create(&threads[1], NULL, push_thread, &senders);
    void *closer_arg[2] = { threads, &pair[0] };
    pthread_create(&closer, NULL, close_after_senders, closer_arg);

    FILE *input = fdopen(pair[1], "r");
    char line[256], expected[64];
    int replies = 0, pushes = 0, bad_lines = 0;
    int next_row = -1;            // -1: đang ở giữa hai phản hồi
    while (fgets(line, sizeof(line), input) != NULL) {
        if (next_row == -1 && strcmp(line, PUSH_LINE) == 0) {
            pushes++;
            continue;
        }
        if (next_row == -1) snprintf(expected, sizeof(expected), "RES|5|101|OK|%d\n", ROW_COUNT);
        else snprintf(expected, sizeof(expected), "ROW|5|%d|FREE\n", next_row);
        if (strcmp(line, expected) != 0) {
            if (bad_lines == 0) printf("dòng sai đầu tiên: nhận \"%.60s\", cần \"%.60s\"\n", line, expected);
            bad_lines++;
            continue;
        }
        next_row++;
        if (next_row == ROW_COUNT) {
            next_row = -1;
            replies++;
        }
    }
    pthread_join(closer, NULL);

    check_true("hai luồng: không dòng nào bị chen hoặc cắt", bad_lines == 0);
    check_true("hai luồng: nhận đủ phản hồi", replies == REPLY_COUNT);
    check_true("hai luồng: có tin PUSH được gửi trong lúc thử", senders.pushed > 0);
    check_true("hai luồng: tin PUSH báo đã gửi thì đến nơi", pushes == senders.pushed);
    conn_destroy(&conn);
    fclose(input);
    close(pair[0]);
}

// ---------- Client không đọc ----------

static void *blocked_send_thread(void *arg) {
    static char data[1024 * 1024];
    memset(data, 'x', sizeof(data));
    return conn_send(arg, data, sizeof(data)) == -1 ? arg : NULL;   // khác NULL: conn_send báo lỗi
}

static void test_slow_client(void) {
    int pair[2];
    open_pair(pair);
    conn_t conn;
    conn_init(&conn, pair[0]);
    pthread_t thread;
    pthread_create(&thread, NULL, blocked_send_thread, &conn);
    usleep(100000);   // để luồng kia làm đầy bộ đệm rồi đứng chờ khi đang giữ khóa

    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    check_true("client chậm: bỏ tin PUSH", !conn_try_send(&conn, PUSH_LINE, strlen(PUSH_LINE)));
    check_true("client chậm: không chờ lâu", elapsed_seconds(&start) < 1.0);

    shutdown(pair[0], SHUT_RDWR);   // như kick_session: phải đánh thức được luồng đang chờ gửi
    void *result = NULL;
    pthread_join(thread, &result);
    check_true("client chậm: ngắt kết nối làm conn_send trả lỗi", result != NULL);
    conn_destroy(&conn);
    close(pair[0]);
    close(pair[1]);
}

// ---------- PUSH chỉ gửi được một phần ----------

static void test_partial_push(void) {
    int pair[2];
    open_pair(pair);
    conn_t conn;
    conn_init(&conn, pair[0]);
    static char line[1024 * 1024];   // dài hơn bộ đệm nên send chỉ nhận một phần
    memset(line, 'x', sizeof(line));
    check_true("gửi thiếu: báo không gửi được", !conn_try_send(&conn, line, sizeof(line)));
    check_true("gửi thiếu: kết nối bị ngắt", conn_send(&conn, "RES|1|100|OK\n", 13) == -1);
    conn_destroy(&conn);
    close(pair[0]);
    close(pair[1]);
}

int main(void) {
    test_no_interleaving();
    test_slow_client();
    test_partial_push();
    if (failures == 0) {
        printf("test_conn: tất cả đạt\n");
        return 0;
    }
    printf("test_conn: %d lỗi\n", failures);
    return 1;
}
