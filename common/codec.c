#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codec.h"
#include "size_limits.h"
#include "status.h"

// Byte phải thoát khi gửi (protocol.md mục 3): '%', '|' và ký tự điều khiển (0x00-0x1F, 0x7F, gồm cả CR, LF).
// Byte UTF-8 (>= 0x80) giữ nguyên.
static bool is_special_byte(unsigned char c) {
    return c == '%' || c == '|' || c < 0x20 || c == 0x7F;
}

// Giải mã %XX ngay trong `field`. Kết quả không dài hơn đầu vào nên ghi đè được.
// Lỗi: STATUS_BAD_SYNTAX nếu '%' không theo sau bởi 2 chữ số hex, hoặc giải ra byte 0
// (chuỗi C không chứa được '\0', trường sẽ bị cắt ngầm).
static status_t decode_field(char *field) {
    char *src = field;
    char *dst = field;
    while (*src != '\0') {
        if (*src != '%') {
            *dst++ = *src++;
            continue;
        }
        // || dừng ngay khi src[1] là '\0', nên không đọc quá cuối chuỗi
        if (!isxdigit((unsigned char)src[1]) || !isxdigit((unsigned char)src[2])) return STATUS_BAD_SYNTAX;

        char hex[3] = { src[1], src[2], '\0' };
        long value = strtol(hex, NULL, 16);
        // Từ chối %00 để chặn tấn công tiêm byte rỗng (null byte injection, CWE-158).
        // Chuỗi C kết thúc ở byte 0, nên nếu giải %00 thành '\0' thì mọi hàm xử lý sau (strlen, strcmp, strcpy, ghi log)
        // chỉ thấy phần trước nó, còn phần sau bị bỏ qua: "ok%00<gì đó>" bị hiểu thành "ok". Kẻ tấn công lợi dụng việc
        // bước kiểm tra và bước dùng thấy hai độ dài khác nhau để lách kiểm tra hoặc giấu dữ liệu khỏi log.
        if (value == 0) return STATUS_BAD_SYNTAX;

        // value nằm trong 0..255 (đúng 2 chữ số hex) nên (char)value không mất dữ liệu: chỉ lấy byte thấp nhất.
        *dst++ = (char)value;
        src += 3;
    }
    *dst = '\0';
    return STATUS_OK;
}

status_t codec_split(char *line, char *fields[], size_t max_fields, size_t *field_count) {
    size_t count = 0;
    char *field = line;
    while (1) {
        if (count == max_fields) return STATUS_WRONG_FIELD_COUNT;   // quá MAX_FIELD_COUNT (protocol.md mục 4)
        fields[count] = field;
        count++;

        char *separator = strchr(field, '|');
        if (separator != NULL) {
            *separator = '\0';
        }

        // Giải mã sau khi cắt trường: giải mã trước thì %7C thành '|' và bị tách nhầm
        status_t status = decode_field(field);
        if (status != STATUS_OK) return status;

        if (separator == NULL) break;
        field = separator + 1;
    }
    *field_count = count;
    return STATUS_OK;
}

status_t codec_escape(const char *field, char *out, size_t out_size) {
    if (out_size == 0) return STATUS_TRUNCATED;

    size_t length = 0;   // luôn < out_size, chừa chỗ cho '\0'
    for (size_t i = 0; field[i] != '\0'; i++) {
        unsigned char c = (unsigned char)field[i];
        if (is_special_byte(c)) {
            if (length + 3 >= out_size) return STATUS_TRUNCATED;
            snprintf(out + length, 4, "%%%02X", c);   // luôn ghi đúng 3 ký tự, ví dụ %7C
            length += 3;
        }
        else {
            if (length + 1 >= out_size) return STATUS_TRUNCATED;
            out[length] = (char)c;
            length++;
        }
    }
    out[length] = '\0';
    return STATUS_OK;
}

status_t codec_join(const char *const fields[], size_t field_count, char *out, size_t out_size, size_t *out_len) {
    // Dòng tối đa MAX_LINE_SIZE byte tính cả LF (protocol.md mục 4), cộng 1 byte '\0'
    size_t limit = out_size;
    if (limit > MAX_LINE_SIZE + 1) {
        limit = MAX_LINE_SIZE + 1;
    }

    size_t length = 0;
    for (size_t i = 0; i < field_count; i++) {
        if (i > 0) {
            if (length + 1 >= limit) return STATUS_LINE_TOO_LONG;
            out[length] = '|';
            length++;
        }
        // Thoát từng trường rồi mới nối, nên '|' thật chỉ do hàm này thêm vào
        if (codec_escape(fields[i], out + length, limit - length) != STATUS_OK) return STATUS_LINE_TOO_LONG;
        length += strlen(out + length);
    }

    if (length + 1 >= limit) return STATUS_LINE_TOO_LONG;   // cần chỗ cho LF và '\0'
    out[length] = '\n';
    length++;
    out[length] = '\0';
    *out_len = length;
    return STATUS_OK;
}
