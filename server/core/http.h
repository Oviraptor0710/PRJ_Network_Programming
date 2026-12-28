// include guard
#ifndef SERVER_CORE_HTTP_H
#define SERVER_CORE_HTTP_H

#include <stdbool.h>
#include <stddef.h>

// Máy chủ HTTP tối giản cho hai địa chỉ VNPAY gọi vào: IPN và Return URL (docs/project-plan.md mục 2, commit #14).
// Một luồng accept riêng; mỗi request một luồng ngắn: đọc request, gọi handle_http_request, gửi phản hồi, đóng kết nối
// (Connection: close). Chỉ nhận GET. Tự cài trên socket (docs/project-plan.md mục 3, chương 4.2.1).

#define HTTP_BODY_SIZE 8192

typedef struct {
    int status;                      // mã HTTP, ví dụ 200
    const char *content_type;        // ví dụ "application/json"; gán chuỗi hằng
    char body[HTTP_BODY_SIZE];       // thân phản hồi, kết thúc bằng '\0'
} http_response_t;

// Xử lý một request GET. path là đường dẫn đã bỏ query ("/vnpay/ipn"), query là phần sau '?' (chưa giải mã, có thể
// rỗng). Hàm đặt status, content_type và body. Chạy trên luồng của request, có thể chạy song song với nhau.
// Định nghĩa ở file khác (payment_ipn.c); http.c chỉ gọi.
void handle_http_request(const char *path, const char *query, http_response_t *response);

// Mở cổng ngay trong luồng gọi (để biết ngay có mở được không), rồi tạo luồng nền (detached) nhận request, mỗi
// request một luồng ngắn. Trả 0 nếu thành công, -1 nếu không mở được cổng hoặc không tạo được luồng.
// port = 0 thì không làm gì và trả 0 (tắt HTTP).
int http_start(int port);

// Tách đoạn request-line "GET /path?query HTTP/1.1" thành path và query. Trả false nếu không phải GET hợp lệ.
// Công khai để kiểm thử.
bool http_parse_request_line(const char *line, char *path, size_t path_size, char *query, size_t query_size);

#endif
