#include <stdio.h>
#include <stdlib.h>
#include "booking.h"
#include "config.h"
#include "db.h"
#include "discovery.h"
#include "http.h"
#include "scheduler.h"
#include "log.h"
#include "mailer.h"
#include "net.h"
#include "payment.h"
#include "size_limits.h"

// Chu kỳ chạy các việc nền (giây)
#define EXPIRE_ORDERS_INTERVAL_SECONDS     1
#define RECONCILE_ORDERS_INTERVAL_SECONDS  5
#define SEND_REFUNDS_INTERVAL_SECONDS      5
#define SEND_MAIL_INTERVAL_SECONDS         5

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
    // Việc nền: hết hạn đơn và nhả ghế, mỗi giây một lần
    scheduler_register("booking_expire_orders", booking_expire_orders, EXPIRE_ORDERS_INTERVAL_SECONDS);
    // Việc nền: hỏi VNPAY (querydr) về các đơn chưa rõ kết quả; mỗi giao dịch nhiều nhất một lần mỗi phút
    scheduler_register("payment_reconcile_orders", payment_reconcile_orders, RECONCILE_ORDERS_INTERVAL_SECONDS);
    // Việc nền: gửi yêu cầu hoàn tiền sang VNPAY (hủy vé chỉ ghi yêu cầu rồi trả lời client ngay)
    scheduler_register("payment_send_refunds", payment_send_refunds, SEND_REFUNDS_INTERVAL_SECONDS);
    // Việc nền: gửi email trong hàng đợi, lỗi thì thử lại sau; 5 giây để người chờ mã đặt lại mật khẩu không phải đợi lâu
    scheduler_register("mailer_send_pending", mailer_send_pending, SEND_MAIL_INTERVAL_SECONDS);
    if (scheduler_start() == -1) {
        fprintf(stderr, "Khong chay duoc luong nen, ghe het han se khong duoc nha\n");
        return 1;
    }
    // Cổng HTTP cho IPN và Return URL của VNPAY (HTTP_PORT, mặc định 8080; 0 để tắt)
    if (http_start(config_http_port(), payment_http_handler) == -1) {
        fprintf(stderr, "Khong mo duoc cong HTTP %d cho IPN/Return\n", config_http_port());
        return 1;
    }
    if (config_vnpay_tmn_code() == NULL || config_vnpay_hash_secret() == NULL || config_vnpay_return_url() == NULL) {
        fprintf(stderr, "Chua cau hinh VNPAY trong .env, lenh PAY se bao loi 902\n");
    }
    // Trả lời tin tìm server bằng UDP (DISCOVERY_PORT, mặc định 5501; 0 để tắt). Lỗi không làm server dừng.
    if (discovery_start(config_discovery_port(), port) == -1) {
        fprintf(stderr, "Khong mo duoc cong UDP discovery %d, client phai nhap dia chi server\n", config_discovery_port());
    }
    log_info("Server chạy ở cổng %d", port);
    printf("Server dang chay o cong %d\n", port);
    // Không bao giờ trả về khi chạy bình thường; trả -1 nghĩa là không mở được cổng
    if (net_serve(port, MAX_CLIENTS) == -1) {
        return 1;
    }
    return 0;
}
