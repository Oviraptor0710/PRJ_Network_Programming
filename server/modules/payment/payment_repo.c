#include <string.h>
#include "payment_repo.h"
#include "db.h"

// ---------- Bảng payments ----------

status_t payment_repo_insert(sqlite3 *db, int64_t order_id, const char *txn_ref, int64_t amount, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO payments (order_id, txn_ref, amount, status, created_at) VALUES (?1, ?2, ?3, 'PENDING', ?4)",
        &stmt, "payment: insert");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    sqlite3_bind_text(stmt, 2, txn_ref, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, amount);
    sqlite3_bind_int64(stmt, 4, now);
    return db_finish(db, stmt, "payment: insert");
}

status_t payment_repo_find_pending(sqlite3 *db, int64_t order_id, char txn_ref[TXN_REF_SIZE], int64_t *created_at) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT txn_ref, created_at FROM payments WHERE order_id = ?1 AND status = 'PENDING' ORDER BY id DESC LIMIT 1",
        &stmt, "payment: find_pending");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, order_id);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        db_copy_text(stmt, 0, txn_ref, TXN_REF_SIZE);
        *created_at = sqlite3_column_int64(stmt, 1);
    }
    else {
        status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "payment: find_pending");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t payment_repo_find_by_txn_ref(sqlite3 *db, const char *txn_ref, payment_row_t *row) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, "SELECT id, order_id, amount, status FROM payments WHERE txn_ref = ?1", &stmt,
                                 "payment: find_by_txn_ref");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, txn_ref, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        row->payment_id = sqlite3_column_int64(stmt, 0);
        row->order_id = sqlite3_column_int64(stmt, 1);
        row->amount = sqlite3_column_int64(stmt, 2);
        db_copy_text(stmt, 3, row->status, sizeof(row->status));
    }
    else {
        status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "payment: find_by_txn_ref");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t payment_repo_get_order_view(sqlite3 *db, const char *txn_ref, payment_order_view_t *view) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT o.status, b.code, p.amount FROM payments p JOIN orders o ON o.id = p.order_id "
        "JOIN bookings b ON b.id = o.booking_id WHERE p.txn_ref = ?1", &stmt, "payment: get_order_view");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, txn_ref, -1, SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        db_copy_text(stmt, 0, view->order_status, sizeof(view->order_status));
        db_copy_text(stmt, 1, view->booking_code, sizeof(view->booking_code));
        view->amount = sqlite3_column_int64(stmt, 2);
    }
    else {
        status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "payment: get_order_view");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t payment_repo_record_outcome(sqlite3 *db, int64_t payment_id, const char *old_status, const char *new_status,
                                     const payment_outcome_t *outcome, int64_t now, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE payments SET status = ?3, vnp_transaction_no = NULLIF(?4, ''), bank_code = NULLIF(?5, ''), "
        "response_code = NULLIF(?6, ''), paid_at = ?7, ipn_received_at = COALESCE(ipn_received_at, ?8) "
        "WHERE id = ?1 AND status = ?2", &stmt, "payment: record_outcome");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, payment_id);
    sqlite3_bind_text(stmt, 2, old_status, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, new_status, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, outcome->transaction_no, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, outcome->bank_code, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, outcome->response_code, -1, SQLITE_TRANSIENT);
    if (strcmp(new_status, "SUCCESS") == 0) sqlite3_bind_int64(stmt, 7, now);
    else sqlite3_bind_null(stmt, 7);
    if (outcome->is_ipn) sqlite3_bind_int64(stmt, 8, now);
    else sqlite3_bind_null(stmt, 8);
    status = db_finish(db, stmt, "payment: record_outcome");
    if (status == STATUS_OK) *changed = sqlite3_changes(db) == 1;
    return status;
}

status_t payment_repo_list_verifying(sqlite3 *db, int64_t now, int64_t queried_before, verifying_payment_t rows[], size_t max_rows,
                                     size_t *count) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT o.id, p.id, p.txn_ref, p.created_at, p.amount, o.hold_expires_at "
        "FROM orders o JOIN payments p ON p.order_id = o.id "
        "WHERE o.id IN (SELECT id FROM orders WHERE status = 'VERIFYING' UNION ALL "
                       "SELECT id FROM orders WHERE status = 'EXPIRED' AND verify_deadline > ?3) "
        "AND p.status = 'PENDING' AND COALESCE(p.queried_at, 0) <= ?1 "
        "ORDER BY COALESCE(p.queried_at, 0), p.id LIMIT ?2", &stmt, "payment: list_verifying");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, queried_before);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)max_rows);
    sqlite3_bind_int64(stmt, 3, now);

    *count = 0;
    int rc = SQLITE_ROW;
    while (*count < max_rows && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        verifying_payment_t *row = &rows[(*count)++];
        row->order_id = sqlite3_column_int64(stmt, 0);
        row->payment_id = sqlite3_column_int64(stmt, 1);
        db_copy_text(stmt, 2, row->txn_ref, sizeof(row->txn_ref));
        row->created_at = sqlite3_column_int64(stmt, 3);
        row->amount = sqlite3_column_int64(stmt, 4);
        row->hold_expires_at = sqlite3_column_int64(stmt, 5);
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) status = db_step_failed(db, rc, "payment: list_verifying");
    sqlite3_finalize(stmt);
    return status;
}

