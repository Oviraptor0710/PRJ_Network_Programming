#include <stdbool.h>
#include <string.h>

#include "codec.h"
#include "size_limits.h"
#include "status.h"

#define FIELD_SEPARATOR '|'
#define ESCAPE_MARK '%'

// Byte nào phải thoát khi gửi (protocol.md mục 3): '%', '|', và mọi ký tự điều khiển (0x00-0x1F, 0x7F).
// Gồm cả CR và LF. Byte >= 0x80 (UTF-8) giữ nguyên.
static bool needs_escape(unsigned char byte) {
    return byte == ESCAPE_MARK || byte == FIELD_SEPARATOR || byte < 0x20 || byte == 0x7F;
}

// Giá trị của một chữ số hex ('0'-'9', 'A'-'F', 'a'-'f'), hoặc -1 nếu không phải chữ số hex.
// Khi nhận chấp nhận cả chữ thường; khi gửi luôn viết hoa.
static int hex_digit_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// Giải mã %XX ngay trong `field` (kết quả luôn ngắn hơn hoặc bằng đầu vào nên ghi đè an toàn).
// Lỗi: STATUS_BAD_SYNTAX nếu '%' không theo sau bởi 2 chữ số hex, hoặc giải ra byte 0x00
// (chuỗi C không chứa được '\0', nên không để trường bị cắt ngầm).
static status_t decode_field(char *field) {
    const char *read = field;
    char *write = field;

    while (*read != '\0') {
        if (*read != ESCAPE_MARK) {
            *write++ = *read++;
            continue;
        }

        // Kiểm tra chữ số thứ nhất trước khi đọc chữ số thứ hai, để không đọc quá '\0' cuối chuỗi.
        int high = hex_digit_value(read[1]);
        int low = (high < 0) ? -1 : hex_digit_value(read[2]);
        if (high < 0 || low < 0) return STATUS_BAD_SYNTAX;

        int value = high * 16 + low;
        if (value == 0) return STATUS_BAD_SYNTAX;

        *write++ = (char)value;
        read += 3;
    }
    *write = '\0';
    return STATUS_OK;
}

status_t codec_split(char *line, char *fields[], size_t max_fields, size_t *field_count) {
    size_t count = 0;
    char *field = line;

    for (;;) {
        if (count == max_fields) return STATUS_WRONG_FIELD_COUNT;   // quá MAX_FIELD_COUNT (protocol.md mục 4)
        fields[count++] = field;

        char *separator = strchr(field, FIELD_SEPARATOR);
        if (separator != NULL) *separator = '\0';

        // Giải mã sau khi đã cắt trường: nếu giải mã trước, %7C thành '|' sẽ bị tách nhầm.
        status_t status = decode_field(field);
        if (status != STATUS_OK) return status;

        if (separator == NULL) break;
        field = separator + 1;
    }

    *field_count = count;
    return STATUS_OK;
}

// Thoát `field` vào `out` (có '\0' cuối), `out_size` là kích thước buffer. Ghi số byte vào *out_length (không tính '\0').
// Lỗi: STATUS_TRUNCATED nếu không vừa.
static status_t escape_into(const char *field, char *out, size_t out_size, size_t *out_length) {
    static const char HEX_UPPER[] = "0123456789ABCDEF";
    size_t length = 0;

    for (const unsigned char *p = (const unsigned char *)field; *p != '\0'; p++) {
        size_t need = needs_escape(*p) ? 3 : 1;
        if (need > out_size - length - 1) return STATUS_TRUNCATED;   // chừa 1 byte cho '\0'

        if (need == 1) {
            out[length++] = (char)*p;
        } else {
            out[length++] = ESCAPE_MARK;
            out[length++] = HEX_UPPER[*p >> 4];
            out[length++] = HEX_UPPER[*p & 0x0F];
        }
    }
    out[length] = '\0';
    *out_length = length;
    return STATUS_OK;
}

status_t codec_escape(const char *field, char *out, size_t out_size) {
    if (out_size == 0) return STATUS_TRUNCATED;

    size_t length;
    return escape_into(field, out, out_size, &length);
}

status_t codec_join(const char *const fields[], size_t field_count, char *out, size_t out_size, size_t *out_len) {
    *out_len = 0;
    if (field_count > MAX_FIELD_COUNT) return STATUS_WRONG_FIELD_COUNT;

    // Dòng tối đa MAX_LINE_SIZE byte tính cả LF (protocol.md mục 4), cộng 1 byte '\0' cuối.
    // Nếu buffer của người gọi lớn hơn thì giới hạn của giao thức mới là thứ chặn.
    size_t limit = out_size;
    bool limited_by_protocol = false;
    if (limit >= (size_t)MAX_LINE_SIZE + 1) {
        limit = (size_t)MAX_LINE_SIZE + 1;
        limited_by_protocol = true;
    }
    status_t too_long = limited_by_protocol ? STATUS_LINE_TOO_LONG : STATUS_TRUNCATED;

    size_t length = 0;
    for (size_t i = 0; i < field_count; i++) {
        if (i > 0) {
            if (limit - length < 2) return too_long;   // cần chỗ cho '|' và '\0'
            out[length++] = FIELD_SEPARATOR;
        }

        // Thoát từng trường rồi mới nối: '|' thật chỉ do hàm này thêm vào.
        size_t field_length;
        if (limit - length < 1) return too_long;
        if (escape_into(fields[i], out + length, limit - length, &field_length) != STATUS_OK) return too_long;
        length += field_length;
    }

    if (limit - length < 2) return too_long;   // cần chỗ cho LF và '\0'
    out[length++] = '\n';
    out[length] = '\0';
    *out_len = length;
    return STATUS_OK;
}
