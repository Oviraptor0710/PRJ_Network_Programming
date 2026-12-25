// include guard
#ifndef SERVER_DISPATCH_H
#define SERVER_DISPATCH_H

#include <stddef.h>
#include "response.h"

// Chọn hàm xử lý theo tên lệnh (chuỗi if / else if). fields đã qua codec_split:
// fields[0] là tên lệnh, fields[1] là request id. Hàm tạo request_t từ hai trường này.
void dispatch_command(client_t *client, char *fields[], size_t field_count);

#endif
