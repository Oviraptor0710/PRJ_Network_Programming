#include <assert.h>
#include <string.h>
#include "framer.h"

// Bỏ `count` byte đầu của buffer, dồn phần còn lại lên đầu.
static void remove_leading_bytes(framer_t *framer, size_t count) {
    framer->buffered_length -= count;
    memmove(framer->buffer, framer->buffer + count, framer->buffered_length);
}

// Dùng khi đang `is_discarding_long_line`: bỏ mọi byte cho đến hết LF đầu tiên.
// Trả true nếu đã gặp LF (hết dòng quá dài, tắt is_discarding_long_line).
// Trả false nếu chưa gặp LF: bỏ sạch buffer và vẫn giữ is_discarding_long_line, chờ lần feed sau.
static bool discard_through_newline(framer_t *framer) {
    char *newline = memchr(framer->buffer, '\n', framer->buffered_length);
    if (newline == NULL) {
        framer->buffered_length = 0;
        return false;
    }
    remove_leading_bytes(framer, (size_t)(newline - framer->buffer) + 1);
    framer->is_discarding_long_line = false;
    return true;
}

void framer_init(framer_t *framer, bool strip_cr) {
    framer->buffered_length = 0;
    framer->is_discarding_long_line = false;
    framer->strip_cr = strip_cr;
}

// Không trừ 1 cho '\0': buffer của framer chỉ chứa byte thô, '\0' chỉ thêm khi chép ra `line`.
size_t framer_free_size(const framer_t *framer) {
    return RECV_BUFFER_SIZE - framer->buffered_length;
}

status_t framer_feed(framer_t *framer, const char *data, size_t data_size) {
    if (data_size > framer_free_size(framer)) return STATUS_TRUNCATED;
    if (data_size == 0) return STATUS_OK;

    memcpy(framer->buffer + framer->buffered_length, data, data_size);
    framer->buffered_length += data_size;
    return STATUS_OK;
}

framer_result_t framer_next_line(framer_t *framer, char *line, size_t line_size, size_t *line_length) {
    assert(line_size >= MAX_LINE_SIZE);
    (void)line_size;   // chỉ dùng trong assert

    // Đang bỏ phần thừa của một dòng quá dài: chưa hết dòng thì chưa có gì để trả.
    if (framer->is_discarding_long_line) {
        if (!discard_through_newline(framer)) return FRAMER_NEED_MORE_DATA;
    }

    // Chỉ tìm LF trong MAX_LINE_SIZE byte đầu: dòng hợp lệ có tối đa MAX_LINE_SIZE - 1 byte
    // (tính cả CR) cộng LF. Xa hơn nữa là dòng quá dài, dù buffer còn chỗ.
    size_t search_size = framer->buffered_length;
    if (search_size > MAX_LINE_SIZE) search_size = MAX_LINE_SIZE;

    char *newline = memchr(framer->buffer, '\n', search_size);
    if (newline == NULL) {
        if (framer->buffered_length < MAX_LINE_SIZE) return FRAMER_NEED_MORE_DATA;

        // Đã có đủ MAX_LINE_SIZE byte mà chưa thấy LF: quá dài.
        // Bật is_discarding_long_line rồi bỏ ngay phần đang có; phần còn lại sẽ bỏ ở các lần gọi sau.
        framer->is_discarding_long_line = true;
        discard_through_newline(framer);
        return FRAMER_LINE_TOO_LONG;
    }

    // Có một dòng hoàn chỉnh: buffer[0 .. length) là nội dung, buffer[length] là LF.
    size_t length = (size_t)(newline - framer->buffer);
    size_t consumed = length + 1;   // tính cả LF
    if (framer->strip_cr && length > 0 && framer->buffer[length - 1] == '\r') length--;

    memcpy(line, framer->buffer, length);
    line[length] = '\0';
    *line_length = length;

    remove_leading_bytes(framer, consumed);
    return FRAMER_LINE_READY;
}
