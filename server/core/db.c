#include <pthread.h>
#include <stdio.h>
#include "db.h"
#include "log.h"

#define BUSY_TIMEOUT_MS 5000

static const char *db_path = NULL;
static pthread_key_t connection_key;
static pthread_once_t key_once = PTHREAD_ONCE_INIT;

static void close_connection(void *connection) {
    sqlite3_close((sqlite3*)connection);
}

static void create_key(void) {
    pthread_key_create(&connection_key, close_connection);
}

// Mở connection mới; không dùng SQLITE_OPEN_CREATE để sai đường dẫn báo lỗi thay vì tạo file rỗng.
static sqlite3 *open_connection(void) {
    sqlite3 *connection = NULL;
    if (sqlite3_open_v2(db_path, &connection, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK) {
        log_info("db: không mở được %s: %s", db_path, sqlite3_errmsg(connection));
        sqlite3_close(connection);
        return NULL;
    }
    sqlite3_busy_timeout(connection, BUSY_TIMEOUT_MS);
    sqlite3_exec(connection, "PRAGMA foreign_keys = ON;", NULL, NULL, NULL);
    return connection;
}

sqlite3 *db_get(void) {
    pthread_once(&key_once, create_key);
    sqlite3 *connection = pthread_getspecific(connection_key);
    if (connection == NULL) {
        connection = open_connection();
        if (connection != NULL) {
            pthread_setspecific(connection_key, connection);
        }
    }
    return connection;
}

status_t db_status_from_sqlite(int result_code) {
    int primary_code = result_code & 0xFF;   // bỏ phần mở rộng của mã lỗi
    return (primary_code == SQLITE_BUSY || primary_code == SQLITE_LOCKED) ? STATUS_DATABASE_BUSY : STATUS_INTERNAL_ERROR;
}

int db_init(const char *path) {
    db_path = path;
    return db_get() == NULL ? -1 : 0;
}
