// include guard
#ifndef SERVER_CORE_CONFIG_H
#define SERVER_CORE_CONFIG_H

// Số giây giữ ghế, đọc từ biến môi trường HOLD_SECONDS (docs/decisions.md ADR-004).
// Mặc định 900 nếu biến không có, không phải số nguyên dương, hoặc có ký tự thừa.
int config_hold_seconds(void);

#endif
