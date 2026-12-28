#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include "auth.h"
#include "fixture.h"
#include "register_user.h"

#define CASE_PREFIX "AU"
#include "cases.h"

// Kiểm thử xác thực email, đặt lại mật khẩu, hồ sơ (docs/protocol.md mục 7.1) trên database thật tạo từ db/schema.sql.
// Chạy từ thư mục gốc của dự án: make test

#define TEST_DB "build/test_auth.db"

// Thay time() của thư viện C để thử hạn mã và khoảng chờ mà không phải đợi thật
static time_t clock_offset = 0;
time_t time(time_t *out) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    time_t value = now.tv_sec + clock_offset;
    if (out != NULL) *out = value;
    return value;
}

// Mã đặt lại mật khẩu trong email mới nhất của hàng đợi
static void latest_code(char out[EMAIL_CODE_SIZE]) {
    read_latest_code("mật khẩu: ", out);
}

static void wrong_code(const char *code, char out[EMAIL_CODE_SIZE]) {
    snprintf(out, EMAIL_CODE_SIZE, "%s", code);
    out[0] = out[0] == '9' ? '0' : (char)(out[0] + 1);
}

static void test_verify_email(int64_t *user_id) {
    check_int("xác thực khi chưa cấu hình SMTP", auth_request_email_verification("hien@x.vn"), STATUS_GATEWAY_UNAVAILABLE);
    setenv("SMTP_HOST", "127.0.0.1", 1);
    setenv("SMTP_FROM", "noreply@x.vn", 1);
    check_int("xác thực email sai dạng", auth_request_email_verification("khong-phai-email"), STATUS_INVALID_VALUE);
    check_int("xác thực email đã có tài khoản", auth_request_email_verification("A@x.vn"), STATUS_EMAIL_TAKEN);
    check_int("các lỗi trên không gửi thư", query_int("SELECT count(*) FROM email_outbox"), 0);
    check_int("chưa xin mã thì không đăng ký được", auth_register("hien1", "hien@x.vn", "matkhaucu", "", "000000", user_id),
              STATUS_EMAIL_CODE_INVALID);

    int64_t unused_id;
    char code[EMAIL_CODE_SIZE], bad[EMAIL_CODE_SIZE];
    check_int("xin mã xác thực, email viết hoa", auth_request_email_verification("HIEN@x.vn"), STATUS_OK);
    check_int("xin lại ngay vẫn báo OK", auth_request_email_verification("hien@x.vn"), STATUS_OK);
    check_int("chỉ có một thư", query_int("SELECT count(*) FROM email_outbox WHERE to_email = 'hien@x.vn'"), 1);
    read_latest_code("Mã xác thực email: ", code);
    wrong_code(code, bad);
    check_int("đăng ký không có mã", auth_register("hien1", "hien@x.vn", "matkhaucu", "", "", user_id), STATUS_EMAIL_CODE_INVALID);
    check_int("đăng ký mã sai", auth_register("hien1", "hien@x.vn", "matkhaucu", "", bad, user_id), STATUS_EMAIL_CODE_INVALID);
    check_int("mã của email khác", auth_register("hien1", "khac@x.vn", "matkhaucu", "", code, user_id), STATUS_EMAIL_CODE_INVALID);
    check_int("mã xác thực không đặt lại được mật khẩu người khác", auth_reset_password("a@x.vn", code, "matkhaumoi"),
              STATUS_EMAIL_CODE_INVALID);
    check_int("chưa có tài khoản nào được tạo", query_int("SELECT count(*) FROM users"), 1);

    // Tên đăng nhập trùng thì đổi tên rồi dùng lại cùng mã
    run_sql(db_get(), "INSERT INTO users (username, email, password_hash, password_salt, created_at) VALUES "
                      "('tencu1', 'cu@x.vn', x'00', x'00', 1)");
    check_int("trùng tên đăng nhập", auth_register("tencu1", "hien@x.vn", "matkhaucu", "", code, user_id), STATUS_USERNAME_TAKEN);
    check_int("đăng ký với mã đúng", auth_register("hien1", "Hien@x.vn", "matkhaucu", "", code, user_id), STATUS_OK);
    check_int("mã xác thực chỉ dùng một lần", auth_register("hien2", "hien@x.vn", "matkhaucu", "", code, &unused_id),
              STATUS_EMAIL_CODE_INVALID);

    // Sai 5 lần và quá 10 phút
    check_int("xin mã cho email khác", auth_request_email_verification("moi@x.vn"), STATUS_OK);
    read_latest_code("Mã xác thực email: ", code);
    wrong_code(code, bad);
    for (int i = 0; i < 5; i++) auth_register("nguoimoi", "moi@x.vn", "matkhaucu", "", bad, &unused_id);
    check_int("sai 5 lần thì mã xác thực hỏng", auth_register("nguoimoi", "moi@x.vn", "matkhaucu", "", code, &unused_id),
              STATUS_EMAIL_CODE_INVALID);
    clock_offset += 61;
    check_int("sau 60 giây xin mã mới", auth_request_email_verification("moi@x.vn"), STATUS_OK);
    read_latest_code("Mã xác thực email: ", code);
    clock_offset += 601;
    check_int("quá 10 phút thì mã xác thực hết hạn", auth_register("nguoimoi", "moi@x.vn", "matkhaucu", "", code, &unused_id),
              STATUS_EMAIL_CODE_INVALID);

    unsetenv("SMTP_HOST");
    unsetenv("SMTP_FROM");
    run_sql(db_get(), "DELETE FROM email_outbox");
}

