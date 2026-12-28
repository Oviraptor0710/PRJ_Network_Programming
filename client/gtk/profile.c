#include "app.h"
#include <string.h>

// ---------- Hồ sơ tài khoản: xem/cập nhật thông tin cá nhân và đổi mật khẩu ----------

static GtkWidget *username_entry, *email_entry, *phone_entry, *title_combo, *name_entry, *birth_entry, *id_entry;
static GtkWidget *save_button;
static GtkWidget *verify_row, *code_entry, *send_code_button;    // chỉ hiện khi email trong ô khác email của tài khoản
static GtkWidget *old_password_entry, *new_password_entry, *confirm_password_entry, *password_button;
static int profile_serial;
static profile_t filled;           // nội dung đã điền hoặc đã lưu gần nhất; ô nhập khác thì là chưa lưu
static GtkWidget *unsaved_label;

static bool is_email_changed(void) {
    return g_ascii_strcasecmp(entry_text(email_entry), app.profile.email) != 0;
}

static void update_verify_row(void) {
    bool is_changed = is_email_changed();
    gtk_widget_set_visible(verify_row, is_changed);
    if (!is_changed) gtk_entry_set_text(GTK_ENTRY(code_entry), "");
}

static void on_email_changed(GtkEditable *entry, gpointer data) {
    (void)entry; (void)data;
    update_verify_row();
}

static void compact_phone(const char *text, char *out, size_t out_size) {
    size_t length = 0;
    for (; *text != '\0' && length + 1 < out_size; text++) {
        if (strchr(" .-", *text) == NULL) out[length++] = *text;
    }
    out[length] = '\0';
}

bool has_unsaved_profile(void) {
    char phone[64], birth_iso[DATE_SIZE] = "";
    compact_phone(entry_text(phone_entry), phone, sizeof(phone));
    bool is_birth_valid = entry_text(birth_entry)[0] == '\0' || birth_picker_get_iso(birth_entry, birth_iso, sizeof(birth_iso));
    return strcmp(entry_text(email_entry), filled.email) != 0 || strcmp(phone, filled.phone) != 0
        || strcmp(combo_text(title_combo), filled.title) != 0 || strcmp(entry_text(name_entry), filled.full_name) != 0
        || !is_birth_valid || strcmp(birth_iso, filled.birth_date) != 0
        || strcmp(entry_text(id_entry), filled.identity_number) != 0;
}

static void on_form_changed(GtkWidget *widget, gpointer data) {
    (void)widget; (void)data;
    gtk_widget_set_visible(unsaved_label, has_unsaved_profile());
}

static void clear_passwords(void) {
    GtkWidget *entries[] = { old_password_entry, new_password_entry, confirm_password_entry };
    for (size_t i = 0; i < G_N_ELEMENTS(entries); i++) {
        gtk_entry_set_text(GTK_ENTRY(entries[i]), "");
        show_password(entries[i], false);
    }
}

static void fill_profile_form(void) {
    filled = app.profile;
    gtk_entry_set_text(GTK_ENTRY(username_entry), app.username);
    gtk_entry_set_text(GTK_ENTRY(email_entry), app.profile.email);
    gtk_entry_set_text(GTK_ENTRY(phone_entry), app.profile.phone);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(title_combo), app.profile.title);
    gtk_entry_set_text(GTK_ENTRY(name_entry), app.profile.full_name);
    birth_picker_set_iso(birth_entry, app.profile.birth_date);
    gtk_entry_set_text(GTK_ENTRY(id_entry), app.profile.identity_number);
    update_verify_row();
    on_form_changed(NULL, NULL);
}

void reset_profile(void) {
    profile_serial++;              // phản hồi của phiên trước không được điền vào phiên sau
    fill_profile_form();
    gtk_entry_set_text(GTK_ENTRY(code_entry), "");
    clear_passwords();
}

static void send_code_done(const cc_response_t *response, gpointer data) {
    (void)data;
    gtk_widget_set_sensitive(send_code_button, TRUE);
    if (report_error(response)) return;
    show_toast("Mã xác thực sẽ tới hộp thư mới trong ít phút. Mỗi phút chỉ gửi một mã.", false);
    gtk_widget_grab_focus(code_entry);
}

static void on_send_code_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    gtk_widget_set_sensitive(send_code_button, FALSE);
    request_async(send_code_done, NULL, "VERIFY_EMAIL", entry_text(email_entry), NULL);
}

static void profile_loaded(const cc_response_t *response, gpointer data) {
    if (GPOINTER_TO_INT(data) != profile_serial || report_error(response)) return;
    bool is_unsaved = has_unsaved_profile();
    profile_from_reply(response, &app.profile);
    if (!is_unsaved) fill_profile_form();      // đang sửa dở thì giữ nguyên nội dung đã gõ
}

