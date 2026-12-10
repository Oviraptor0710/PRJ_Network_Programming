// include guard
#ifndef COMMON_FRAMER_H
#define COMMON_FRAMER_H

#include <stdbool.h>
#include <stddef.h>
#include "size_limits.h"
#include "status.h"

// Kết quả của framer_next_line. Không dùng status_t vì "cần thêm dữ liệu" không phải lỗi.
typedef enum {
    FRAMER_LINE_READY,       // đã lấy được một dòng vào `line`
    FRAMER_NEED_MORE_DATA,   // chưa đủ một dòng, hãy recv thêm
    FRAMER_LINE_TOO_LONG     // vừa gặp dòng quá dài; framer sẽ tự bỏ phần còn lại đến LF kế tiếp
} framer_result_t;

typedef struct {
    char buffer[RECV_BUFFER_SIZE];   // byte đã nhận, chưa trả ra
    size_t buffered_length;          // số byte đang dùng trong buffer
    bool is_discarding_long_line;    // đang bỏ qua phần còn lại của dòng quá dài
    bool strip_cr;                   // server: bỏ CR ngay trước LF (protocol.md mục 2); client: false
} framer_t;

// Đặt về trạng thái rỗng. Gọi một lần khi tạo kết nối.
void framer_init(framer_t *framer, bool strip_cr);

// Số byte còn trống. Người gọi PHẢI recv không quá số này.
size_t framer_free_size(const framer_t *framer);

// Nối `data_size` byte vào bộ đệm.
// Lỗi: STATUS_TRUNCATED nếu data_size > framer_free_size() (lỗi của người gọi, không phải của client mạng).
status_t framer_feed(framer_t *framer, const char *data, size_t data_size);

// Lấy dòng kế tiếp. `line_size` phải >= MAX_LINE_SIZE.
// FRAMER_LINE_READY: *line_length là độ dài không tính '\0'. Gọi lại cho đến khi ra FRAMER_NEED_MORE_DATA.
// FRAMER_LINE_TOO_LONG: trả đúng một lần cho mỗi dòng quá dài; `line` không dùng được.
framer_result_t framer_next_line(framer_t *framer, char *line, size_t line_size, size_t *line_length);

#endif