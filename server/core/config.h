// include guard
#ifndef SERVER_CORE_CONFIG_H
#define SERVER_CORE_CONFIG_H

// Số giây giữ ghế, đọc từ biến môi trường HOLD_SECONDS (docs/decisions.md ADR-004).
// Mặc định 900 nếu biến không có, không phải số nguyên dương, hoặc có ký tự thừa.
int config_hold_seconds(void);

// Đường dẫn file log, đọc từ biến môi trường LOG_FILE. Mặc định "server.log" nếu biến không có hoặc rỗng.
const char *config_log_path(void);

// Đường dẫn file SQLite, đọc từ biến môi trường DB_PATH. Mặc định "build/flight.db".
const char *config_db_path(void);

#endif