void refresh_profile(void) {
    profile_serial++;
    request_async(profile_loaded, GINT_TO_POINTER(profile_serial), "PROFILE", NULL);
}

static void update_profile_done(const cc_response_t *response, gpointer data) {
    profile_t *draft = data;
    gtk_widget_set_sensitive(save_button, TRUE);
    if (!report_error(response)) {
        app.profile = filled = *draft;
        update_verify_row();
        on_form_changed(NULL, NULL);
        show_toast("Đã cập nhật hồ sơ tài khoản", false);
    }
    g_free(draft);
}

static void on_save_profile_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    const char *email = entry_text(email_entry);
    if (strchr(email, '@') == NULL) {
        show_toast("Hãy nhập email hợp lệ", true);
        gtk_widget_grab_focus(email_entry);
        return;
    }
    if (is_email_changed() && entry_text(code_entry)[0] == '\0') {
        show_toast("Đổi email thì hãy bấm Gửi mã tới email mới rồi nhập mã đã nhận", true);
        gtk_widget_grab_focus(code_entry);
        return;
    }
    char phone[64];
    compact_phone(entry_text(phone_entry), phone, sizeof(phone));
    if (phone[0] != '\0') {
        const char *digits = phone[0] == '+' ? phone + 1 : phone;
        if (strlen(phone) >= PHONE_NUMBER_SIZE || strspn(digits, "0123456789") != strlen(digits)) {
            show_toast("Số điện thoại chỉ gồm chữ số (có thể bắt đầu bằng +)", true);
            gtk_widget_grab_focus(phone_entry);
            return;
        }
    }
    char birth_iso[DATE_SIZE] = "";
    if (entry_text(birth_entry)[0] != '\0' && !birth_picker_get_iso(birth_entry, birth_iso, sizeof(birth_iso))) {
        show_toast("Ngày sinh sai dạng, hãy nhập ngày/tháng/năm hoặc để trống", true);
        gtk_widget_grab_focus(birth_entry);
        return;
    }

    profile_t *draft = g_new0(profile_t, 1);
    g_strlcpy(draft->email, email, sizeof(draft->email));
    g_strlcpy(draft->phone, phone, sizeof(draft->phone));
    g_strlcpy(draft->title, combo_text(title_combo), sizeof(draft->title));
    g_strlcpy(draft->full_name, entry_text(name_entry), sizeof(draft->full_name));
    g_strlcpy(draft->birth_date, birth_iso, sizeof(draft->birth_date));
    g_strlcpy(draft->identity_number, entry_text(id_entry), sizeof(draft->identity_number));

    gtk_widget_set_sensitive(save_button, FALSE);
    request_async(update_profile_done, draft, "UPDATE_PROFILE", draft->email, draft->phone, draft->title,
                  draft->full_name, draft->birth_date, draft->identity_number, entry_text(code_entry), NULL);
}

static void change_password_done(const cc_response_t *response, gpointer data) {
    (void)data;
    gtk_widget_set_sensitive(password_button, TRUE);
    if (report_error(response)) return;
    clear_passwords();
    show_toast("Đã đổi mật khẩu thành công", false);
}

static void on_change_password_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    const char *old_password = entry_text(old_password_entry);
    const char *new_password = entry_text(new_password_entry);
    const char *confirm = entry_text(confirm_password_entry);
    if (old_password[0] == '\0') {
        show_toast("Hãy nhập mật khẩu hiện tại", true);
        gtk_widget_grab_focus(old_password_entry);
        return;
    }
    if (strlen(new_password) < MIN_PASSWORD_LEN) {
        show_toast("Mật khẩu mới phải có ít nhất 8 ký tự", true);
        gtk_widget_grab_focus(new_password_entry);
        return;
    }
    if (strcmp(new_password, confirm) != 0) {
        show_toast("Hai lần nhập mật khẩu mới không giống nhau", true);
        gtk_widget_grab_focus(confirm_password_entry);
        return;
    }
    gtk_widget_set_sensitive(password_button, FALSE);
    request_async(change_password_done, NULL, "CHANGE_PASSWORD", old_password, new_password, NULL);
}

