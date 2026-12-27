#include "app.h"
#include <string.h>

// ---------- Màn hình đăng nhập và đăng ký ----------

static GtkWidget *new_user_entry, *new_email_entry, *new_phone_entry, *new_password_entry, *new_confirm_entry;
static GtkWidget *reset_email_entry, *reset_code_entry, *reset_password_entry, *reset_confirm_entry;
static GtkWidget *login_button, *register_button, *send_code_button, *reset_button;
static GtkWidget *forms;                        // "login", "register" hoặc "forgot"

// Như report_error, nhưng báo cả khi mất kết nối: chưa đăng nhập thì connection_lost không hiện gì
static bool report_login_error(const cc_response_t *response) {
    if (response->code == 0) show_toast("Mất kết nối tới server, hãy thử lại", true);
    return report_error(response);
}

static void after_login(const cc_response_t *response, gpointer data) {
    (void)data;
    gtk_widget_set_sensitive(login_button, TRUE);
    gtk_widget_set_sensitive(register_button, TRUE);
    if (report_login_error(response)) return;
    gtk_entry_set_text(GTK_ENTRY(app.password_entry), "");
    gtk_entry_set_text(GTK_ENTRY(new_password_entry), "");
    gtk_entry_set_text(GTK_ENTRY(new_confirm_entry), "");
    enter_session(response);
}

static void login_with(const char *username, const char *password) {
    gtk_widget_set_sensitive(login_button, FALSE);
    request_async(after_login, NULL, "LOGIN", username, password, NULL);
}

static void after_register(const cc_response_t *response, gpointer data) {
    (void)data;
    gtk_widget_set_sensitive(register_button, TRUE);
    if (report_login_error(response)) return;
    // Đăng ký xong thì vào luôn, không bắt gõ lại mật khẩu
    gtk_entry_set_text(GTK_ENTRY(app.user_entry), entry_text(new_user_entry));
    show_toast("Đăng ký thành công", false);
    login_with(entry_text(new_user_entry), entry_text(new_password_entry));
}

// Kết nối nếu chưa kết nối (chặn giao diện tối đa vài giây khi connect). Trả false nếu không kết nối được.
static bool ensure_connected(void) {
    if (cc_is_connected(app.client)) return true;
    gint64 port = g_ascii_strtoll(entry_text(app.port_entry), NULL, 10);
    if (port < 1 || port > 65535) {
        show_toast("Cổng server không hợp lệ, hãy sửa trong Cài đặt kết nối", true);
        return false;
    }
    if (cc_connect(app.client, entry_text(app.host_entry), (int)port, CLIENT_NAME) != 0) {
        show_toast("Không kết nối được tới server. Kiểm tra địa chỉ trong Cài đặt kết nối.", true);
        return false;
    }
    return true;
}

static void on_login_clicked(GtkWidget *widget, gpointer data) {
    (void)widget; (void)data;
    if (entry_text(app.user_entry)[0] == '\0' || entry_text(app.password_entry)[0] == '\0') {
        show_toast("Hãy nhập tên đăng nhập và mật khẩu", true);
        return;
    }
    if (ensure_connected()) login_with(entry_text(app.user_entry), entry_text(app.password_entry));
}

// Server chỉ nhận một mật khẩu; ô nhập lại chỉ để bắt lỗi gõ nhầm ở client
static bool passwords_match(GtkWidget *password_entry, GtkWidget *confirm_entry) {
    if (strcmp(entry_text(password_entry), entry_text(confirm_entry)) == 0) return true;
    show_toast("Hai lần nhập mật khẩu không giống nhau", true);
    gtk_widget_grab_focus(confirm_entry);
    return false;
}

static void on_register_clicked(GtkWidget *widget, gpointer data) {
    (void)widget; (void)data;
    if (entry_text(new_user_entry)[0] == '\0' || entry_text(new_email_entry)[0] == '\0') {
        show_toast("Hãy nhập tên đăng nhập và email", true);
        return;
    }
    if (!passwords_match(new_password_entry, new_confirm_entry) || !ensure_connected()) return;
    gtk_widget_set_sensitive(register_button, FALSE);
    request_async(after_register, NULL, "REGISTER", entry_text(new_user_entry), entry_text(new_email_entry),
                  entry_text(new_password_entry), entry_text(new_phone_entry), NULL);
}

// ---------- Quên mật khẩu ----------

static void on_forgot_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    gtk_stack_set_visible_child_name(GTK_STACK(forms), "forgot");
    gtk_widget_grab_focus(reset_email_entry);
}

static void on_back_to_login_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    gtk_stack_set_visible_child_name(GTK_STACK(forms), "login");
}

static void after_send_code(const cc_response_t *response, gpointer data) {
    (void)data;
    gtk_widget_set_sensitive(send_code_button, TRUE);
    if (report_login_error(response)) return;
    show_toast("Nếu email đã đăng ký, mã sẽ tới hộp thư trong ít phút. Mỗi phút chỉ gửi một mã.", false);
    gtk_widget_grab_focus(reset_code_entry);
}

