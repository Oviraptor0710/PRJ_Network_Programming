// include guard
#ifndef SERVER_CORE_DB_H
#define SERVER_CORE_DB_H

#include <stddef.h>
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

// ---------- Transaction ghi: tầng nghiệp vụ gọi ----------

// BEGIN IMMEDIATE: lấy khóa ghi ngay, nên hai yêu cầu cùng ghi chạy lần lượt.
// Lỗi: STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR (khi đó không có transaction nào được mở).
status_t db_begin_write(sqlite3 *db);

// status == STATUS_OK thì COMMIT; ngược lại, hoặc khi COMMIT lỗi, thì ROLLBACK. Trả về status cuối cùng.
status_t db_end_write(sqlite3 *db, status_t status);

// ---------- Chạy câu SQL: chỉ các file *_repo.c gọi ----------
// what: tên thao tác để ghi log, ví dụ "booking: insert_order".

// Lỗi thì ghi log, trả STATUS_INTERNAL_ERROR và *stmt = NULL.
status_t db_prepare(sqlite3 *db, const char *sql, sqlite3_stmt **stmt, const char *what);

// Ghi log lỗi của sqlite3_step và đổi result_code thành status_t.
status_t db_step_failed(sqlite3 *db, int result_code, const char *what);

// Chạy một câu INSERT/UPDATE đã bind xong rồi finalize.
status_t db_finish(sqlite3 *db, sqlite3_stmt *stmt, const char *what);

// Chép cột văn bản vào out (dài quá thì cắt); cột NULL thành chuỗi rỗng.
void db_copy_text(sqlite3_stmt *stmt, int column, char *out, size_t out_size);

#endif