static void test_request(void) {
    check_int("chưa cấu hình SMTP", auth_request_password_reset("hien@x.vn"), STATUS_GATEWAY_UNAVAILABLE);
    setenv("SMTP_HOST", "127.0.0.1", 1);
    setenv("SMTP_FROM", "noreply@x.vn", 1);

    check_int("email sai dạng", auth_request_password_reset("khong-phai-email"), STATUS_INVALID_VALUE);
    check_int("email lạ vẫn báo OK", auth_request_password_reset("la@x.vn"), STATUS_OK);
    check_int("email lạ không có thư", query_int("SELECT count(*) FROM email_outbox"), 0);

    check_int("xin mã, email viết hoa", auth_request_password_reset("HIEN@x.vn"), STATUS_OK);
    check_int("có một thư tới đúng email", query_int("SELECT count(*) FROM email_outbox WHERE to_email = 'hien@x.vn'"), 1);
    check_int("thư có tên đăng nhập", query_int("SELECT count(*) FROM email_outbox WHERE body LIKE '%hien1%'"), 1);
    check_int("xin lại ngay vẫn báo OK", auth_request_password_reset("hien@x.vn"), STATUS_OK);
    check_int("xin lại ngay không gửi thêm", query_int("SELECT count(*) FROM email_outbox"), 1);
}

