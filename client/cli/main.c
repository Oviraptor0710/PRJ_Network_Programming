#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <termios.h>
#include <unistd.h>
#include "client_core.h"

// Client dòng lệnh (docs/project-plan.md commit #6). Luồng chính đọc bàn phím và gửi lệnh, luồng nhận của client_core
// in tin PUSH ngay khi đến. Dùng để thử nghiệp vụ trước khi có giao diện, và để chạy kịch bản kiểm thử tích hợp
// (đọc lệnh từ stdin khi không phải terminal).
//
// Cách gõ lệnh: <LỆNH> <đối số...>. Đối số tách bằng khoảng trắng, hoặc bằng '|' nếu dòng có '|' (khi đối số có khoảng
// trắng, như họ tên). Một dấu '-' đứng riêng là trường rỗng. Ví dụ:
//   search HAN SGN 2026-12-25 - 2 ECONOMY PRICE -
//   book ECONOMY|a@x.vn|101||1|Nguyen Van A||001204000123||

#define LINE_SIZE 4096
#define MAX_ARGS 60

static pthread_mutex_t print_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool interactive = false;
static cc_client_t *client = NULL;

// ---------- Hiển thị ----------

// Số 10 chữ số trong khoảng 2017..2033 là giờ Unix; đổi sang giờ Việt Nam để dễ đọc
static void print_field(const char *text) {
    size_t length = strlen(text);
    bool digits = length == 10;
    for (size_t i = 0; digits && i < length; i++) digits = isdigit((unsigned char)text[i]) != 0;
    if (digits && atoll(text) > 1500000000LL && atoll(text) < 2000000000LL) {
        char formatted[32];
        cc_format_time(text, formatted, sizeof(formatted));
        printf("%s", formatted);
    }
    else {
        printf("%s", text);
    }
}

static void print_fields(const char *const fields[], size_t from, size_t count) {
    for (size_t i = from; i < count; i++) {
        if (i > from) printf(" | ");
        print_field(fields[i]);
    }
}

static void print_response(const cc_response_t *response) {
    pthread_mutex_lock(&print_mutex);
    printf("%s %d %s", response->code < 200 ? "OK " : "ERR", response->code, cc_text(response));
    if (response->head.count > 4) {
        printf(" : ");
        // Link thanh toán dài nhưng người dùng cần nó nguyên vẹn để mở trên trình duyệt
        print_fields((const char *const *)response->head.fields, 4, response->head.count);
    }
    printf("\n");
    for (size_t i = 0; i < response->row_count; i++) {
        printf("  ");
        print_fields((const char *const *)response->rows[i].fields, 2, response->rows[i].count);
        printf("\n");
    }
    fflush(stdout);
    pthread_mutex_unlock(&print_mutex);
}

static void on_push(const char *const fields[], size_t count, void *user) {
    (void)user;
    pthread_mutex_lock(&print_mutex);
    printf("%s<< PUSH %s: ", interactive ? "\n" : "", fields[1]);
    print_fields(fields, 2, count);
    printf("\n");
    if (interactive) {
        printf("> ");
    }
    fflush(stdout);
    pthread_mutex_unlock(&print_mutex);
}

static void on_closed(void *user) {
    (void)user;
    pthread_mutex_lock(&print_mutex);
    printf("%s-- Mất kết nối tới server\n", interactive ? "\n" : "");
    fflush(stdout);
    pthread_mutex_unlock(&print_mutex);
}

// ---------- Nhập liệu ----------

// Đọc một dòng, bỏ LF. Trả false khi hết dữ liệu.
static bool read_line(const char *prompt, char *line, size_t size) {
    if (interactive) {
        pthread_mutex_lock(&print_mutex);
        printf("%s", prompt);
        fflush(stdout);
        pthread_mutex_unlock(&print_mutex);
    }
    if (fgets(line, (int)size, stdin) == NULL) return false;
    line[strcspn(line, "\r\n")] = '\0';
    return true;
}

// Đọc mật khẩu; trên terminal thì tắt hiển thị (docs/protocol.md mục 11.1)
static bool read_password(const char *prompt, char *line, size_t size) {
    struct termios original;
    bool hidden = interactive && tcgetattr(STDIN_FILENO, &original) == 0;
    if (hidden) {
        struct termios silent = original;
        silent.c_lflag &= (tcflag_t)~ECHO;
        tcsetattr(STDIN_FILENO, TCSANOW, &silent);
    }
    bool ok = read_line(prompt, line, size);
    if (hidden) {
        tcsetattr(STDIN_FILENO, TCSANOW, &original);
        printf("\n");
    }
    return ok;
}

