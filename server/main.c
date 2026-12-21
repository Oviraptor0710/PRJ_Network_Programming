#include <stdio.h>
#include <stdlib.h>
#include "config.h"
#include "db.h"
#include "log.h"
#include "net.h"
#include "size_limits.h"

int main(int argc, char *argv[]) {
    if (argc != 2) {
        printf("Usage: %s <port>\n", argv[0]);
        return 1;
    }

    int port = atoi(argv[1]);
    if (port < 1 || port > 65535) {
        fprintf(stderr, "Port khong hop le: %s\n", argv[1]);
        return 1;
    }

    const char *log_path = config_log_path();
    if (log_init(log_path) == -1) {
        fprintf(stderr, "Khong mo duoc file log %s, ghi log ra stderr\n", log_path);
    }
    const char *db_path = config_db_path();
    if (db_init(db_path) == -1) {
        fprintf(stderr, "Khong mo duoc database %s (da chay make db chua?)\n", db_path);
        return 1;
    }
    log_info("Server chạy ở cổng %d", port);
    printf("Server dang chay o cong %d\n", port);
    // Không bao giờ trả về khi chạy bình thường; trả -1 nghĩa là không mở được cổng
    if (net_serve(port, MAX_CLIENTS) == -1) {
        return 1;
    }
    return 0;
}
