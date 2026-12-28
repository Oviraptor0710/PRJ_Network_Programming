#include <stdio.h>
#include <string.h>
#include "framer.h"

#define CASE_PREFIX "FR"
#include "cases.h"

// Kiểm thử việc tách dòng từ luồng byte TCP (docs/protocol.md mục 2 và 4). Hàm thuần, không cần socket.

enum { NEED_MORE_DATA = -1, LINE_TOO_LONG = -2 };

static framer_t framer;
static char line[MAX_LINE_SIZE];

// Nạp vào framer một đoạn gồm `count` ký tự 'a' rồi tới tail
static status_t feed_text(size_t count, const char *tail) {
    char data[RECV_BUFFER_SIZE + 16];
    memset(data, 'a', count);
    memcpy(data + count, tail, strlen(tail));
    return framer_feed(&framer, data, count + strlen(tail));
}

// Độ dài dòng kế tiếp, hoặc NEED_MORE_DATA, LINE_TOO_LONG
static long next_length(void) {
    size_t length = 0;
    framer_result_t result = framer_next_line(&framer, line, sizeof(line), &length);
    if (result == FRAMER_NEED_MORE_DATA) return NEED_MORE_DATA;
    if (result == FRAMER_LINE_TOO_LONG) return LINE_TOO_LONG;
    return (long)length;
}

static void start(bool strip_cr, size_t count, const char *tail) {
    framer_init(&framer, strip_cr);
    feed_text(count, tail);
}

static void test_feed(void) {
    framer_init(&framer, true);
    check_case("framer_feed", "0 byte (biên dưới)", feed_text(0, ""), STATUS_OK);
    check_case("framer_feed", "1 byte", feed_text(1, ""), STATUS_OK);
    framer_init(&framer, true);
    check_case("framer_feed", "8191 byte (dưới biên trên)", feed_text(RECV_BUFFER_SIZE - 1, ""), STATUS_OK);
    framer_init(&framer, true);
    check_case("framer_feed", "8193 byte (trên biên trên)", feed_text(RECV_BUFFER_SIZE + 1, ""), STATUS_TRUNCATED);
    check_case("framer_feed", "8192 byte (đúng biên trên)", feed_text(RECV_BUFFER_SIZE, ""), STATUS_OK);
    check_case("framer_free_size", "bộ đệm đầy", framer_free_size(&framer), 0);
    check_case("framer_feed", "thêm 1 byte khi bộ đệm đầy", feed_text(1, ""), STATUS_TRUNCATED);
}

static void test_short_lines(void) {
    start(true, 0, "");
    check_case("framer_next_line", "bộ đệm rỗng", next_length(), NEED_MORE_DATA);
    start(true, 0, "\n");
    check_case("framer_next_line", "dòng rỗng (0 byte)", next_length(), 0);
    start(true, 0, "\r\n");
    check_case("framer_next_line", "chỉ có CR LF, bỏ CR", next_length(), 0);
    start(false, 0, "\r\n");
    check_case("framer_next_line", "chỉ có CR LF, giữ CR", next_length(), 1);
    start(true, 3, "\r\n");
    check_case("framer_next_line", "3 byte kèm CR LF, bỏ CR", next_length(), 3);
    start(true, 3, "\n");
    check_case("framer_next_line", "3 byte chỉ kèm LF", next_length(), 3);
    start(true, 3, "");
    check_case("framer_next_line", "3 byte chưa có LF", next_length(), NEED_MORE_DATA);
    feed_text(2, "\n");
    check_case("framer_next_line", "phần còn lại của dòng đến ở lần recv sau", next_length(), 5);
    start(true, 3, "\nab\n");
    next_length();
    check_case("framer_next_line", "hai dòng trong một lần recv: lấy dòng thứ hai", next_length(), 2);
}

static void test_long_lines(void) {
    start(true, 4094, "\n");
    check_case("framer_next_line", "dòng 4094 byte + LF (dưới biên trên)", next_length(), 4094);
    start(true, 4095, "\n");
    check_case("framer_next_line", "dòng 4095 byte + LF (đúng biên trên)", next_length(), 4095);
    start(true, 4096, "\n");
    check_case("framer_next_line", "dòng 4096 byte + LF (trên biên trên)", next_length(), LINE_TOO_LONG);
    start(true, 4095, "");
    check_case("framer_next_line", "4095 byte chưa có LF", next_length(), NEED_MORE_DATA);
    start(true, 4096, "");
    check_case("framer_next_line", "4096 byte chưa có LF", next_length(), LINE_TOO_LONG);

    feed_text(10, "");
    check_case("discard_through_newline", "đang bỏ dòng dài, vẫn chưa có LF", next_length(), NEED_MORE_DATA);
    feed_text(10, "\nPING\n");
    check_case("discard_through_newline", "hết dòng dài thì đọc được dòng sau", next_length(), 4);

    start(true, 4096, "\nPING\n");
    next_length();
    check_case("discard_through_newline", "dòng dài và dòng sau đến cùng một lần recv", next_length(), 4);
}

int main(void) {
    test_feed();
    test_short_lines();
    test_long_lines();
    if (case_failures > 0) return 1;
    printf("test_framer: OK\n");
    return 0;
}