static void test_reset(void) {
    int sockets[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, sockets);
    conn_t conn;
    conn_init(&conn, sockets[0]);
    session_user_t user;
    check_int("đăng nhập bằng mật khẩu cũ", auth_login("hien1", "matkhaucu", &conn, &user), STATUS_OK);

    char code[EMAIL_CODE_SIZE], bad[EMAIL_CODE_SIZE];
    latest_code(code);
    wrong_code(code, bad);
    check_int("mã sai", auth_reset_password("hien@x.vn", bad, "matkhaumoi"), STATUS_EMAIL_CODE_INVALID);
    check_int("mã thiếu số", auth_reset_password("hien@x.vn", "123", "matkhaumoi"), STATUS_EMAIL_CODE_INVALID);
    check_int("email lạ trả cùng mã lỗi", auth_reset_password("la@x.vn", code, "matkhaumoi"), STATUS_EMAIL_CODE_INVALID);
    check_int("mã của người khác", auth_reset_password("a@x.vn", code, "matkhaumoi"), STATUS_EMAIL_CODE_INVALID);
    check_int("mật khẩu mới quá ngắn", auth_reset_password("hien@x.vn", code, "ngan"), STATUS_WEAK_PASSWORD);
    check_int("đổi mật khẩu", auth_reset_password("Hien@x.vn", code, "matkhaumoi"), STATUS_OK);
    check_int("mã chỉ dùng một lần", auth_reset_password("hien@x.vn", code, "matkhaukhac"), STATUS_EMAIL_CODE_INVALID);

    char line[128] = "";
    ssize_t length = recv(sockets[1], line, sizeof(line) - 1, MSG_DONTWAIT);
    check_true("phiên cũ bị ngắt", length > 0 && strstr(line, "PUSH|SESSION|KICKED|") == line);
    check_int("token cũ hết hiệu lực", session_resume(user.token, &conn, &user), STATUS_SESSION_INVALID);
    check_int("mật khẩu cũ bị từ chối", auth_login("hien1", "matkhaucu", &conn, &user), STATUS_BAD_CREDENTIALS);
    check_int("mật khẩu mới dùng được", auth_login("hien1", "matkhaumoi", &conn, &user), STATUS_OK);
    session_close(user.user_id, &conn);
    conn_destroy(&conn);
    close(sockets[0]);
    close(sockets[1]);
}

static void test_limits(void) {
    char code[EMAIL_CODE_SIZE], bad[EMAIL_CODE_SIZE];
    check_int("xin mã mới", auth_request_password_reset("hien@x.vn"), STATUS_OK);
    latest_code(code);
    wrong_code(code, bad);
    for (int i = 0; i < 5; i++) auth_reset_password("hien@x.vn", bad, "matkhauxxx");
    check_int("sai 5 lần thì mã đúng cũng hỏng", auth_reset_password("hien@x.vn", code, "matkhauxxx"), STATUS_EMAIL_CODE_INVALID);

    long long count = query_int("SELECT count(*) FROM email_outbox");
    auth_request_password_reset("hien@x.vn");
    check_int("sai 5 lần không xin được mã ngay", query_int("SELECT count(*) FROM email_outbox"), count);
    clock_offset += 61;
    auth_request_password_reset("hien@x.vn");
    check_int("sau 60 giây xin được mã mới", query_int("SELECT count(*) FROM email_outbox"), count + 1);

    latest_code(code);
    clock_offset += 601;
    check_int("quá 10 phút thì mã hết hạn", auth_reset_password("hien@x.vn", code, "matkhauxxx"), STATUS_EMAIL_CODE_INVALID);
}