static void on_send_code_clicked(GtkWidget *widget, gpointer data) {
    (void)widget; (void)data;
    if (entry_text(reset_email_entry)[0] == '\0') {
        show_toast("Hãy nhập email đã đăng ký", true);
        return;
    }
    if (!ensure_connected()) return;
    gtk_widget_set_sensitive(send_code_button, FALSE);
    request_async(after_send_code, NULL, "FORGOT_PASSWORD", entry_text(reset_email_entry), NULL);
}

static void after_reset(const cc_response_t *response, gpointer data) {
    (void)data;
    gtk_widget_set_sensitive(reset_button, TRUE);
    if (report_login_error(response)) return;
    gtk_entry_set_text(GTK_ENTRY(reset_code_entry), "");
    gtk_entry_set_text(GTK_ENTRY(reset_password_entry), "");
    gtk_entry_set_text(GTK_ENTRY(reset_confirm_entry), "");
    gtk_stack_set_visible_child_name(GTK_STACK(forms), "login");
    show_toast("Đã đổi mật khẩu, hãy đăng nhập lại", false);
}

static void on_reset_clicked(GtkWidget *widget, gpointer data) {
    (void)widget; (void)data;
    if (entry_text(reset_email_entry)[0] == '\0' || entry_text(reset_code_entry)[0] == '\0') {
        show_toast("Hãy nhập email và mã đã nhận", true);
        return;
    }
    if (!passwords_match(reset_password_entry, reset_confirm_entry) || !ensure_connected()) return;
    gtk_widget_set_sensitive(reset_button, FALSE);
    request_async(after_reset, NULL, "RESET_PASSWORD", entry_text(reset_email_entry), entry_text(reset_code_entry),
                  entry_text(reset_password_entry), NULL);
}

static void on_discover_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    char host[64];
    int port = 0;
    if (cc_discover(g_getenv("DISCOVERY_BROADCAST"), CC_DISCOVERY_PORT, 1500, host, sizeof(host), &port) == 0) {
        gtk_entry_set_text(GTK_ENTRY(app.host_entry), host);
        char port_text[8];
        snprintf(port_text, sizeof(port_text), "%d", port);
        gtk_entry_set_text(GTK_ENTRY(app.port_entry), port_text);
        show_toast("Đã tìm thấy server", false);
    }
    else {
        show_toast("Không tìm thấy server trong mạng, hãy nhập địa chỉ", true);
    }
}

static GtkWidget *entry_with(const char *text) {
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(entry), text);
    return entry;
}

// Nút mắt trong ô mật khẩu: bấm để hiện, bấm lần nữa để giấu
static void show_password(GtkEntry *entry, bool is_shown) {
    gtk_entry_set_visibility(entry, is_shown);
    GdkPixbuf *eye = icon_pixbuf(is_shown ? "eye-slash" : "eye", 18, "#64748b");
    if (eye != NULL) {
        gtk_entry_set_icon_from_pixbuf(entry, GTK_ENTRY_ICON_SECONDARY, eye);
        g_object_unref(eye);
    }
    gtk_entry_set_icon_tooltip_text(entry, GTK_ENTRY_ICON_SECONDARY, is_shown ? "Giấu mật khẩu" : "Hiện mật khẩu");
}

static void on_eye_clicked(GtkEntry *entry, GtkEntryIconPosition position, GdkEvent *event, gpointer data) {
    (void)position; (void)event; (void)data;
    show_password(entry, !gtk_entry_get_visibility(entry));
}

static GtkWidget *password_entry_new(GCallback on_activate) {
    GtkWidget *entry = gtk_entry_new();
    show_password(GTK_ENTRY(entry), false);   // mặc định không hiện mật khẩu (protocol.md mục 11.1)
    g_signal_connect(entry, "icon-press", G_CALLBACK(on_eye_clicked), NULL);
    gtk_entry_set_input_purpose(GTK_ENTRY(entry), GTK_INPUT_PURPOSE_PASSWORD);
    g_signal_connect(entry, "activate", on_activate, NULL);
    return entry;
}

static GtkWidget *build_connection_settings(void) {
    GtkWidget *expander = gtk_expander_new("Cài đặt kết nối");
    GtkWidget *box = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    gtk_widget_set_margin_top(box, 10);
    GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 10, NULL);
    app.host_entry = entry_with("100.105.66.120");
    app.port_entry = entry_with("5500");
    gtk_entry_set_width_chars(GTK_ENTRY(app.port_entry), 7);
    pack_fill(row, field("Địa chỉ server", app.host_entry));
    pack(row, field("Cổng", app.port_entry));
    pack(box, row);
    pack(box, action_button("Tìm server trong mạng LAN", "plain", G_CALLBACK(on_discover_clicked), NULL));
    gtk_container_add(GTK_CONTAINER(expander), box);
    return expander;
}

