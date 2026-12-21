#include <errno.h>
#include <stdlib.h>
#include "config.h"

#define DEFAULT_HOLD_SECONDS 900
#define DEFAULT_LOG_PATH "server.log"
#define DEFAULT_DB_PATH "build/flight.db"

int config_hold_seconds(void) {
    const char *text = getenv("HOLD_SECONDS");
    if (text == NULL) return DEFAULT_HOLD_SECONDS;

    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < 1 || value > 86400) {
        return DEFAULT_HOLD_SECONDS;
    }
    return (int)value;
}

const char *config_log_path(void) {
    const char *path = getenv("LOG_FILE");
    if (path == NULL || path[0] == '\0') return DEFAULT_LOG_PATH;
    return path;
}

const char *config_db_path(void) {
    const char *path = getenv("DB_PATH");
    if (path == NULL || path[0] == '\0') return DEFAULT_DB_PATH;
    return path;
}