static void test_profile_and_password(int64_t user_id) {
    auth_profile_t profile;
    check_int("đọc hồ sơ ban đầu", auth_get_profile(user_id, &profile), STATUS_OK);
    check_true("username đúng", strcmp(profile.username, "hien1") == 0);
    check_true("email đúng", strcmp(profile.email, "hien@x.vn") == 0);
    check_true("các trường tùy chọn ban đầu rỗng",
               profile.phone[0] == '\0' && profile.title[0] == '\0' && profile.full_name[0] == '\0'
               && profile.birth_date[0] == '\0' && profile.identity_number[0] == '\0');

    // Các lỗi định dạng
    auth_profile_update_t bad_email = { .email = "khong-hop-le", .phone = "", .title = "", .full_name = "", .birth_date = "", .identity_number = "", .email_code = "" };
    check_int("sửa email sai dạng", auth_update_profile(user_id, &bad_email), STATUS_INVALID_VALUE);
    auth_profile_update_t bad_title = { .email = "hien@x.vn", .phone = "", .title = "DR", .full_name = "", .birth_date = "", .identity_number = "", .email_code = "" };
    check_int("danh xưng sai", auth_update_profile(user_id, &bad_title), STATUS_INVALID_VALUE);
    auth_profile_update_t bad_birth = { .email = "hien@x.vn", .phone = "", .title = "", .full_name = "", .birth_date = "2026-02-30", .identity_number = "", .email_code = "" };
    check_int("ngày sinh không có thật", auth_update_profile(user_id, &bad_birth), STATUS_INVALID_VALUE);
    auth_profile_update_t future_birth = { .email = "hien@x.vn", .phone = "", .title = "", .full_name = "", .birth_date = "2099-01-01", .identity_number = "", .email_code = "" };
    check_int("ngày sinh ở tương lai", auth_update_profile(user_id, &future_birth), STATUS_INVALID_VALUE);

    // Email trùng với tài khoản khác (a@x.vn có sẵn trong fixture)
    auth_profile_update_t taken_email = { .email = "A@X.VN", .phone = "", .title = "", .full_name = "", .birth_date = "", .identity_number = "", .email_code = "" };
    check_int("không xin được mã cho email của người khác", auth_request_email_verification("A@X.VN"), STATUS_EMAIL_TAKEN);
    check_int("đổi sang email của người khác", auth_update_profile(user_id, &taken_email), STATUS_EMAIL_CODE_INVALID);

    // Cập nhật đầy đủ hồ sơ + kiểm tra phiên RESUME nhận email/phone mới
    int sockets[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, sockets);
    conn_t conn;
    conn_init(&conn, sockets[0]);
    session_user_t user;
    check_int("đăng nhập trước khi sửa hồ sơ", auth_login("hien1", "matkhaumoi", &conn, &user), STATUS_OK);

    auth_profile_update_t full = {
        .email = "HIEN.NEW@x.vn", .phone = "+84912345678", .title = "MR",
        .full_name = "Nguyễn Văn Hiền", .birth_date = "2004-03-15", .identity_number = "001204000123",
        .email_code = ""
    };
    check_int("đổi email không có mã", auth_update_profile(user_id, &full), STATUS_EMAIL_CODE_INVALID);
    check_int("xin mã cho email mới", auth_request_email_verification("hien.new@x.vn"), STATUS_OK);
    char code[EMAIL_CODE_SIZE], bad[EMAIL_CODE_SIZE];
    read_latest_code("Mã xác thực email: ", code);
    wrong_code(code, bad);
    full.email_code = bad;
    check_int("đổi email mã sai", auth_update_profile(user_id, &full), STATUS_EMAIL_CODE_INVALID);
    full.email_code = code;
    check_int("cập nhật hồ sơ đầy đủ", auth_update_profile(user_id, &full), STATUS_OK);
    check_int("đọc lại hồ sơ", auth_get_profile(user_id, &profile), STATUS_OK);
    check_true("email được lưu chữ thường", strcmp(profile.email, "hien.new@x.vn") == 0);
    check_true("phone đã lưu", strcmp(profile.phone, "+84912345678") == 0);
    check_true("title đã lưu", strcmp(profile.title, "MR") == 0);
    check_true("full_name đã lưu", strcmp(profile.full_name, "Nguyễn Văn Hiền") == 0);
    check_true("birth_date đã lưu", strcmp(profile.birth_date, "2004-03-15") == 0);
    check_true("id_number đã lưu", strcmp(profile.identity_number, "001204000123") == 0);

    session_user_t resumed;
    check_int("RESUME nhận email/phone mới", session_resume(user.token, &conn, &resumed), STATUS_OK);
    check_true("RESUME email mới", strcmp(resumed.email, "hien.new@x.vn") == 0);
    check_true("RESUME phone mới", strcmp(resumed.phone, "+84912345678") == 0);

    // Xóa các trường tùy chọn về rỗng
    auth_profile_update_t minimal = { .email = "hien.new@x.vn", .phone = "", .title = "", .full_name = "", .birth_date = "", .identity_number = "", .email_code = "" };
    check_int("xóa các trường tùy chọn", auth_update_profile(user_id, &minimal), STATUS_OK);
    check_int("đọc lại sau khi xóa", auth_get_profile(user_id, &profile), STATUS_OK);
    check_true("các trường tùy chọn về rỗng",
               profile.phone[0] == '\0' && profile.title[0] == '\0' && profile.full_name[0] == '\0'
               && profile.birth_date[0] == '\0' && profile.identity_number[0] == '\0');

    // CHANGE_PASSWORD
    check_int("đổi mật khẩu: sai mật khẩu cũ", auth_change_password(user_id, "saimatkhau", "matkhau999"), STATUS_BAD_CREDENTIALS);
    check_int("đổi mật khẩu: mật khẩu mới quá ngắn", auth_change_password(user_id, "matkhaumoi", "123"), STATUS_WEAK_PASSWORD);
    check_int("đổi mật khẩu thành công", auth_change_password(user_id, "matkhaumoi", "matkhau999"), STATUS_OK);
    check_int("mật khẩu cũ không dùng được nữa", auth_login("hien1", "matkhaumoi", &conn, &user), STATUS_BAD_CREDENTIALS);
    check_int("mật khẩu mới đăng nhập được", auth_login("hien1", "matkhau999", &conn, &user), STATUS_OK);
    session_close(user_id, &conn);
    conn_destroy(&conn);
    close(sockets[0]);
    close(sockets[1]);
}