static GtkWidget *build_forgot_form(void) {
    GtkWidget *form = box_new(GTK_ORIENTATION_VERTICAL, 12, NULL);
    pack(form, page_head("Lấy lại mật khẩu", "Đăng nhập", G_CALLBACK(on_back_to_login_clicked)));
    reset_email_entry = gtk_entry_new();
    g_signal_connect(reset_email_entry, "activate", G_CALLBACK(on_send_code_clicked), NULL);
    pack(form, field("Email đã đăng ký", reset_email_entry));
    send_code_button = action_button("Gửi mã tới email", "plain", G_CALLBACK(on_send_code_clicked), NULL);
    pack(form, send_code_button);
    reset_code_entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(reset_code_entry), 6);
    gtk_entry_set_input_purpose(GTK_ENTRY(reset_code_entry), GTK_INPUT_PURPOSE_DIGITS);
    reset_password_entry = password_entry_new(G_CALLBACK(on_reset_clicked));
    reset_confirm_entry = password_entry_new(G_CALLBACK(on_reset_clicked));
    pack(form, field("Mã 6 chữ số trong email", reset_code_entry));
    pack(form, field("Mật khẩu mới (ít nhất 8 ký tự)", reset_password_entry));
    pack(form, field("Nhập lại mật khẩu mới", reset_confirm_entry));
    reset_button = action_button("Đổi mật khẩu", "primary", G_CALLBACK(on_reset_clicked), NULL);
    pack(form, reset_button);
    return form;
}

GtkWidget *build_login_page(void) {
    GtkWidget *page = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "page");

    GtkWidget *cover = box_new(GTK_ORIENTATION_VERTICAL, 4, "cover");
    GtkWidget *brand = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack(brand, add_class(svg_icon("airplane-tilt-fill", 20, "#ffffff"), "logo"));
    pack(brand, text_label("Đặt vé máy bay", "h2"));
    pack(cover, brand);
    GtkWidget *tagline = wrap_label("So sánh giá các hãng, tự chọn ghế cho cả hai chiều, đổi và hủy vé ngay trong ứng dụng.", "tagline");
    gtk_label_set_max_width_chars(GTK_LABEL(tagline), 48);
    gtk_widget_set_halign(tagline, GTK_ALIGN_START);
    gtk_box_pack_end(GTK_BOX(cover), tagline, FALSE, FALSE, 6);
    gtk_box_pack_end(GTK_BOX(cover), text_label("chuyến bay tiếp theo", "headline-accent"), FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(cover), text_label("Sẵn sàng cho", "headline"), FALSE, FALSE, 0);
    pack_fill(page, cover);
    hide_when_narrow(cover);

    GtkWidget *card = box_new(GTK_ORIENTATION_VERTICAL, 16, "card");
    gtk_widget_set_valign(card, GTK_ALIGN_CENTER);
    gtk_widget_set_halign(card, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(card, 400, -1);
    forms = gtk_stack_new();
    gtk_stack_set_vhomogeneous(GTK_STACK(forms), FALSE);
    GtkWidget *switcher = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(switcher), GTK_STACK(forms));
    gtk_widget_set_halign(switcher, GTK_ALIGN_CENTER);
    pack(card, switcher);

    GtkWidget *login = box_new(GTK_ORIENTATION_VERTICAL, 12, NULL);
    app.user_entry = gtk_entry_new();
    app.password_entry = password_entry_new(G_CALLBACK(on_login_clicked));
    pack(login, field("Tên đăng nhập", app.user_entry));
    pack(login, field("Mật khẩu", app.password_entry));
    login_button = action_button("Đăng nhập", "primary", G_CALLBACK(on_login_clicked), NULL);
    pack(login, login_button);
    pack(login, action_button("Quên mật khẩu?", "plain", G_CALLBACK(on_forgot_clicked), NULL));
    gtk_stack_add_titled(GTK_STACK(forms), login, "login", "Đăng nhập");

    GtkWidget *signup = box_new(GTK_ORIENTATION_VERTICAL, 12, NULL);
    new_user_entry = gtk_entry_new();
    new_email_entry = gtk_entry_new();
    new_phone_entry = gtk_entry_new();
    new_password_entry = password_entry_new(G_CALLBACK(on_register_clicked));
    new_confirm_entry = password_entry_new(G_CALLBACK(on_register_clicked));
    pack(signup, field("Tên đăng nhập (4 đến 32 ký tự)", new_user_entry));
    pack(signup, field("Email", new_email_entry));
    pack(signup, field("Số điện thoại (không bắt buộc)", new_phone_entry));
    pack(signup, field("Mật khẩu (ít nhất 8 ký tự)", new_password_entry));
    pack(signup, field("Nhập lại mật khẩu", new_confirm_entry));
    register_button = action_button("Tạo tài khoản", "primary", G_CALLBACK(on_register_clicked), NULL);
    pack(signup, register_button);
    gtk_stack_add_titled(GTK_STACK(forms), signup, "register", "Đăng ký");
    gtk_stack_add_named(GTK_STACK(forms), build_forgot_form(), "forgot");   // không có tiêu đề nên không hiện trên thanh chuyển

    pack(card, forms);
    pack(card, build_connection_settings());
    GtkWidget *side = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
    pack_fill(side, card);
    GtkWidget *side_scroll = scrolled(side);          // cửa sổ thấp thì cuộn được tới nút đăng ký
    gtk_widget_set_size_request(side_scroll, 500, -1);
    pack_fill(page, side_scroll);
    return page;
}
