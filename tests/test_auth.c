#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include "auth.h"
#include "fixture.h"

// Kiểm thử đặt lại mật khẩu (docs/protocol.md mục 7.1) trên database thật tạo từ db/schema.sql.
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

// Mã 6 chữ số trong email mới nhất của hàng đợi
static void latest_code(char out[EMAIL_CODE_SIZE]) {
    char body[1024];
    query_text("SELECT body FROM email_outbox ORDER BY id DESC LIMIT 1", body, sizeof(body));
    const char *label = strstr(body, "mật khẩu: ");
    snprintf(out, EMAIL_CODE_SIZE, "%s", label == NULL ? "?" : label + strlen("mật khẩu: "));
}

static void wrong_code(const char *code, char out[EMAIL_CODE_SIZE]) {
    snprintf(out, EMAIL_CODE_SIZE, "%s", code);
    out[0] = out[0] == '9' ? '0' : (char)(out[0] + 1);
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
    auth_profile_update_t bad_email = { .email = "khong-hop-le", .phone = "", .title = "", .full_name = "", .birth_date = "", .identity_number = "" };
    check_int("sửa email sai dạng", auth_update_profile(user_id, &bad_email), STATUS_INVALID_VALUE);
    auth_profile_update_t bad_title = { .email = "hien@x.vn", .phone = "", .title = "DR", .full_name = "", .birth_date = "", .identity_number = "" };
    check_int("danh xưng sai", auth_update_profile(user_id, &bad_title), STATUS_INVALID_VALUE);
    auth_profile_update_t bad_birth = { .email = "hien@x.vn", .phone = "", .title = "", .full_name = "", .birth_date = "2026-02-30", .identity_number = "" };
    check_int("ngày sinh không có thật", auth_update_profile(user_id, &bad_birth), STATUS_INVALID_VALUE);
    auth_profile_update_t future_birth = { .email = "hien@x.vn", .phone = "", .title = "", .full_name = "", .birth_date = "2099-01-01", .identity_number = "" };
    check_int("ngày sinh ở tương lai", auth_update_profile(user_id, &future_birth), STATUS_INVALID_VALUE);

    // Email trùng với tài khoản khác (a@x.vn có sẵn trong fixture)
    auth_profile_update_t taken_email = { .email = "A@X.VN", .phone = "", .title = "", .full_name = "", .birth_date = "", .identity_number = "" };
    check_int("email trùng người khác", auth_update_profile(user_id, &taken_email), STATUS_EMAIL_TAKEN);

    // Cập nhật đầy đủ hồ sơ + kiểm tra phiên RESUME nhận email/phone mới
    int sockets[2];
    socketpair(AF_UNIX, SOCK_STREAM, 0, sockets);
    conn_t conn;
    conn_init(&conn, sockets[0]);
    session_user_t user;
    check_int("đăng nhập trước khi sửa hồ sơ", auth_login("hien1", "matkhaumoi", &conn, &user), STATUS_OK);

    auth_profile_update_t full = {
        .email = "HIEN.NEW@x.vn", .phone = "+84912345678", .title = "MR",
        .full_name = "Nguyễn Văn Hiền", .birth_date = "2004-03-15", .identity_number = "001204000123"
    };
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
    auth_profile_update_t minimal = { .email = "hien.new@x.vn", .phone = "", .title = "", .full_name = "", .birth_date = "", .identity_number = "" };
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

int main(void) {
    unsetenv("SMTP_HOST");
    fixture_create(TEST_DB);
    if (db_init(TEST_DB) != 0) return 1;
    int64_t user_id;
    check_int("đăng ký", auth_register("hien1", "hien@x.vn", "matkhaucu", "", &user_id), STATUS_OK);
    test_request();
    test_reset();
    test_limits();
    test_profile_and_password(user_id);
    if (failures > 0) return 1;
    printf("test_auth: OK\n");
    return 0;
}
