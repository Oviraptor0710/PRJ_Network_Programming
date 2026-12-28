// include guard
#ifndef SERVER_MODULES_PAYMENT_PAYMENT_REPO_H
#define SERVER_MODULES_PAYMENT_PAYMENT_REPO_H

// Tầng dữ liệu của module payment: mọi câu SQL của module nằm ở payment_repo.c, không chứa luật nghiệp vụ.
// Chỉ các file .c của module này được #include. Mọi hàm có thể trả thêm STATUS_DATABASE_BUSY, STATUS_INTERNAL_ERROR.
// Một số câu SELECT nối với orders, bookings, tickets chỉ để đọc; đổi trạng thái đơn và vé thì gọi hàm của booking.h.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>
#include "payment_internal.h"
#include "size_limits.h"
#include "status.h"

// ---------- Bảng payments ----------

typedef struct {
    int64_t payment_id;
    int64_t order_id;
    int64_t amount;
    char status[12];             // PENDING, SUCCESS hoặc FAILED
} payment_row_t;

// Kết quả VNPAY báo về, từ IPN hoặc querydr. Chuỗi rỗng thì lưu NULL.
typedef struct {
    const char *transaction_no;  // vnp_TransactionNo
    const char *bank_code;       // vnp_BankCode
    const char *response_code;   // vnp_ResponseCode (IPN) hoặc vnp_TransactionStatus (querydr)
    bool is_ipn;                 // true: ghi thêm ipn_received_at (chỉ lần đầu)
} payment_outcome_t;

// Giao dịch của một đơn VERIFYING cần hỏi querydr
typedef struct {
    int64_t order_id;
    int64_t payment_id;
    char txn_ref[TXN_REF_SIZE];
    int64_t created_at;
    int64_t amount;
    int64_t hold_expires_at;     // hạn của link thanh toán: trước mốc này khách vẫn có thể trả
} verifying_payment_t;

// Thêm giao dịch PENDING.
status_t payment_repo_insert(sqlite3 *db, int64_t order_id, const char *txn_ref, int64_t amount, int64_t now);

// Giao dịch PENDING mới nhất của đơn. Lỗi: STATUS_NOT_FOUND.
status_t payment_repo_find_pending(sqlite3 *db, int64_t order_id, char txn_ref[TXN_REF_SIZE], int64_t *created_at);

// Lỗi: STATUS_NOT_FOUND.
status_t payment_repo_find_by_txn_ref(sqlite3 *db, const char *txn_ref, payment_row_t *row);

// Đơn của một giao dịch, để hiện ở trang Return URL
typedef struct {
    char order_status[ORDER_STATUS_SIZE];
    char booking_code[BOOKING_CODE_SIZE];
    int64_t amount;
} payment_order_view_t;

// Chỉ đọc. Lỗi: STATUS_NOT_FOUND.
status_t payment_repo_get_order_view(sqlite3 *db, const char *txn_ref, payment_order_view_t *view);

// Giao dịch đang ở old_status -> new_status ("SUCCESS" thì ghi paid_at). *changed = false nếu đã bị nơi khác đổi.
status_t payment_repo_record_outcome(sqlite3 *db, int64_t payment_id, const char *old_status, const char *new_status,
                                     const payment_outcome_t *outcome, int64_t now, bool *changed);

// Các giao dịch PENDING của đơn VERIFYING, và của đơn khách tự hủy khi đã có link (EXPIRED, chưa qua verify_deadline), chưa được hỏi kể từ mốc queried_before; giao dịch lâu chưa hỏi nhất trước.
status_t payment_repo_list_verifying(sqlite3 *db, int64_t now, int64_t queried_before, verifying_payment_t rows[], size_t max_rows,
                                     size_t *count);

// Ghi lúc vừa hỏi querydr.
status_t payment_repo_mark_queried(sqlite3 *db, int64_t payment_id, int64_t now);

// ---------- Bảng refunds ----------
// Hủy vé thì module booking thêm dòng REQUESTED; tiền đến muộn thì payment thêm. Từ đó trở đi payment xử lý.

typedef struct {
    int64_t refund_id;
    int64_t ticket_id;           // 0: hoàn cả giao dịch (tiền đến muộn)
    int64_t amount;              // số tiền hoàn
    char txn_ref[TXN_REF_SIZE];
    char transaction_no[32];
    int64_t payment_created_at;
    int64_t payment_amount;
    int64_t user_id;             // chủ giao dịch
    char ticket_no[TICKET_NUMBER_SIZE];   // rỗng khi hoàn cả giao dịch
    char booking_code[BOOKING_CODE_SIZE];
} refund_job_t;

// Yêu cầu hoàn toàn bộ giao dịch, lý do LATE_PAYMENT.
status_t payment_repo_insert_late_refund(sqlite3 *db, int64_t payment_id, int64_t amount, int64_t now);

// Các yêu cầu REQUESTED chưa gửi lần nào, hoặc đã gửi lỗi từ mốc retry_before trở về trước.
status_t payment_repo_list_requested_refunds(sqlite3 *db, int64_t retry_before, refund_job_t jobs[], size_t max_jobs,
                                             size_t *count);

// REQUESTED -> SENT, ghi mã yêu cầu gửi VNPAY. *changed = false nếu nơi khác đã nhận việc này.
status_t payment_repo_claim_refund(sqlite3 *db, int64_t refund_id, const char *request_id, int64_t now, bool *changed);

// SENT -> new_status: "REQUESTED" (gửi lại sau), "SUCCESS" hoặc "REJECTED". code rỗng thì lưu NULL.
status_t payment_repo_finish_refund(sqlite3 *db, int64_t refund_id, const char *new_status, const char *code,
                                    int64_t now, bool *changed);

#endif
