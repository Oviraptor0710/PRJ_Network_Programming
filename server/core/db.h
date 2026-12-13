// include guard
#ifndef SERVER_CORE_DB_H
#define SERVER_CORE_DB_H

#include <sqlite3.h>
#include "status.h"

// Nhớ đường dẫn database và thử mở một connection. Gọi một lần ở main.
// Trả 0 nếu mở được, -1 nếu không (file không tồn tại, chưa chạy make db...).
int db_init(const char *path);

// Connection của luồng hiện tại (mỗi luồng một connection, docs/project-plan.md mục 2).
// Mở khi gọi lần đầu, tự đóng khi luồng kết thúc. Trả NULL nếu không mở được.
sqlite3 *db_get(void);

// Đổi mã lỗi SQLite thành status_t: bận/khóa -> STATUS_DATABASE_BUSY, còn lại -> STATUS_INTERNAL_ERROR.
status_t db_status_from_sqlite(int result_code);

#endif
