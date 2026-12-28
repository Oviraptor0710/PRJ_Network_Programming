#include <ctype.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "log.h"

// Một dòng của bảng che: lệnh nào, yêu cầu hay phản hồi, trường số mấy (đếm từ 0, tên lệnh là 0).
// Khớp với bảng ở docs/protocol.md mục 11. BOOK có vị trí tính theo hành khách nên xử lý riêng.
typedef struct {
    const char *command;
    bool is_response;
    size_t field_index;
} redact_rule_t;

static const redact_rule_t REDACT_RULES[] = {
    { "REGISTER", false, 4 },   // password
    { "REGISTER", false, 6 },   // mã gửi qua email
    { "LOGIN",    false, 3 },   // password
    { "CHANGE_PASSWORD", false, 2 },   // mật khẩu cũ
    { "CHANGE_PASSWORD", false, 3 },   // mật khẩu mới
    { "RESUME",   false, 2 },   // token
    { "RESET_PASSWORD", false, 3 },   // mã gửi qua email
    { "RESET_PASSWORD", false, 4 },   // password
    { "UPDATE_PROFILE", false, 7 },   // số giấy tờ
    { "UPDATE_PROFILE", false, 8 },   // mã gửi qua email
    { "LOGIN",    true,  7 },   // token
    { "RESUME",   true,  7 },   // token
    { "PROFILE",  true,  11 },  // số giấy tờ
    { "PAY",      true,  4 },   // link thanh toán VNPAY
    { "TICKET_DETAIL",   true,  7 }    // số giấy tờ
};

// BOOK|<id>|<hạng>|<email>|<điện thoại>|<flight đi>|<flight về>|<n>| rồi n nhóm 6 trường hành khách.
// Số giấy tờ là trường thứ 4 của nhóm, nên hành khách thứ k (đếm từ 0) ở trường 11 + 6k.
#define BOOK_FIXED_FIELD_COUNT 8
#define BOOK_FIRST_DOCUMENT_INDEX 11
#define BOOK_PASSENGER_FIELD_COUNT 6

static FILE *log_file = NULL;
static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;

int log_init(const char *path) {
    pthread_mutex_lock(&log_mutex);
    int result = 0;
    log_file = NULL;
    if (path != NULL) {
        log_file = fopen(path, "a");
        if (log_file == NULL) result = -1;
    }
    pthread_mutex_unlock(&log_mutex);
    return result;
}

void log_close(void) {
    pthread_mutex_lock(&log_mutex);
    if (log_file != NULL) {
        fclose(log_file);
        log_file = NULL;
    }
    pthread_mutex_unlock(&log_mutex);
}

// Thời gian địa phương dạng ISO 8601 có múi giờ, ví dụ 2026-12-10T14:03:22+07:00
static void format_timestamp(char *out, size_t out_size) {
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);

    char base[32];
    strftime(base, sizeof(base), "%Y-%m-%dT%H:%M:%S", &local);

    // strftime("%z") ra "+0700" không có dấu ':', nên tự ghép từ độ lệch giây so với UTC
    long offset = local.tm_gmtoff;
    char sign = '+';
    if (offset < 0) {
        sign = '-';
        offset = -offset;
    }
    snprintf(out, out_size, "%s%c%02ld:%02ld", base, sign, offset / 3600, (offset % 3600) / 60);
}

// Ghi "<thời gian> <body>\n" và đẩy ra ngay (flush) để chết đột ngột cũng không mất dòng cuối.
// Giữ khóa suốt lần ghi, nên các dòng của nhiều luồng không chen vào nhau.
static void write_line(const char *body) {
    char timestamp[40];
    format_timestamp(timestamp, sizeof(timestamp));

    pthread_mutex_lock(&log_mutex);
    FILE *out = log_file;
    if (out == NULL) {
        out = stderr;
    }
    fprintf(out, "%s %s\n", timestamp, body);
    fflush(out);
    pthread_mutex_unlock(&log_mutex);
}