// ---------- Giá trị biên của dữ liệu đăng ký ----------

static char long_text[512];
static const char *repeat(char c, size_t length) {
    memset(long_text, c, length);
    long_text[length] = '\0';
    return long_text;
}

// Email dài đúng `length` byte: aaa...@x.vn
static const char *email_of_length(size_t length) {
    repeat('a', length - strlen("@x.vn"));
    strcat(long_text, "@x.vn");
    return long_text;
}

// Đăng ký rồi xóa tài khoản. Mỗi lần một email, vì mỗi email chỉ xin được một mã trong 60 giây.
static status_t register_with(const char *username, const char *password) {
    static int count = 0;
    char email[EMAIL_SIZE];
    snprintf(email, sizeof(email), "bien%d@x.vn", ++count);
    int64_t user_id;
    status_t status = register_user(username, email, password, &user_id);
    run_sql(db_get(), "DELETE FROM users WHERE email LIKE 'bien%@x.vn'");
    return status;
}

static void test_username_values(void) {
    check_case("is_valid_username", "rỗng", register_with("", "matkhau1"), STATUS_INVALID_VALUE);
    check_case("is_valid_username", "3 ký tự (dưới biên dưới)", register_with("abc", "matkhau1"), STATUS_INVALID_VALUE);
    check_case("is_valid_username", "4 ký tự (biên dưới)", register_with("abcd", "matkhau1"), STATUS_OK);
    check_case("is_valid_username", "32 ký tự (biên trên)", register_with(repeat('a', 32), "matkhau1"), STATUS_OK);
    check_case("is_valid_username", "33 ký tự (trên biên trên)", register_with(repeat('a', 33), "matkhau1"), STATUS_INVALID_VALUE);
    check_case("is_valid_username", "các ký tự biên 0 9 A Z a z", register_with("09AZaz", "matkhau1"), STATUS_OK);
    const struct { const char *username, *description; } wrong[] = {
        { "abc/", "ký tự / (ngay dưới '0')" }, { "abc:", "ký tự : (ngay trên '9')" }, { "abc@", "ký tự @ (ngay dưới 'A')" },
        { "abc[", "ký tự [ (ngay trên 'Z')" }, { "abc`", "ký tự ` (ngay dưới 'a')" }, { "abc{", "ký tự { (ngay trên 'z')" },
        { "abc d", "có dấu cách" }
    };
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        check_case("is_valid_username", wrong[i].description, register_with(wrong[i].username, "matkhau1"), STATUS_INVALID_VALUE);
    }
}

