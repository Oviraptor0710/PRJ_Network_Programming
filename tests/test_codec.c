#include <stdio.h>
#include <string.h>
#include "codec.h"
#include "size_limits.h"

#define CASE_PREFIX "CD"
#include "cases.h"

// Kiểm thử tách trường, giải mã và mã hóa %XX (docs/protocol.md mục 3 và 4). Hàm thuần.

static char *fields[MAX_FIELD_COUNT];
static char line[MAX_LINE_SIZE + 16];

static status_t split(const char *text, size_t *count) {
    snprintf(line, sizeof(line), "%s", text);
    return codec_split(line, fields, MAX_FIELD_COUNT, count);
}

static status_t split_status(const char *text) {
    size_t count = 0;
    return split(text, &count);
}

// Số trường tách được; -1 nếu lỗi
static long split_count(const char *text) {
    size_t count = 0;
    return split(text, &count) == STATUS_OK ? (long)count : -1;
}

// Dòng chỉ có một trường, giải mã ra đúng một byte: trả giá trị byte đó; -1 nếu không phải vậy
static int decoded_byte(const char *text) {
    if (split_count(text) != 1 || strlen(fields[0]) != 1) return -1;
    return (unsigned char)fields[0][0];
}

// Độ dài sau khi mã hóa, với bộ đệm ra out_size byte; -1 nếu không vừa
static long escaped_length(const char *text, size_t out_size) {
    char out[64];
    return codec_escape(text, out, out_size) == STATUS_OK ? (long)strlen(out) : -1;
}

// Độ dài dòng ghép được, tính cả LF; -1 nếu quá dài
static long joined_length(const char *const parts[], size_t count, size_t out_size) {
    static char out[MAX_LINE_SIZE + 16];
    size_t length = 0;
    return codec_join(parts, count, out, out_size, &length) == STATUS_OK ? (long)length : -1;
}

static void test_split(void) {
    check_case("codec_split", "dòng rỗng", split_count(""), 1);
    check_case("codec_split", "một trường", split_count("PING"), 1);
    check_case("codec_split", "chỉ có dấu |", split_count("|"), 2);
    char separators[MAX_FIELD_COUNT + 1];
    memset(separators, '|', sizeof(separators));
    separators[MAX_FIELD_COUNT - 2] = '\0';
    check_case("codec_split", "63 trường (dưới biên trên)", split_count(separators), 63);
    separators[MAX_FIELD_COUNT - 2] = '|';
    separators[MAX_FIELD_COUNT - 1] = '\0';
    check_case("codec_split", "64 trường (đúng biên trên)", split_count(separators), 64);
    separators[MAX_FIELD_COUNT - 1] = '|';
    separators[MAX_FIELD_COUNT] = '\0';
    check_case("codec_split", "65 trường (trên biên trên)", split_status(separators), STATUS_WRONG_FIELD_COUNT);
    check_case("codec_split", "trường đầu mã hóa sai", split_status("%G1|a"), STATUS_BAD_SYNTAX);
    check_case("codec_split", "trường thứ hai mã hóa sai", split_status("a|%G1"), STATUS_BAD_SYNTAX);
    check_case("codec_split", "%7C không bị coi là dấu phân cách", split_count("a%7Cb"), 1);
}

static void test_decode(void) {
    check_case("decode_field", "%00 (dưới biên dưới)", split_status("%00"), STATUS_BAD_SYNTAX);
    check_case("decode_field", "%01 (biên dưới)", decoded_byte("%01"), 0x01);
    check_case("decode_field", "%FF (biên trên)", decoded_byte("%FF"), 0xFF);
    check_case("decode_field", "chữ hex thường %7c", decoded_byte("%7c"), '|');
    check_case("decode_field", "% ở cuối, thiếu 2 chữ số", split_status("%"), STATUS_BAD_SYNTAX);
    check_case("decode_field", "%4, thiếu 1 chữ số", split_status("%4"), STATUS_BAD_SYNTAX);
    check_case("decode_field", "%4G, chữ số thứ hai ngoài F", split_status("%4G"), STATUS_BAD_SYNTAX);
    check_case("decode_field", "%G4, chữ số thứ nhất ngoài F", split_status("%G4"), STATUS_BAD_SYNTAX);
}

static void test_escape(void) {
    check_case("codec_escape", "chuỗi rỗng, bộ đệm 0 byte", escaped_length("", 0), -1);
    check_case("codec_escape", "chuỗi rỗng, bộ đệm 1 byte", escaped_length("", 1), 0);
    check_case("codec_escape", "1 ký tự thường, bộ đệm 1 byte (thiếu 1)", escaped_length("a", 1), -1);
    check_case("codec_escape", "1 ký tự thường, bộ đệm 2 byte (vừa đủ)", escaped_length("a", 2), 1);
    check_case("codec_escape", "dấu |, bộ đệm 3 byte (thiếu 1)", escaped_length("|", 3), -1);
    check_case("codec_escape", "dấu |, bộ đệm 4 byte (vừa đủ)", escaped_length("|", 4), 3);
    check_case("is_special_byte", "dấu %", escaped_length("%", 64), 3);
    check_case("is_special_byte", "byte 0x1F (ký tự điều khiển cuối)", escaped_length("\x1F", 64), 3);
    check_case("is_special_byte", "byte 0x20 (dấu cách)", escaped_length(" ", 64), 1);
    check_case("is_special_byte", "byte 0x7E", escaped_length("\x7E", 64), 1);
    check_case("is_special_byte", "byte 0x7F", escaped_length("\x7F", 64), 3);
    check_case("is_special_byte", "byte 0x80 (UTF-8)", escaped_length("\x80", 64), 1);
}

static void test_join(void) {
    static char longest[MAX_LINE_SIZE + 1];
    const char *one[] = { "aaa" }, *two[] = { "aaa", "b" }, *big[] = { longest };
    check_case("codec_join", "không có trường nào", joined_length(one, 0, 64), 1);
    check_case("codec_join", "hai trường", joined_length(two, 2, 64), 6);
    check_case("codec_join", "bộ đệm không đủ cho trường đầu", joined_length(one, 1, 3), -1);
    check_case("codec_join", "bộ đệm thiếu chỗ cho LF (thiếu 1)", joined_length(one, 1, 4), -1);
    check_case("codec_join", "bộ đệm vừa đủ", joined_length(one, 1, 5), 4);
    check_case("codec_join", "bộ đệm thiếu chỗ cho dấu |", joined_length(two, 2, 4), -1);
    memset(longest, 'a', MAX_LINE_SIZE);
    check_case("codec_join", "dòng 4097 byte (trên biên trên)", joined_length(big, 1, sizeof(line)), -1);
    longest[MAX_LINE_SIZE - 1] = '\0';
    check_case("codec_join", "dòng 4096 byte (đúng biên trên)", joined_length(big, 1, sizeof(line)), 4096);
}

int main(void) {
    test_split();
    test_decode();
    test_escape();
    test_join();
    if (case_failures > 0) return 1;
    printf("test_codec: OK\n");
    return 0;
}