status_t payment_repo_mark_queried(sqlite3 *db, int64_t payment_id, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, "UPDATE payments SET queried_at = ?2 WHERE id = ?1", &stmt,
                                 "payment: mark_queried");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, payment_id);
    sqlite3_bind_int64(stmt, 2, now);
    return db_finish(db, stmt, "payment: mark_queried");
}

// ---------- Bảng refunds ----------

status_t payment_repo_insert_late_refund(sqlite3 *db, int64_t payment_id, int64_t amount, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO refunds (payment_id, ticket_id, amount, fee, reason, status, created_at, updated_at) "
        "VALUES (?1, NULL, ?2, 0, 'LATE_PAYMENT', 'REQUESTED', ?3, ?3)", &stmt, "payment: insert_late_refund");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, payment_id);
    sqlite3_bind_int64(stmt, 2, amount);
    sqlite3_bind_int64(stmt, 3, now);
    return db_finish(db, stmt, "payment: insert_late_refund");
}

status_t payment_repo_list_requested_refunds(sqlite3 *db, int64_t retry_before, refund_job_t jobs[], size_t max_jobs,
                                             size_t *count) {
    // request_id còn NULL nghĩa là chưa gửi lần nào: gửi ngay, không phải chờ
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT r.id, r.ticket_id, r.amount, p.txn_ref, p.vnp_transaction_no, p.created_at, p.amount, "
               "b.user_id, t.ticket_no, b.code "
        "FROM refunds r "
        "JOIN payments p ON p.id = r.payment_id "
        "JOIN orders o ON o.id = p.order_id "
        "JOIN bookings b ON b.id = o.booking_id "
        "LEFT JOIN tickets t ON t.id = r.ticket_id "
        "WHERE r.status = 'REQUESTED' AND (r.request_id IS NULL OR r.updated_at <= ?1) "
        "ORDER BY r.id LIMIT ?2", &stmt, "payment: list_requested_refunds");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, retry_before);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)max_jobs);

    *count = 0;
    int rc = SQLITE_ROW;
    while (*count < max_jobs && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        refund_job_t *job = &jobs[(*count)++];
        job->refund_id = sqlite3_column_int64(stmt, 0);
        job->ticket_id = sqlite3_column_int64(stmt, 1);          // cột NULL đọc ra 0
        job->amount = sqlite3_column_int64(stmt, 2);
        db_copy_text(stmt, 3, job->txn_ref, sizeof(job->txn_ref));
        db_copy_text(stmt, 4, job->transaction_no, sizeof(job->transaction_no));
        job->payment_created_at = sqlite3_column_int64(stmt, 5);
        job->payment_amount = sqlite3_column_int64(stmt, 6);
        job->user_id = sqlite3_column_int64(stmt, 7);
        db_copy_text(stmt, 8, job->ticket_no, sizeof(job->ticket_no));
        db_copy_text(stmt, 9, job->booking_code, sizeof(job->booking_code));
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) status = db_step_failed(db, rc, "payment: list_requested_refunds");
    sqlite3_finalize(stmt);
    return status;
}

status_t payment_repo_claim_refund(sqlite3 *db, int64_t refund_id, const char *request_id, int64_t now, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE refunds SET status = 'SENT', request_id = ?2, updated_at = ?3 WHERE id = ?1 AND status = 'REQUESTED'",
        &stmt, "payment: claim_refund");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, refund_id);
    sqlite3_bind_text(stmt, 2, request_id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, now);
    status = db_finish(db, stmt, "payment: claim_refund");
    if (status == STATUS_OK) *changed = sqlite3_changes(db) == 1;
    return status;
}

status_t payment_repo_finish_refund(sqlite3 *db, int64_t refund_id, const char *new_status, const char *code,
                                    int64_t now, bool *changed) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE refunds SET status = ?2, response_code = NULLIF(?3, ''), updated_at = ?4 "
        "WHERE id = ?1 AND status = 'SENT'", &stmt, "payment: finish_refund");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, refund_id);
    sqlite3_bind_text(stmt, 2, new_status, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, code, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, now);
    status = db_finish(db, stmt, "payment: finish_refund");
    if (status == STATUS_OK) *changed = sqlite3_changes(db) == 1;
    return status;
}
