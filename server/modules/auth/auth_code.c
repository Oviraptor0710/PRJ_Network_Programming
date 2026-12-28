#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include "auth_code.h"

#define CODE_COOLDOWN_SECONDS 60       // giữa hai lần gửi mã cho cùng một email
#define MAX_CODE_ATTEMPTS 5
#define MAX_CODES_PER_PURPOSE 256      // số email có mã cùng lúc; đầy thì bỏ mã cũ nhất

typedef struct {
    char email[EMAIL_SIZE];         // rỗng: ô trống
    time_t created_at;
    int attempts;                   // số lần nhập sai
    char code[EMAIL_CODE_SIZE];
} email_code_t;

// Mỗi việc một bảng riêng: xin nhiều mã đăng ký không đẩy mất mã đặt lại mật khẩu của người khác
static email_code_t codes[CODE_PURPOSE_COUNT][MAX_CODES_PER_PURPOSE];
static pthread_mutex_t codes_lock = PTHREAD_MUTEX_INITIALIZER;

// 6 chữ số ngẫu nhiên. Bỏ các giá trị ở phần dư cuối để mọi mã có xác suất bằng nhau.
static bool make_code(char out[EMAIL_CODE_SIZE]) {
    uint32_t value;
    do {
        if (RAND_bytes((unsigned char *)&value, sizeof(value)) != 1) return false;
    } while (value >= UINT32_MAX - UINT32_MAX % 1000000);
    snprintf(out, EMAIL_CODE_SIZE, "%06u", (unsigned)(value % 1000000));
    return true;
}

// Gọi khi đang giữ codes_lock.
static email_code_t *find_code(code_purpose_t purpose, const char *email) {
    for (int i = 0; i < MAX_CODES_PER_PURPOSE; i++) {
        if (strcmp(codes[purpose][i].email, email) == 0) return &codes[purpose][i];
    }
    return NULL;
}

status_t auth_code_create(code_purpose_t purpose, const char *email, char code[EMAIL_CODE_SIZE], bool *is_too_soon) {
    if (!make_code(code)) return STATUS_INTERNAL_ERROR;
    time_t now = time(NULL);
    pthread_mutex_lock(&codes_lock);
    email_code_t *slot = find_code(purpose, email);
    *is_too_soon = slot != NULL && now - slot->created_at < CODE_COOLDOWN_SECONDS;
    if (!*is_too_soon) {
        if (slot == NULL) {
            slot = &codes[purpose][0];
            for (int i = 1; i < MAX_CODES_PER_PURPOSE; i++) {   // ô trống có created_at 0 nên luôn được chọn trước
                if (codes[purpose][i].created_at < slot->created_at) slot = &codes[purpose][i];
            }
        }
        snprintf(slot->email, sizeof(slot->email), "%s", email);
        slot->created_at = now;
        slot->attempts = 0;
        snprintf(slot->code, sizeof(slot->code), "%s", code);
    }
    pthread_mutex_unlock(&codes_lock);
    return STATUS_OK;
}

bool auth_code_matches(code_purpose_t purpose, const char *email, const char *code) {
    if (strlen(code) != EMAIL_CODE_SIZE - 1) return false;
    time_t now = time(NULL);
    bool matches = false;
    pthread_mutex_lock(&codes_lock);
    // Không xóa mã đã sai đủ số lần, để không xin được ngay mã mới mà đoán tiếp
    email_code_t *slot = find_code(purpose, email);
    if (slot != NULL && slot->attempts < MAX_CODE_ATTEMPTS && now - slot->created_at < EMAIL_CODE_TTL_SECONDS) {
        matches = CRYPTO_memcmp(slot->code, code, EMAIL_CODE_SIZE - 1) == 0;
        if (!matches) slot->attempts++;
    }
    pthread_mutex_unlock(&codes_lock);
    return matches;
}

void auth_code_forget(code_purpose_t purpose, const char *email) {
    pthread_mutex_lock(&codes_lock);
    email_code_t *slot = find_code(purpose, email);
    if (slot != NULL) memset(slot, 0, sizeof(*slot));
    pthread_mutex_unlock(&codes_lock);
}
