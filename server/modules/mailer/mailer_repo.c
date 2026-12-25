#include <string.h>
#include "mailer_repo.h"
#include "db.h"

status_t mailer_repo_insert(sqlite3 *db, const char *to_email, const char *subject, const char *body, int64_t now) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO email_outbox (to_email, subject, body, next_try_at, created_at) VALUES (?1, ?2, ?3, ?4, ?4)",
        &stmt, "mailer: insert");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, to_email, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, subject, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, body, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, now);
    return db_finish(db, stmt, "mailer: insert");
}

size_t mailer_repo_load_due(sqlite3 *db, int64_t now, outbox_email_t emails[], size_t max_emails) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT id, to_email, subject, body, attempts FROM email_outbox "
        "WHERE status = 'PENDING' AND next_try_at <= ?1 ORDER BY id LIMIT ?2", &stmt, "mailer: load_due");
    if (status != STATUS_OK) return 0;
    sqlite3_bind_int64(stmt, 1, now);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)max_emails);
    size_t count = 0;
    int rc = SQLITE_ROW;
    while (count < max_emails && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        outbox_email_t *email = &emails[count];
        email->id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, email->to, sizeof(email->to));
        db_copy_text(stmt, 2, email->subject, sizeof(email->subject));
        email->body = strdup((const char *)sqlite3_column_text(stmt, 3));
        email->attempts = sqlite3_column_int(stmt, 4);
        if (email->body != NULL) count++;
    }
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) db_step_failed(db, rc, "mailer: load_due");
    sqlite3_finalize(stmt);
    return count;
}

status_t mailer_repo_update(sqlite3 *db, int64_t email_id, const char *new_status, int attempts, int64_t next_try_at,
                            const char *error) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE email_outbox SET status = ?2, attempts = ?3, next_try_at = ?4, last_error = ?5 WHERE id = ?1",
        &stmt, "mailer: update");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, email_id);
    sqlite3_bind_text(stmt, 2, new_status, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, attempts);
    sqlite3_bind_int64(stmt, 4, next_try_at);
    if (error == NULL) sqlite3_bind_null(stmt, 5);
    else sqlite3_bind_text(stmt, 5, error, -1, SQLITE_TRANSIENT);
    return db_finish(db, stmt, "mailer: update");
}