static void test_password_values(void) {
    check_case("check_new_password", "rỗng", register_with("abcd", ""), STATUS_WEAK_PASSWORD);
    check_case("check_new_password", "7 ký tự (dưới biên dưới)", register_with("abcd", repeat('a', 7)), STATUS_WEAK_PASSWORD);
    check_case("check_new_password", "8 ký tự (biên dưới)", register_with("abcd", repeat('a', 8)), STATUS_OK);
    check_case("check_new_password", "128 ký tự (biên trên)", register_with("abcd", repeat('a', 128)), STATUS_OK);
    check_case("check_new_password", "129 ký tự (trên biên trên)", register_with("abcd", repeat('a', 129)), STATUS_INVALID_VALUE);
    check_case("is_printable_password", "byte 0x20, dấu cách (dưới biên dưới)", register_with("abcd", "matkhau "), STATUS_INVALID_VALUE);
    check_case("is_printable_password", "byte 0x21 (biên dưới)", register_with("abcd", "matkhau!"), STATUS_OK);
    check_case("is_printable_password", "byte 0x7E (biên trên)", register_with("abcd", "matkhau~"), STATUS_OK);
    check_case("is_printable_password", "byte 0x7F (trên biên trên)", register_with("abcd", "matkhau\x7F"), STATUS_INVALID_VALUE);
}

static void test_email_values(void) {
    check_case("auth_is_valid_email", "2 ký tự (dưới biên dưới)", auth_is_valid_email("a@"), false);
    check_case("auth_is_valid_email", "3 ký tự, phần sau @ không có dấu chấm", auth_is_valid_email("a@b"), false);
    check_case("auth_is_valid_email", "email ngắn nhất hợp lệ", auth_is_valid_email("a@b.c"), true);
    check_case("auth_is_valid_email", "254 byte (biên trên)", auth_is_valid_email(email_of_length(254)), true);
    check_case("auth_is_valid_email", "255 byte (trên biên trên)", auth_is_valid_email(email_of_length(255)), false);
    check_case("auth_is_valid_email", "không có @", auth_is_valid_email("abc.vn"), false);
    check_case("auth_is_valid_email", "không có gì trước @", auth_is_valid_email("@b.vn"), false);
    check_case("auth_is_valid_email", "hai dấu @", auth_is_valid_email("a@b@c.vn"), false);
    check_case("auth_is_valid_email", "dấu chấm ngay sau @", auth_is_valid_email("a@.vn"), false);
    check_case("auth_is_valid_email", "không có gì sau dấu chấm", auth_is_valid_email("a@b."), false);
    check_case("auth_is_valid_email", "có dấu cách", auth_is_valid_email("a b@c.vn"), false);
}

static void test_phone_values(void) {
    check_case("auth_is_valid_phone", "rỗng (được phép)", auth_is_valid_phone(""), true);
    check_case("auth_is_valid_phone", "1 chữ số", auth_is_valid_phone("0"), true);
    check_case("auth_is_valid_phone", "19 chữ số (dưới biên trên)", auth_is_valid_phone(repeat('1', 19)), true);
    check_case("auth_is_valid_phone", "20 chữ số (biên trên)", auth_is_valid_phone(repeat('1', 20)), true);
    check_case("auth_is_valid_phone", "21 chữ số (trên biên trên)", auth_is_valid_phone(repeat('1', 21)), false);
    check_case("auth_is_valid_phone", "chữ số 9 (biên trên của chữ số)", auth_is_valid_phone("9"), true);
    check_case("auth_is_valid_phone", "ký tự / (ngay dưới '0')", auth_is_valid_phone("/"), false);
    check_case("auth_is_valid_phone", "ký tự : (ngay trên '9')", auth_is_valid_phone(":"), false);
    check_case("auth_is_valid_phone", "dấu + ở đầu", auth_is_valid_phone("+84912345678"), true);
    check_case("auth_is_valid_phone", "dấu + ở giữa", auth_is_valid_phone("84+912"), false);
    check_case("auth_is_valid_phone", "chỉ có dấu +", auth_is_valid_phone("+"), false);
}

int main(void) {
    unsetenv("SMTP_HOST");
    fixture_create(TEST_DB);
    if (db_init(TEST_DB) != 0) return 1;
    test_username_values();
    test_password_values();
    test_email_values();
    test_phone_values();
    int64_t user_id;
    test_verify_email(&user_id);
    test_request();
    test_reset();
    test_limits();
    test_profile_and_password(user_id);
    if (failures > 0 || case_failures > 0) return 1;
    printf("test_auth: OK\n");
    return 0;
}
