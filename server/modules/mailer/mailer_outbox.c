#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sqlite3.h>
#include "mailer.h"
#include "config.h"
#include "db.h"
#include "log.h"
#include "size_limits.h"

#define MAX_EMAILS_PER_RUN 5
#define MAX_ATTEMPTS 5
#define BASE_RETRY_SECONDS 60

// ---------- Hàng đợi email_outbox ----------

typedef struct {
    int64_t id;
    int attempts;
    char to[EMAIL_SIZE];
    char subject[256];
    char *body;   // malloc, người dùng hàm giải phóng
} outbox_email_t;

static size_t load_due(sqlite3 *db, int64_t now, outbox_email_t emails[]) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db,
            "SELECT id, to_email, subject, body, attempts FROM email_outbox "
            "WHERE status = 'PENDING' AND next_try_at <= ?1 ORDER BY id LIMIT ?2", -1, &stmt, NULL) != SQLITE_OK) {
        log_info("mailer: prepare load_due: %s", sqlite3_errmsg(db));
        return 0;
    }
    sqlite3_bind_int64(stmt, 1, now);
    sqlite3_bind_int(stmt, 2, MAX_EMAILS_PER_RUN);
    size_t count = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW && count < MAX_EMAILS_PER_RUN) {
        outbox_email_t *email = &emails[count];
        email->id = sqlite3_column_int64(stmt, 0);
        snprintf(email->to, sizeof(email->to), "%s", (const char *)sqlite3_column_text(stmt, 1));
        snprintf(email->subject, sizeof(email->subject), "%s", (const char *)sqlite3_column_text(stmt, 2));
        email->body = strdup((const char *)sqlite3_column_text(stmt, 3));
        email->attempts = sqlite3_column_int(stmt, 4);
        if (email->body != NULL) count++;
    }
    sqlite3_finalize(stmt);
    return count;
}

static void record_result(sqlite3 *db, const outbox_email_t *email, status_t result, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    int attempts = email->attempts + 1;
    const char *new_status = result == STATUS_OK ? "SENT" : (attempts >= MAX_ATTEMPTS ? "FAILED" : "PENDING");
    // Chờ 1, 2, 4, 8 phút giữa các lần thử
    int64_t next_try_at = now + (int64_t)BASE_RETRY_SECONDS * (1 << (attempts - 1));
    const char *error = result == STATUS_OK ? NULL : "gửi SMTP không thành công";
    if (sqlite3_prepare_v2(db,
            "UPDATE email_outbox SET status = ?2, attempts = ?3, next_try_at = ?4, last_error = ?5 WHERE id = ?1",
            -1, &stmt, NULL) != SQLITE_OK) {
        log_info("mailer: prepare record_result: %s", sqlite3_errmsg(db));
        return;
    }
    sqlite3_bind_int64(stmt, 1, email->id);
    sqlite3_bind_text(stmt, 2, new_status, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt, 3, attempts);
    sqlite3_bind_int64(stmt, 4, next_try_at);
    if (error == NULL) sqlite3_bind_null(stmt, 5);
    else sqlite3_bind_text(stmt, 5, error, -1, SQLITE_STATIC);
    if (sqlite3_step(stmt) != SQLITE_DONE) log_info("mailer: step record_result: %s", sqlite3_errmsg(db));
    sqlite3_finalize(stmt);
}

void mailer_send_pending(void) {
    if (config_smtp_host() == NULL || config_smtp_from() == NULL) return;   // chưa cấu hình: thư ở lại hàng đợi
    sqlite3 *db = db_get();
    if (db == NULL) return;

    outbox_email_t emails[MAX_EMAILS_PER_RUN];
    size_t count = load_due(db, (int64_t)time(NULL), emails);
    for (size_t i = 0; i < count; i++) {
        status_t result = mailer_send(emails[i].to, emails[i].subject, emails[i].body);
        record_result(db, &emails[i], result, (int64_t)time(NULL));
        log_info("mailer: email %lld %s", (long long)emails[i].id, result == STATUS_OK ? "đã gửi" : "gửi lỗi, sẽ thử lại");
        free(emails[i].body);
    }
}