// Tách phần đối số của dòng lệnh. '|' nếu có thì tách theo '|', ngược lại theo khoảng trắng. Sửa trực tiếp trong rest.
static size_t split_args(char *rest, char *args[], size_t max_args) {
    size_t count = 0;
    if (strchr(rest, '|') != NULL) {
        char *cursor = rest;
        while (1) {
            if (count == max_args) return count;
            args[count++] = cursor;
            char *separator = strchr(cursor, '|');
            if (separator == NULL) break;
            *separator = '\0';
            cursor = separator + 1;
        }
    }
    else {
        char *token = strtok(rest, " \t");
        while (token != NULL && count < max_args) {
            args[count++] = token;
            token = strtok(NULL, " \t");
        }
    }
    for (size_t i = 0; i < count; i++) {
        if (strcmp(args[i], "-") == 0) args[i] = (char *)"";
    }
    return count;
}

// ---------- Lệnh ----------

static void send_command(const char *command, const char *const args[], size_t count, cc_response_t *out) {
    cc_response_t local;
    cc_response_t *response = out != NULL ? out : &local;
    int result = cc_request(client, command, args, count, response, CC_REQUEST_TIMEOUT_SECONDS);
    if (result != 0) {
        pthread_mutex_lock(&print_mutex);
        printf("ERR %s\n", result == -2 ? "Không gửi được yêu cầu (chưa kết nối hoặc quá dài)" : "Mất kết nối hoặc quá hạn chờ phản hồi");
        pthread_mutex_unlock(&print_mutex);
        memset(response, 0, sizeof(*response));
        return;
    }
    print_response(response);
    if (out == NULL) cc_response_free(response);
}

static void print_help(void) {
    puts("Lệnh (đối số tách bằng khoảng trắng, hoặc bằng '|' nếu có khoảng trắng trong giá trị; '-' là trường rỗng):\n"
         "  register                       đăng ký (hỏi tên, email, điện thoại, mật khẩu hai lần, mã gửi tới email)\n"
         "  login                          đăng nhập (hỏi tên và mật khẩu)\n"
         "  forgot_password                quên mật khẩu: gửi mã 6 chữ số tới email\n"
         "  reset_password                 đặt mật khẩu mới bằng mã đã nhận\n"
         "  profile                        xem hồ sơ tài khoản hiện tại\n"
         "  update_profile <email>|<phone>|<MR|MS|->|<họ tên|->|<ngày sinh|->|<số giấy tờ|->|<mã|->\n"
         "                                 đổi email thì gửi verify_email trước rồi điền mã, giữ email cũ thì mã là -\n"
         "  verify_email <email>           gửi mã xác thực 6 chữ số tới email mới\n"
         "  change_password                đổi mật khẩu khi đang đăng nhập\n"
         "  resume <token>                 đăng nhập lại bằng token\n"
         "  logout | quit | ping\n"
         "  search <từ> <đến> <ngày đi> <ngày về|-> <số khách> <hạng> [PRICE|DURATION|DEPART] [hãng]\n"
         "  compare <từ> <đến> <ngày đi> <số khách> <hạng>\n"
         "  seatmap <flight id> <hạng>\n"
         "  book <hạng>|<email>|<điện thoại>|<flight đi>|<flight về>|<n>|<MR|MS>|<họ tên>|<ngày sinh>|<số giấy tờ>|<ghế đi>|<ghế về>|...\n"
         "  pay <order id>                 lấy link thanh toán VNPAY, mở bằng trình duyệt\n"
         "  order <order id>               xem trạng thái đơn\n"
         "  bookings | list_tickets <mã đặt chỗ> | ticket_detail <số vé>\n"
         "  update_contact <mã đặt chỗ> <email> <điện thoại>  cập nhật liên hệ đặt chỗ\n"
         "  export <số vé> [file.html]     xuất vé ra file HTML để in\n"
         "  cancel_quote <số vé> | cancel_ticket <số vé>\n"
         "  change_quote <số vé> <flight mới> <hạng> | change_ticket <số vé> <flight mới> <hạng> [ghế]\n"
         "  notifications [0|1]            1: chỉ tin chưa đọc (mặc định 1)\n"
         "  mark_read <notification id>\n"
         "  set_flight_status <flight id> <DELAY|RESCHEDULE|CANCEL> <giờ đi mới|-> <lý do>\n"
         "  sleep <giây>                   chờ (để nhận tin PUSH trong kịch bản)\n"
         "  help\n"
         "Mọi lệnh khác được gửi nguyên văn tới server (xem docs/protocol.md).");
}

