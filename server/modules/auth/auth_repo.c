#include <string.h>
#include "auth_repo.h"
#include "db.h"
#include "log.h"

status_t auth_repo_insert_user(sqlite3 *db, const new_user_t *user, int64_t *user_id) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "INSERT INTO users (username, email, phone, password_hash, password_salt, created_at) "
        "VALUES (?1, ?2, ?3, ?4, ?5, ?6)", &stmt, "auth: insert_user");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, user->username, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, user->email, -1, SQLITE_TRANSIENT);
    if (user->phone[0] == '\0') {
        sqlite3_bind_null(stmt, 3);
    }
    else {
        sqlite3_bind_text(stmt, 3, user->phone, -1, SQLITE_TRANSIENT);
    }
    sqlite3_bind_blob(stmt, 4, user->hash, HASH_BYTES, SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt, 5, user->salt, SALT_BYTES, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, user->created_at);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        *user_id = sqlite3_last_insert_rowid(db);
    }
    else if (sqlite3_extended_errcode(db) == SQLITE_CONSTRAINT_UNIQUE) {
        // Thông báo có dạng "UNIQUE constraint failed: users.email"
        status = strstr(sqlite3_errmsg(db), "users.email") != NULL ? STATUS_EMAIL_TAKEN : STATUS_USERNAME_TAKEN;
    }
    else {
        status = db_step_failed(db, rc, "auth: insert_user");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t auth_repo_find_user(sqlite3 *db, const char *username, session_user_t *user,
                             unsigned char hash[HASH_BYTES], unsigned char salt[SALT_BYTES]) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT id, username, is_admin, password_hash, password_salt, email, phone FROM users WHERE username = ?1",
        &stmt, "auth: find_user");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, username, -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        status = STATUS_NOT_FOUND;
    }
    else if (rc != SQLITE_ROW) {
        status = db_step_failed(db, rc, "auth: find_user");
    }
    else if (sqlite3_column_bytes(stmt, 3) != HASH_BYTES || sqlite3_column_bytes(stmt, 4) != SALT_BYTES) {
        log_info("auth: hash hoặc salt của '%s' sai độ dài", username);
        status = STATUS_INTERNAL_ERROR;
    }
    else {
        // Con trỏ từ sqlite3_column_* chỉ sống đến lần step/finalize tiếp theo: chép ra
        user->user_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, user->username, sizeof(user->username));
        user->is_admin = sqlite3_column_int(stmt, 2) != 0;
        db_copy_text(stmt, 5, user->email, sizeof(user->email));
        db_copy_text(stmt, 6, user->phone, sizeof(user->phone));   // NULL thành chuỗi rỗng
        memcpy(hash, sqlite3_column_blob(stmt, 3), HASH_BYTES);
        memcpy(salt, sqlite3_column_blob(stmt, 4), SALT_BYTES);
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t auth_repo_find_user_by_email(sqlite3 *db, const char *email, int64_t *user_id, char username[USERNAME_SIZE]) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, "SELECT id, username FROM users WHERE email = ?1", &stmt, "auth: find_user_by_email");
    if (status != STATUS_OK) return status;
    sqlite3_bind_text(stmt, 1, email, -1, SQLITE_TRANSIENT);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *user_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, username, USERNAME_SIZE);
    }
    else {
        status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "auth: find_user_by_email");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t auth_repo_update_password(sqlite3 *db, int64_t user_id, const unsigned char hash[HASH_BYTES],
                                   const unsigned char salt[SALT_BYTES]) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db, "UPDATE users SET password_hash = ?2, password_salt = ?3 WHERE id = ?1",
                                 &stmt, "auth: update_password");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, user_id);
    sqlite3_bind_blob(stmt, 2, hash, HASH_BYTES, SQLITE_TRANSIENT);
    sqlite3_bind_blob(stmt, 3, salt, SALT_BYTES, SQLITE_TRANSIENT);
    return db_finish(db, stmt, "auth: update_password");
}

static void bind_optional_text(sqlite3_stmt *stmt, int index, const char *value) {
    if (value == NULL || value[0] == '\0') {
        sqlite3_bind_null(stmt, index);
    }
    else {
        sqlite3_bind_text(stmt, index, value, -1, SQLITE_TRANSIENT);
    }
}

status_t auth_repo_find_profile(sqlite3 *db, int64_t user_id, auth_profile_t *profile) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT id, username, email, phone, title, full_name, birth_date, id_number FROM users WHERE id = ?1",
        &stmt, "auth: find_profile");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, user_id);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        memset(profile, 0, sizeof(*profile));
        profile->user_id = sqlite3_column_int64(stmt, 0);
        db_copy_text(stmt, 1, profile->username, sizeof(profile->username));
        db_copy_text(stmt, 2, profile->email, sizeof(profile->email));
        db_copy_text(stmt, 3, profile->phone, sizeof(profile->phone));
        db_copy_text(stmt, 4, profile->title, sizeof(profile->title));
        db_copy_text(stmt, 5, profile->full_name, sizeof(profile->full_name));
        db_copy_text(stmt, 6, profile->birth_date, sizeof(profile->birth_date));
        db_copy_text(stmt, 7, profile->identity_number, sizeof(profile->identity_number));
    }
    else {
        status = rc == SQLITE_DONE ? STATUS_NOT_FOUND : db_step_failed(db, rc, "auth: find_profile");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t auth_repo_update_profile(sqlite3 *db, int64_t user_id, const auth_profile_update_t *update) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "UPDATE users SET email = ?2, phone = ?3, title = ?4, full_name = ?5, birth_date = ?6, id_number = ?7 "
        "WHERE id = ?1", &stmt, "auth: update_profile");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, user_id);
    sqlite3_bind_text(stmt, 2, update->email, -1, SQLITE_TRANSIENT);
    bind_optional_text(stmt, 3, update->phone);
    bind_optional_text(stmt, 4, update->title);
    bind_optional_text(stmt, 5, update->full_name);
    bind_optional_text(stmt, 6, update->birth_date);
    bind_optional_text(stmt, 7, update->identity_number);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        status = STATUS_OK;
    }
    else if (sqlite3_extended_errcode(db) == SQLITE_CONSTRAINT_UNIQUE) {
        status = STATUS_EMAIL_TAKEN;
    }
    else {
        status = db_step_failed(db, rc, "auth: update_profile");
    }
    sqlite3_finalize(stmt);
    return status;
}

status_t auth_repo_get_password(sqlite3 *db, int64_t user_id, unsigned char hash[HASH_BYTES],
                                unsigned char salt[SALT_BYTES]) {
    sqlite3_stmt *stmt = NULL;
    status_t status = db_prepare(db,
        "SELECT password_hash, password_salt FROM users WHERE id = ?1", &stmt, "auth: get_password");
    if (status != STATUS_OK) return status;
    sqlite3_bind_int64(stmt, 1, user_id);

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        status = STATUS_NOT_FOUND;
    }
    else if (rc != SQLITE_ROW) {
        status = db_step_failed(db, rc, "auth: get_password");
    }
    else if (sqlite3_column_bytes(stmt, 0) != HASH_BYTES || sqlite3_column_bytes(stmt, 1) != SALT_BYTES) {
        log_info("auth: hash hoặc salt của user_id=%lld sai độ dài", (long long)user_id);
        status = STATUS_INTERNAL_ERROR;
    }
    else {
        memcpy(hash, sqlite3_column_blob(stmt, 0), HASH_BYTES);
        memcpy(salt, sqlite3_column_blob(stmt, 1), SALT_BYTES);
    }
    sqlite3_finalize(stmt);
    return status;
}
