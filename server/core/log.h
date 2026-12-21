// include guard
#ifndef SERVER_CORE_LOG_H
#define SERVER_CORE_LOG_H

#include <stdbool.h>
#include <stddef.h>
#include "size_limits.h"

// Chiều của bản tin: server nhận (RECV) hay gửi (SEND)
typedef enum {
    LOG_RECV,
    LOG_SEND
} log_direction_t;

// Kích thước buffer đủ cho log_redact với một dòng tối đa MAX_LINE_SIZE
// (che một trường 1 byte thành "***" làm dòng dài thêm, nên cần dư).
#define LOG_REDACTED_SIZE (MAX_LINE_SIZE * 2)

// Mở file log ở chế độ nối thêm (append). path là NULL hoặc không mở được thì ghi ra stderr.
// Trả 0 nếu mở được file, -1 nếu không (log vẫn dùng được, chỉ ra stderr).
// Gọi một lần trong main, trước khi tạo luồng.
int log_init(const char *path);

// Đóng file log. Gọi lúc thoát; sau đó log_* ghi ra stderr.
void log_close(void);

// Ghi một dòng sự kiện: "<thời gian> <nội dung>". Luôn dùng hằng chuỗi cho format
// (c-conventions S5): log_info("%s", text), không viết log_info(text).
// Không dùng để ghi bản tin giao thức vì hàm này không che trường nhạy cảm; dùng log_message.
void log_info(const char *format, ...) __attribute__((format(printf, 1, 2)));

// Ghi một bản tin gửi/nhận, đã che mật khẩu, token... (docs/protocol.md mục 11):
//   2026-12-10T14:03:22+07:00 fd=5 127.0.0.1:53412 RECV LOGIN|2|hien|***
// command: tên lệnh của yêu cầu đang xử lý (phản hồi RES không mang tên lệnh, nên cần truyền vào).
// line: dòng thô chưa tách trường, có hay không có LF cuối đều được.
// Thread-safe: nhiều luồng client ghi cùng lúc, mỗi lời gọi ra đúng một dòng.
void log_message(int fd, const char *peer, log_direction_t direction,
                 const char *command, const char *line);

// Chép tên lệnh (trường đầu, đến dấu '|') từ dòng thô vào out, giải mã %XX như server; dài quá thì cắt.
void log_extract_command(const char *line, char *out, size_t out_size);

// Chép line vào out, thay các trường nhạy cảm bằng "***" (bảng ở docs/protocol.md mục 11).
// Không sửa line. Tên lệnh so không phân biệt hoa thường, vì client gõ sai chữ hoa thường
// vẫn không được làm lộ mật khẩu trong log.
// Nếu out không đủ chỗ thì ghi "<command>|***": thà mất thông tin còn hơn lộ.
// Xuất ra hàm riêng (không static) để kiểm thử được.
void log_redact(const char *command, bool is_response, const char *line, char *out, size_t out_size);

#endif