// Hỏi mật khẩu mới hai lần. Trả false nếu hết dữ liệu hoặc hai lần không giống nhau.
static bool read_new_password(char *password, size_t size) {
    char confirm[LINE_SIZE];
    if (!read_password("Mật khẩu mới (ít nhất 8 ký tự): ", password, size)) return false;
    if (!read_password("Nhập lại mật khẩu: ", confirm, sizeof(confirm))) return false;
    bool matches = strcmp(password, confirm) == 0;
    memset(confirm, 0, sizeof(confirm));
    if (!matches) puts("ERR Hai lần nhập mật khẩu không giống nhau");
    return matches;
}

static void do_register(void) {
    char username[LINE_SIZE], email[LINE_SIZE], phone[LINE_SIZE], password[LINE_SIZE];
    if (!read_line("Tên đăng nhập: ", username, sizeof(username))) return;
    if (!read_line("Email: ", email, sizeof(email))) return;
    if (!read_line("Điện thoại (có thể để trống): ", phone, sizeof(phone))) return;
    if (!read_new_password(password, sizeof(password))) return;

    const char *verify_args[] = { email };
    cc_response_t response;
    send_command("VERIFY_EMAIL", verify_args, 1, &response);
    int code = response.code;
    cc_response_free(&response);
    // Gõ nhầm mã (206) thì hỏi lại, để trống thì thôi
    char email_code[LINE_SIZE];
    while ((code == 100 || code == 206)
           && read_line("Mã 6 chữ số trong email (để trống để hủy): ", email_code, sizeof(email_code)) && email_code[0] != '\0') {
        const char *args[] = { username, email, password, phone, email_code };
        send_command("REGISTER", args, 5, &response);
        code = response.code;
        cc_response_free(&response);
        if (code == 100) break;
    }
    memset(password, 0, sizeof(password));
}

static void do_forgot_password(void) {
    char email[LINE_SIZE];
    if (!read_line("Email đã đăng ký: ", email, sizeof(email))) return;
    const char *args[] = { email };
    send_command("FORGOT_PASSWORD", args, 1, NULL);
}

static void do_reset_password(void) {
    char email[LINE_SIZE], code[LINE_SIZE], password[LINE_SIZE];
    if (!read_line("Email đã đăng ký: ", email, sizeof(email))) return;
    if (!read_line("Mã 6 chữ số trong email: ", code, sizeof(code))) return;
    if (!read_new_password(password, sizeof(password))) return;
    const char *args[] = { email, code, password };
    send_command("RESET_PASSWORD", args, 3, NULL);
    memset(password, 0, sizeof(password));
}

static void do_change_password(void) {
    char old_password[LINE_SIZE], new_password[LINE_SIZE];
    if (!read_password("Mật khẩu hiện tại: ", old_password, sizeof(old_password))) return;
    if (!read_new_password(new_password, sizeof(new_password))) {
        memset(old_password, 0, sizeof(old_password));
        return;
    }
    const char *args[] = { old_password, new_password };
    send_command("CHANGE_PASSWORD", args, 2, NULL);
    memset(old_password, 0, sizeof(old_password));
    memset(new_password, 0, sizeof(new_password));
}

static void do_login(void) {
    char username[LINE_SIZE], password[LINE_SIZE];
    if (!read_line("Tên đăng nhập: ", username, sizeof(username))) return;
    if (!read_password("Mật khẩu: ", password, sizeof(password))) return;
    const char *args[] = { username, password };
    cc_response_t response;
    send_command("LOGIN", args, 2, &response);
    if (response.code == 100) {
        // Nhắc nhận thông báo lúc offline (protocol.md mục 7.5)
        const char *unread[] = { "1" };
        send_command("NOTIFICATIONS", unread, 1, NULL);
    }
    cc_response_free(&response);
    memset(password, 0, sizeof(password));
}

