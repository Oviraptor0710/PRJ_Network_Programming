#include <stdio.h>
#include <string.h>
#include "log.h"

static int failures = 0;

static void check_redact(const char *name, const char *command, bool is_response, const char *input, const char *expected) {
    char out[LOG_REDACTED_SIZE];
    log_redact(command, is_response, input, out, sizeof(out));
    if (strcmp(out, expected) != 0) {
        printf("FAIL %s\n  vào:  %s\n  ra:   %s\n  cần:  %s\n", name, input, out, expected);
        failures++;
    }
}

static void check_true(const char *name, bool condition) {
    if (!condition) {
        printf("FAIL %s\n", name);
        failures++;
    }
}

// Đọc cả file vào buffer; trả độ dài, hoặc 0 nếu không mở được
static size_t read_file(const char *path, char *buffer, size_t size) {
    FILE *file = fopen(path, "r");
    if (file == NULL) return 0;
    size_t length = fread(buffer, 1, size - 1, file);
    buffer[length] = '\0';
    fclose(file);
    return length;
}

int main(void) {
    // Yêu cầu có mật khẩu hoặc token
    check_redact("LOGIN", "LOGIN", false, "LOGIN|2|hien|matkhau123", "LOGIN|2|hien|***");
    check_redact("REGISTER", "REGISTER", false, "REGISTER|1|hien|a@b.c|secret|0912|123456", "REGISTER|1|hien|a@b.c|***|0912|***");
    check_redact("CHANGE_PASSWORD", "CHANGE_PASSWORD", false, "CHANGE_PASSWORD|4|oldpw123|newpw456", "CHANGE_PASSWORD|4|***|***");
    check_redact("CHANGE_PASSWORD thiếu trường", "CHANGE_PASSWORD", false, "CHANGE_PASSWORD|4|oldpw123", "CHANGE_PASSWORD|***");
    check_redact("UPDATE_PROFILE", "UPDATE_PROFILE", false,
                 "UPDATE_PROFILE|5|a@b.c|0912345678|MR|An|2000-01-01|001204000123|123456",
                 "UPDATE_PROFILE|5|a@b.c|0912345678|MR|An|2000-01-01|***|***");
    check_redact("UPDATE_PROFILE thiếu trường", "UPDATE_PROFILE", false, "UPDATE_PROFILE|5|a@b.c|0912", "UPDATE_PROFILE|***");
    check_redact("RESET_PASSWORD", "RESET_PASSWORD", false, "RESET_PASSWORD|3|a@b.c|123456|matkhau123", "RESET_PASSWORD|3|a@b.c|***|***");
    check_redact("RESET_PASSWORD thiếu trường", "RESET_PASSWORD", false, "RESET_PASSWORD|3|123456|matkhau123", "RESET_PASSWORD|***");
    check_redact("RESUME", "RESUME", false, "RESUME|3|abcd1234", "RESUME|3|***");

    // Phản hồi thành công mang token, link thanh toán, số giấy tờ
    check_redact("LOGIN res", "LOGIN", true, "RES|2|100|OK|7|hien|0|tok123", "RES|2|100|OK|7|hien|0|***");
    check_redact("PROFILE res", "PROFILE", true,
                 "RES|6|100|OK|7|hien|a@b.c|0912|MR|An|2000-01-01|001204000123",
                 "RES|6|100|OK|7|hien|a@b.c|0912|MR|An|2000-01-01|***");
    check_redact("RESUME res", "RESUME", true, "RES|3|100|OK|7|hien|0|tok456", "RES|3|100|OK|7|hien|0|***");
    check_redact("PAY res", "PAY", true, "RES|5|100|OK|https://x?a=1|1797301000", "RES|5|100|OK|***|1797301000");
    check_redact("TICKET_DETAIL res", "TICKET_DETAIL", true, "RES|6|100|OK|738|K7Q2MX|Nguyen|079123456789|VJ123", "RES|6|100|OK|738|K7Q2MX|Nguyen|***|VJ123");

    // Phản hồi lỗi không có dữ liệu nhạy cảm, giữ nguyên
    check_redact("LOGIN error", "LOGIN", true, "RES|2|203|Sai tên đăng nhập hoặc mật khẩu", "RES|2|203|Sai tên đăng nhập hoặc mật khẩu");

    // BOOK: số giấy tờ của từng hành khách ở trường 11, 17, ...
    check_redact("BOOK 2 khách", "BOOK", false,
                 "BOOK|4|ECONOMY|a@b.c|0912345678|10||2|MR|An|2000-01-01|111|12A||MS|Binh|1999-02-02|222|12B|",
                 "BOOK|4|ECONOMY|a@b.c|0912345678|10||2|MR|An|2000-01-01|***|12A||MS|Binh|1999-02-02|***|12B|");

    // Không phân biệt hoa thường: gõ sai chữ hoa vẫn không lộ mật khẩu
    check_redact("login thường", "login", false, "login|2|hien|pw", "login|2|hien|***");

    // Trường rỗng giữ nguyên; lệnh không nhạy cảm giữ nguyên
    check_redact("trường rỗng", "LOGIN", false, "LOGIN|2|hien|", "LOGIN|2|hien|");
    check_redact("PING", "PING", false, "PING|3", "PING|3");
    check_redact("lệnh rỗng", "", false, "|||", "|||");

    // Sai dạng: che cả phần dữ liệu, kể cả khi bí mật rơi vào ô không có trong bảng
    check_redact("LOGIN thiếu request id", "LOGIN", false, "LOGIN|hien|matkhau123", "LOGIN|***");
    check_redact("LOGIN thiếu password", "LOGIN", false, "LOGIN|2|hien", "LOGIN|***");
    check_redact("LOGIN thừa trường", "LOGIN", false, "LOGIN|2|hien|pw|x", "LOGIN|***");
    check_redact("LOGIN request id chữ", "LOGIN", false, "LOGIN|ab|hien|pw", "LOGIN|***");
    check_redact("RESUME thiếu request id", "RESUME", false, "RESUME|abcd1234", "RESUME|***");
    check_redact("REGISTER thiếu mã", "REGISTER", false, "REGISTER|1|hien|a@b.c|secret|0912", "REGISTER|***");
    check_redact("REGISTER thiếu request id", "REGISTER", false, "REGISTER|hien|a@b.c|secret|09|123456", "REGISTER|***");
    check_redact("BOOK thiếu request id", "BOOK", false, "BOOK|ECONOMY|a@b.c|0912345678|10||1|MR|An|2000-01-01|111|12A|", "BOOK|***");
    check_redact("BOOK thiếu trường", "BOOK", false, "BOOK|4|ECONOMY|a@b.c|0912345678|10||1|MR|An|2000-01-01|111", "BOOK|***");
    check_redact("BOOK n sai", "BOOK", false, "BOOK|4|ECONOMY|a@b.c|0912345678|10||x|MR|An|2000-01-01|111|12A|", "BOOK|***");
    check_redact("login thường sai dạng", "login", false, "login|hien|pw", "login|***");
    check_redact("BOOK đúng dạng vẫn che từng trường", "BOOK", false,
                 "BOOK|4|ECONOMY|a@b.c|0912345678|10||1|MR|An|2000-01-01|111|12A|",
                 "BOOK|4|ECONOMY|a@b.c|0912345678|10||1|MR|An|2000-01-01|***|12A|");

    // Hết chỗ: bỏ phần dữ liệu, không ghi dở
    char small[16];
    log_redact("LOGIN", false, "LOGIN|2|hien|matkhau", small, sizeof(small));
    check_true("hết chỗ", strcmp(small, "LOGIN|***") == 0);

    // Tách tên lệnh
    char command[COMMAND_NAME_SIZE];
    log_extract_command("LOGIN|2|hien|pw", command, sizeof(command));
    check_true("extract LOGIN", strcmp(command, "LOGIN") == 0);
    log_extract_command("KHONGCOGIHETDAILAMNHUNGCHUOIDAI|1", command, sizeof(command));
    check_true("extract dài bị cắt", strlen(command) == COMMAND_NAME_SIZE - 1);
    log_extract_command("LOG%49N|2|hien|pw", command, sizeof(command));
    check_true("extract giải %XX", strcmp(command, "LOGIN") == 0);
    log_extract_command("LOGIN%00x|2", command, sizeof(command));
    check_true("extract dừng ở %00", strcmp(command, "LOGIN") == 0);
    log_extract_command("LOG%4", command, sizeof(command));
    check_true("extract % cụt", strcmp(command, "LOG%4") == 0);
    log_extract_command("", command, sizeof(command));
    check_true("extract rỗng", command[0] == '\0');

    // Ghi ra file: có dấu thời gian, che mật khẩu, byte điều khiển bị thay
    const char *path = "build/test_log.out";
    remove(path);
    check_true("log_init", log_init(path) == 0);
    log_message(5, "127.0.0.1:53412", LOG_RECV, "LOGIN", "LOGIN|2|hien|matkhau123");
    log_message(5, "127.0.0.1:53412", LOG_SEND, "LOGIN", "RES|2|100|OK|7|hien|0|tok123\n");
    log_message(5, "127.0.0.1:53412", LOG_RECV, "PING", "PING|3\x1b[31m\rFAKE");
    log_info("%s", "su kien");
    log_close();

    char content[2048];
    size_t length = read_file(path, content, sizeof(content));
    check_true("file có nội dung", length > 0);
    check_true("không lộ mật khẩu", strstr(content, "matkhau123") == NULL);
    check_true("không lộ token", strstr(content, "tok123") == NULL);
    check_true("có RECV đã che", strstr(content, "fd=5 127.0.0.1:53412 RECV LOGIN|2|hien|***\n") != NULL);
    check_true("có SEND đã che", strstr(content, "SEND RES|2|100|OK|7|hien|0|***\n") != NULL);
    check_true("byte điều khiển thành '?'", strstr(content, "PING|3?[31m?FAKE\n") != NULL);
    check_true("có dòng sự kiện", strstr(content, " su kien\n") != NULL);
    // Dấu thời gian: năm 4 chữ số, 'T', múi giờ ±hh:mm ngay trước " fd="
    check_true("có dấu thời gian", strstr(content, "T") != NULL && strstr(content, " fd=5") != NULL);

    if (failures == 0) {
        printf("OK: test_log đạt hết\n");
        return 0;
    }
    printf("%d kiểm tra hỏng\n", failures);
    return 1;
}