GtkWidget *build_profile_page(void) {
    GtkWidget *page = box_new(GTK_ORIENTATION_VERTICAL, 0, "page");
    pack(page, page_hero("Tài khoản của tôi", "Xem, chỉnh sửa hồ sơ cá nhân mặc định và đổi mật khẩu",
                         960, G_CALLBACK(on_page_back), NULL, NULL));

    GtkWidget *body = box_new(GTK_ORIENTATION_VERTICAL, 18, "padded");

    // Thẻ hồ sơ cá nhân
    GtkWidget *profile_card = box_new(GTK_ORIENTATION_VERTICAL, 12, "card");
    pack(profile_card, text_label("Thông tin cá nhân", "h2"));
    pack(profile_card, wrap_label("Email là bắt buộc. Các trường còn lại không bắt buộc và dùng để điền sẵn khi đặt vé mới; "
                                  "chỉnh sửa ở đây không làm thay đổi các vé đã đặt.", "small muted"));

    username_entry = gtk_entry_new();
    gtk_widget_set_sensitive(username_entry, FALSE);
    email_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(email_entry), "ten@example.com");
    phone_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(phone_entry), "0912345678");
    gtk_entry_set_input_purpose(GTK_ENTRY(phone_entry), GTK_INPUT_PURPOSE_PHONE);

    GtkWidget *row1 = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack_fill(row1, field("Tên đăng nhập (không đổi được)", username_entry));
    pack_fill(row1, field("Email *", email_entry));
    pack(profile_card, row1);

    verify_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    code_entry = code_entry_new();
    send_code_button = action_button("Gửi mã tới email mới", "plain", G_CALLBACK(on_send_code_clicked), NULL);
    gtk_widget_set_valign(send_code_button, GTK_ALIGN_END);
    pack(verify_row, field("Mã 6 chữ số trong email mới", code_entry));
    pack(verify_row, send_code_button);
    gtk_widget_show_all(verify_row);
    gtk_widget_set_no_show_all(verify_row, TRUE);
    gtk_widget_hide(verify_row);
    g_signal_connect(email_entry, "changed", G_CALLBACK(on_email_changed), NULL);
    pack(profile_card, verify_row);

    title_combo = combo_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(title_combo), "", "Chưa chọn");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(title_combo), "MR", "Ông (nam)");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(title_combo), "MS", "Bà (nữ)");
    gtk_combo_box_set_active(GTK_COMBO_BOX(title_combo), 0);
    name_entry = vietnamese_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(name_entry), "Như trên giấy tờ, ví dụ Nguyễn Văn An");

    GtkWidget *row2 = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack(row2, field("Danh xưng", title_combo));
    pack_fill(row2, field("Họ và tên", name_entry));
    pack(profile_card, row2);

    id_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(id_entry), "Số CCCD hoặc hộ chiếu");
    birth_entry = birth_picker_new();

    GtkWidget *row3 = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack_fill(row3, field("Số điện thoại", phone_entry));
    pack_fill(row3, field("Số căn cước / hộ chiếu", id_entry));
    pack_fill(row3, field("Ngày sinh", birth_entry));
    pack(profile_card, row3);

    save_button = action_button("Lưu hồ sơ", "primary", G_CALLBACK(on_save_profile_clicked), NULL);
    unsaved_label = text_label("Có thay đổi chưa lưu", "small error-text strong");
    gtk_widget_set_no_show_all(unsaved_label, TRUE);
    GtkWidget *save_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack(save_row, save_button);
    pack(save_row, unsaved_label);
    pack(profile_card, save_row);
    GtkWidget *inputs[] = { email_entry, phone_entry, title_combo, name_entry, birth_entry, id_entry };
    for (size_t i = 0; i < G_N_ELEMENTS(inputs); i++) g_signal_connect(inputs[i], "changed", G_CALLBACK(on_form_changed), NULL);
    pack(body, profile_card);

    // Thẻ đổi mật khẩu
    GtkWidget *password_card = box_new(GTK_ORIENTATION_VERTICAL, 12, "card");
    pack(password_card, text_label("Đổi mật khẩu", "h2"));
    old_password_entry = password_entry_new();
    new_password_entry = password_entry_new();
    confirm_password_entry = password_entry_new();
    GtkWidget *pw_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack_fill(pw_row, field("Mật khẩu hiện tại", old_password_entry));
    pack_fill(pw_row, field("Mật khẩu mới (ít nhất 8 ký tự)", new_password_entry));
    pack_fill(pw_row, field("Nhập lại mật khẩu mới", confirm_password_entry));
    pack(password_card, pw_row);

    password_button = action_button("Đổi mật khẩu", "plain", G_CALLBACK(on_change_password_clicked), NULL);
    gtk_widget_set_halign(password_button, GTK_ALIGN_START);
    pack(password_card, password_button);
    pack(body, password_card);

    pack(page, clamp_new(body, 960));
    return scrolled(page);
}