static void do_export(char *args[], size_t count) {
    if (count < 1) {
        puts("Cách dùng: export <số vé> [file.html]");
        return;
    }
    const char *request_args[] = { args[0] };
    cc_response_t response;
    send_command("TICKET_DETAIL", request_args, 1, &response);
    if (response.code == 100) {
        char path[256];
        if (count >= 2) snprintf(path, sizeof(path), "%s", args[1]);
        else snprintf(path, sizeof(path), "ve-%s.html", args[0]);
        if (cc_export_ticket(&response, path) == 0) printf("Đã ghi vé ra %s (mở bằng trình duyệt rồi nhấn Ctrl+P để in)\n", path);
        else printf("ERR Không ghi được file %s\n", path);
    }
    cc_response_free(&response);
}

// Trả false khi cần thoát
static bool run_line(char *line) {
    char *start = line;
    while (*start == ' ' || *start == '\t') start++;
    if (*start == '\0' || *start == '#') return true;

    size_t command_length = strcspn(start, " \t|");
    char command[32];
    if (command_length == 0 || command_length >= sizeof(command)) {
        puts("ERR Lệnh không hợp lệ (gõ help)");
        return true;
    }
    for (size_t i = 0; i < command_length; i++) command[i] = (char)toupper((unsigned char)start[i]);
    command[command_length] = '\0';
    char *rest = start + command_length;
    if (*rest == ' ' || *rest == '\t' || *rest == '|') rest++;

    if (strcmp(command, "HELP") == 0) {
        print_help();
        return true;
    }
    if (strcmp(command, "REGISTER") == 0 && *rest == '\0') {
        do_register();
        return true;
    }
    if (strcmp(command, "LOGIN") == 0 && *rest == '\0') {
        do_login();
        return true;
    }
    if (strcmp(command, "FORGOT_PASSWORD") == 0 && *rest == '\0') {
        do_forgot_password();
        return true;
    }
    if (strcmp(command, "RESET_PASSWORD") == 0 && *rest == '\0') {
        do_reset_password();
        return true;
    }
    if (strcmp(command, "CHANGE_PASSWORD") == 0 && *rest == '\0') {
        do_change_password();
        return true;
    }
    if (strcmp(command, "SLEEP") == 0) {
        sleep((unsigned)atoi(rest));
        return true;
    }

    char *args[MAX_ARGS];
    size_t count = split_args(rest, args, MAX_ARGS);
    if (strcmp(command, "EXPORT") == 0) {
        do_export(args, count);
        return true;
    }
    if (strcmp(command, "NOTIFICATIONS") == 0 && count == 0) {
        args[0] = (char *)"1";
        count = 1;
    }
    send_command(command, (const char *const *)args, count, NULL);
    return strcmp(command, "QUIT") != 0;
}

// ---------- Khởi động ----------

int main(int argc, char *argv[]) {
    interactive = isatty(STDIN_FILENO);
    char host[64] = CC_DEFAULT_HOST;
    int port = CC_DEFAULT_PORT;

    if (argc >= 2 && strcmp(argv[1], "--help") == 0) {
        printf("Cách dùng: %s [host [cổng]]\n  Không có host: dùng %s:%d\n", argv[0], host, port);
        return 0;
    }
    if (argc >= 2) {
        snprintf(host, sizeof(host), "%s", argv[1]);
        if (argc >= 3) port = atoi(argv[2]);
        if (port < 1 || port > 65535) {
            fprintf(stderr, "Cổng không hợp lệ: %s\n", argv[2]);
            return 1;
        }
    }

    client = cc_create(on_push, on_closed, NULL);
    if (client == NULL) return 1;
    int result = cc_connect(client, host, port, "cli-0.1");
    if (result != 0) {
        fprintf(stderr, "Không kết nối được tới %s:%d (mã %d)\n", host, port, result);
        cc_destroy(client);
        return 1;
    }
    printf("Đã kết nối %s:%d, giữ ghế %d giây. Gõ help để xem lệnh.\n", host, port, cc_hold_seconds(client));

    char line[LINE_SIZE];
    while (cc_is_connected(client) && read_line("> ", line, sizeof(line))) {
        if (!run_line(line)) break;
    }
    cc_destroy(client);
    return 0;
}