void log_info(const char *format, ...) {
    char body[512];
    va_list args;
    va_start(args, format);
    vsnprintf(body, sizeof(body), format, args);
    va_end(args);
    write_line(body);
}

void log_extract_command(const char *line, char *out, size_t out_size) {
    size_t length = 0;
    size_t position = 0;
    while (line[position] != '\0' && line[position] != '|' && length + 1 < out_size) {
        char c = line[position];
        // Server giải %XX trong tên lệnh (codec_split), nên "LOG%49N" chạy như LOGIN.
        // Giải mã cả ở đây để không lọt khỏi bảng che chỉ vì viết bằng %XX.
        // isxdigit dừng ngay khi gặp '\0', nên không đọc quá cuối chuỗi.
        if (c == '%' && isxdigit((unsigned char)line[position + 1]) && isxdigit((unsigned char)line[position + 2])) {
            char hex[3] = { line[position + 1], line[position + 2], '\0' };
            long value = strtol(hex, NULL, 16);
            if (value == 0) break;   // %00: dừng, giữ phần đã đọc (xem glossary: tiêm byte rỗng)
            c = (char)value;
            position += 2;
        }
        out[length] = c;
        length++;
        position++;
    }
    out[length] = '\0';
}

// Phản hồi thành công có dạng RES|<id>|100|...; chỉ phản hồi này mang dữ liệu cần che.
static bool is_ok_response(const char *line) {
    const char *first_separator = strchr(line, '|');
    if (first_separator == NULL) return false;
    const char *second_separator = strchr(first_separator + 1, '|');
    if (second_separator == NULL) return false;

    // strncmp khớp 3 ký tự thì second_separator[4] vẫn nằm trong chuỗi (có thể là '\0')
    if (strncmp(second_separator + 1, "100", 3) != 0) return false;
    return second_separator[4] == '|' || second_separator[4] == '\0';
}

static bool is_sensitive_field(const char *command, bool is_response, bool is_ok_response_line, size_t index) {
    if (is_response && !is_ok_response_line) return false;

    if (!is_response && strcasecmp(command, "BOOK") == 0) {
        return index >= BOOK_FIRST_DOCUMENT_INDEX
            && (index - BOOK_FIRST_DOCUMENT_INDEX) % BOOK_PASSENGER_FIELD_COUNT == 0;
    }

    for (size_t i = 0; i < sizeof(REDACT_RULES) / sizeof(REDACT_RULES[0]); i++) {
        const redact_rule_t *rule = &REDACT_RULES[i];
        if (rule->is_response == is_response && rule->field_index == index
            && strcasecmp(rule->command, command) == 0) {
            return true;
        }
    }
    return false;
}

// Nối text_length byte vào out. Trả false nếu không còn chỗ (kể cả '\0').
static bool append_text(char *out, size_t out_size, size_t *length, const char *text, size_t text_length) {
    if (*length + text_length >= out_size) return false;
    memcpy(out + *length, text, text_length);
    *length += text_length;
    out[*length] = '\0';
    return true;
}

// Số trường của dòng (số dấu '|' cộng 1)
static size_t count_fields(const char *line) {
    size_t count = 1;
    for (const char *p = line; *p != '\0'; p++) {
        if (*p == '|') count++;
    }
    return count;
}

// Trường thứ index (đếm từ 0) có phải toàn chữ số, không rỗng không? Dùng cho request id và n.
static bool field_is_number(const char *line, size_t index, long *value) {
    const char *field = line;
    for (size_t i = 0; i < index; i++) {
        field = strchr(field, '|');
        if (field == NULL) return false;
        field++;
    }
    size_t length = 0;
    while (field[length] != '\0' && field[length] != '|') {
        if (!isdigit((unsigned char)field[length])) return false;
        length++;
    }
    if (length == 0 || length > 9) return false;
    *value = strtol(field, NULL, 10);
    return true;
}

