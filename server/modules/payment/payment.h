// include guard
#ifndef SERVER_MODULES_PAYMENT_PAYMENT_H
#define SERVER_MODULES_PAYMENT_PAYMENT_H

#include <stddef.h>
#include <stdint.h>
#include "size_limits.h"
#include "status.h"

typedef struct {
    char url[PAYMENT_URL_SIZE];   // link trang thanh toán VNPAY, đã ký
    int64_t expires_at;           // giờ Unix; trùng hạn giữ ghế của đơn (vnp_ExpireDate)
} payment_link_t;

// Tạo link thanh toán VNPAY cho đơn của user_id (docs/protocol.md mục 7.3, lệnh PAY).
// Đơn HOLD chuyển sang PENDING_PAYMENT và có một dòng payments PENDING; gọi lại khi đơn đang PENDING_PAYMENT
// trả đúng link cũ (dựng lại từ dòng payments đã lưu, nên không cần lưu link). Việc này không gọi mạng.
// client_ip: địa chỉ IP của client (vnp_IpAddr), rỗng thì dùng 127.0.0.1.
// Lỗi: STATUS_ORDER_NOT_FOUND, STATUS_ORDER_EXPIRED, STATUS_ORDER_STATE_INVALID,
// STATUS_GATEWAY_UNAVAILABLE (chưa cấu hình VNPAY_TMN_CODE, VNPAY_HASH_SECRET hoặc VNPAY_RETURN_URL),
// STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
status_t payment_create_link(int64_t user_id, int64_t order_id, const char *client_ip, payment_link_t *link);

// Dựng link thanh toán đã ký từ các tham số, không đụng database. Tách riêng để kiểm thử chữ ký.
// pay_url: địa chỉ trang thanh toán; amount: số tiền VND (hàm tự nhân 100 theo vnp_Amount);
// created_at, expires_at: giờ Unix, được đổi sang giờ Việt Nam (GMT+7) khi ghi vào link.
// Lỗi: STATUS_TRUNCATED nếu link không vừa url_size, STATUS_INTERNAL_ERROR nếu không tính được chữ ký.
status_t payment_build_url(const char *pay_url, const char *tmn_code, const char *hash_secret, const char *return_url,
                           const char *txn_ref, int64_t order_id, int64_t amount, int64_t created_at,
                           int64_t expires_at, const char *client_ip, char *url, size_t url_size);

// ---------- Đối soát đơn bằng API querydr của VNPAY ----------

// Dựng body JSON của request querydr, đã ký (HMAC-SHA512 trên chuỗi nối bằng "|", theo tài liệu VNPAY).
// transaction_time: giờ tạo link thanh toán (payments.created_at, trùng vnp_CreateDate lúc PAY); now: giờ gọi.
// Lỗi: STATUS_INVALID_VALUE (txn_ref có ký tự ngoài chữ, số, '-', '_'), STATUS_TRUNCATED, STATUS_INTERNAL_ERROR.
status_t payment_build_query_request(const char *tmn_code, const char *hash_secret, const char *request_id,
                                     const char *txn_ref, int64_t transaction_time, int64_t now,
                                     const char *ip_address, char *json, size_t json_size);

#endif
