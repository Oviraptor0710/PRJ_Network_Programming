#include <stdlib.h>
#include <time.h>
#include "mailer.h"
#include "mailer_repo.h"
#include "config.h"
#include "db.h"
#include "log.h"

#define MAX_EMAILS_PER_RUN 5
#define MAX_ATTEMPTS 5
#define BASE_RETRY_SECONDS 60

// ---------- Hàng đợi email_outbox ----------

status_t mailer_queue_email(sqlite3 *db, const char *to_email, const char *subject, const char *body, int64_t now) {
    return mailer_repo_insert(db, to_email, subject, body, now);
}

// Quyết định trạng thái và giờ thử lại sau một lần gửi. Lỗi database đã được ghi log: thư sẽ được gửi lại ở lần sau.
static void record_result(sqlite3 *db, const outbox_email_t *email, status_t result, int64_t now) {
    int attempts = email->attempts + 1;
    const char *new_status = result == STATUS_OK ? "SENT" : (attempts >= MAX_ATTEMPTS ? "FAILED" : "PENDING");
    // Chờ 1, 2, 4, 8 phút giữa các lần thử
    int64_t next_try_at = now + (int64_t)BASE_RETRY_SECONDS * (1 << (attempts - 1));
    const char *error = result == STATUS_OK ? NULL : "gửi SMTP không thành công";
    mailer_repo_update(db, email->id, new_status, attempts, next_try_at, error);
}

void mailer_send_pending(void) {
    if (config_smtp_host() == NULL || config_smtp_from() == NULL) return;   // chưa cấu hình: thư ở lại hàng đợi
    sqlite3 *db = db_get();
    if (db == NULL) return;

    outbox_email_t emails[MAX_EMAILS_PER_RUN];
    size_t count = mailer_repo_load_due(db, (int64_t)time(NULL), emails, MAX_EMAILS_PER_RUN);
    for (size_t i = 0; i < count; i++) {
        status_t result = mailer_send(emails[i].to, emails[i].subject, emails[i].body);
        record_result(db, &emails[i], result, (int64_t)time(NULL));
        log_info("mailer: email %lld %s", (long long)emails[i].id, result == STATUS_OK ? "đã gửi" : "gửi lỗi, sẽ thử lại");
        free(emails[i].body);
    }
}