// Yêu cầu của lệnh có trường bí mật phải đúng dạng thì vị trí trong bảng che mới đáng tin.
// Thiếu request id hay thiếu trường làm mọi trường lệch chỗ, mật khẩu có thể rơi vào ô không che.
static bool request_shape_is_valid(const char *command, const char *line) {
    size_t expected = 0;
    if (strcasecmp(command, "LOGIN") == 0) expected = 4;
    else if (strcasecmp(command, "REGISTER") == 0) expected = 7;
    else if (strcasecmp(command, "CHANGE_PASSWORD") == 0) expected = 4;
    else if (strcasecmp(command, "RESUME") == 0) expected = 3;
    else if (strcasecmp(command, "RESET_PASSWORD") == 0) expected = 5;
    else if (strcasecmp(command, "UPDATE_PROFILE") == 0) expected = 9;
    else if (strcasecmp(command, "BOOK") != 0) return true;   // lệnh không có bí mật

    long number;
    if (!field_is_number(line, 1, &number)) return false;   // request id
    size_t actual = count_fields(line);
    if (expected != 0) return actual == expected;

    // BOOK: 8 + 6n trường, n ở trường 7
    if (!field_is_number(line, 7, &number) || number < 1 || number > 9) return false;
    return actual == BOOK_FIXED_FIELD_COUNT + BOOK_PASSENGER_FIELD_COUNT * (size_t)number;
}

void log_redact(const char *command, bool is_response, const char *line, char *out, size_t out_size) {
    out[0] = '\0';
    if (!is_response && !request_shape_is_valid(command, line)) {
        // Sai dạng thì không biết trường nào là bí mật: che cả phần dữ liệu (protocol.md mục 11)
        snprintf(out, out_size, "%s|***", command);
        return;
    }
    bool is_ok = is_response && is_ok_response(line);

    size_t length = 0;
    size_t index = 0;
    const char *field = line;
    while (1) {
        const char *separator = strchr(field, '|');
        size_t field_length = 0;
        if (separator == NULL) {
            field_length = strlen(field);
        }
        else {
            field_length = (size_t)(separator - field);
        }

        // Trường rỗng không chứa bí mật, giữ nguyên để thấy được trường đó bị bỏ trống
        bool mask = field_length > 0 && is_sensitive_field(command, is_response, is_ok, index);
        bool fit = true;
        if (mask) {
            fit = append_text(out, out_size, &length, "***", 3);
        }
        else {
            fit = append_text(out, out_size, &length, field, field_length);
        }
        if (!fit) {
            // Không đủ chỗ: bỏ cả phần dữ liệu thay vì ghi dở có thể còn bí mật
            snprintf(out, out_size, "%s|***", command);
            return;
        }

        if (separator == NULL) break;
        if (!append_text(out, out_size, &length, "|", 1)) {
            snprintf(out, out_size, "%s|***", command);
            return;
        }
        field = separator + 1;
        index++;
    }
}

void log_message(int fd, const char *peer, log_direction_t direction,
                 const char *command, const char *line) {
    char safe[LOG_REDACTED_SIZE];
    log_redact(command, direction == LOG_SEND, line, safe, sizeof(safe));

    // Bỏ LF/CR cuối để mỗi bản tin chiếm đúng một dòng log
    size_t length = strlen(safe);
    while (length > 0 && (safe[length - 1] == '\n' || safe[length - 1] == '\r')) {
        length--;
        safe[length] = '\0';
    }

    // Client có thể gửi byte điều khiển (ví dụ LF giữa dòng, mã màu terminal) để giả dòng log
    // khác hoặc làm hỏng màn hình người đọc log (log injection, CWE-117). Thay bằng '?'.
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)safe[i];
        if (c < 0x20 || c == 0x7F) {
            safe[i] = '?';
        }
    }

    const char *label = "SEND";
    if (direction == LOG_RECV) {
        label = "RECV";
    }

    char body[LOG_REDACTED_SIZE + 128];
    snprintf(body, sizeof(body), "fd=%d %s %s %s", fd, peer, label, safe);
    write_line(body);
}
