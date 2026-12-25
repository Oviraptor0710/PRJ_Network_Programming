// include guard
#ifndef SERVER_MODULES_PAYMENT_PAYMENT_H
#define SERVER_MODULES_PAYMENT_PAYMENT_H

#include <stddef.h>
#include <stdint.h>
#include "http.h"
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

typedef enum {
    PAYMENT_QUERY_PAID,        // VNPAY xác nhận đã trả tiền (vnp_TransactionStatus = 00)
    PAYMENT_QUERY_FAILED,      // VNPAY xác nhận giao dịch lỗi, không thu tiền (vnp_TransactionStatus = 02)
    PAYMENT_QUERY_NOT_FOUND,   // VNPAY không có giao dịch này (vnp_ResponseCode = 91): khách chưa từng trả
    PAYMENT_QUERY_PENDING      // chưa kết luận được (chưa hoàn tất, đảo, nghi gian lận...): giữ nguyên, hỏi lại sau
} payment_query_outcome_t;

typedef struct {
    payment_query_outcome_t outcome;
    char transaction_no[16];   // vnp_TransactionNo; rỗng nếu VNPAY không trả
    char bank_code[24];        // vnp_BankCode; rỗng nếu VNPAY không trả
    char status_code[4];       // vnp_TransactionStatus; rỗng nếu NOT_FOUND
} payment_query_result_t;

// Dựng body JSON của request querydr, đã ký (HMAC-SHA512 trên chuỗi nối bằng "|", theo tài liệu VNPAY).
// transaction_time: giờ tạo link thanh toán (payments.created_at, trùng vnp_CreateDate lúc PAY); now: giờ gọi.
// Lỗi: STATUS_INVALID_VALUE (txn_ref có ký tự ngoài chữ, số, '-', '_'), STATUS_TRUNCATED, STATUS_INTERNAL_ERROR.
status_t payment_build_query_request(const char *tmn_code, const char *hash_secret, const char *request_id,
                                     const char *txn_ref, int64_t transaction_time, int64_t now,
                                     const char *ip_address, char *json, size_t json_size);

// Kiểm tra và đọc phản hồi querydr: đúng chữ ký, đúng mã giao dịch expected_txn_ref, đúng số tiền expected_amount (VND).
// Phản hồi sai một điều kiện thì không dùng được. Lỗi: STATUS_GATEWAY_UNAVAILABLE (sai chữ ký, sai mã giao dịch,
// sai số tiền, hoặc vnp_ResponseCode báo lỗi truy vấn khác 00 và 91), STATUS_INTERNAL_ERROR.
status_t payment_parse_query_response(const char *hash_secret, const char *json, const char *expected_txn_ref,
                                      int64_t expected_amount, payment_query_result_t *result);

// Hỏi VNPAY kết quả của giao dịch txn_ref (HTTPS, chặn luồng gọi tới 5 giây): không gọi khi đang giữ transaction.
// created_at: payments.created_at; amount: số tiền VND của giao dịch.
// Lỗi: STATUS_GATEWAY_UNAVAILABLE (chưa cấu hình VNPAY_TMN_CODE hoặc VNPAY_HASH_SECRET, lỗi mạng, TLS, hoặc phản hồi
// không dùng được), STATUS_INVALID_VALUE, STATUS_INTERNAL_ERROR.
status_t payment_query(const char *txn_ref, int64_t created_at, int64_t amount, payment_query_result_t *result);

// Việc nền, đăng ký với scheduler (docs/business-rules.md mục 3.4): hỏi VNPAY về các đơn VERIFYING rồi chốt đơn:
// đã trả -> PAID và cấp vé; lỗi hoặc không có giao dịch -> FAILED hoặc EXPIRED và nhả ghế; chưa rõ -> giữ.
// Mỗi giao dịch được hỏi nhiều nhất 60 giây một lần, mỗi lần chạy tối đa 10 đơn để không làm trễ việc nền khác.
// Lỗi mạng chỉ ghi log, lần sau hỏi lại.
void payment_reconcile_orders(void);

// ---------- IPN và Return URL (docs/business-rules.md mục 3.4) ----------

// Xử lý GET /vnpay/ipn: kiểm tra chữ ký, merchant, mã giao dịch, số tiền; ghi nhận đúng một lần; trả JSON
// {"RspCode":"00","Message":"Confirm Success"} (00 ghi nhận, 01 không có đơn, 02 đã ghi nhận, 04 sai số tiền,
// 97 sai chữ ký, 99 lỗi khác). IPN thành công cho đơn chờ thanh toán -> PAID, cấp vé, PUSH sau COMMIT; thất bại -> FAILED
// và nhả ghế; thành công cho đơn không còn chờ -> không cấp vé, tạo yêu cầu hoàn tiền. query là phần sau '?', chưa giải mã.
void payment_handle_ipn(const char *query, http_response_t *response);

// Xử lý GET /vnpay/return: trang HTML cho trình duyệt của khách. Không bao giờ cấp vé hay chốt đơn; nếu chữ ký đúng và
// VNPAY báo thành công thì đơn PENDING_PAYMENT sang VERIFYING, để việc nền hỏi querydr ngay thay vì chờ hết hạn giữ ghế.
void payment_render_return(const char *query, http_response_t *response);

// Định tuyến cho server/core/http.c: /vnpay/ipn, /vnpay/return, còn lại 404.
void payment_http_handler(const char *path, const char *query, http_response_t *response);

// ---------- Hoàn tiền (docs/business-rules.md mục 4.4, 5) ----------

// Việc nền, đăng ký với scheduler: gửi các yêu cầu hoàn tiền REQUESTED sang API refund của VNPAY. Kết quả rõ ràng
// (00 thành công; mã từ chối) ghi vào refunds, đổi vé sang REFUNDED hoặc REFUND_REJECTED, lưu thông báo REFUND và
// đẩy PUSH|REFUND sau COMMIT. Lỗi mạng hoặc phản hồi không dùng được: giữ REQUESTED, lần sau gửi lại với cùng
// vnp_RequestId. Mỗi lần chạy gửi tối đa 5 yêu cầu.
void payment_send_refunds(void);

// Dựng body JSON của request refund, đã ký. transaction_type: "02" hoàn toàn phần, "03" hoàn một phần.
// Lỗi: STATUS_INVALID_VALUE (trường có ký tự ngoài chữ, số, '-', '_'), STATUS_TRUNCATED, STATUS_INTERNAL_ERROR.
status_t payment_build_refund_request(const char *tmn_code, const char *hash_secret, const char *request_id,
                                      const char *transaction_type, const char *txn_ref, int64_t amount,
                                      const char *transaction_no, int64_t transaction_time, const char *create_by,
                                      int64_t now, const char *ip_address, char *json, size_t json_size);

#endif
