#include "app.h"
#include <stdlib.h>
#include <string.h>

// ---------- Màn hình đăng nhập ----------

static void after_login(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    snprintf(app.username, sizeof(app.username), "%s", cc_field(response, 1));
    app.is_admin = strcmp(cc_field(response, 2), "1") == 0;
    gtk_widget_set_visible(app.admin_page, app.is_admin);
    gtk_entry_set_text(GTK_ENTRY(app.password_entry), "");
    gtk_stack_set_visible_child_name(GTK_STACK(app.stack), "main");
    char *text = g_strdup_printf("Đã đăng nhập: %s", app.username);
    set_status(text);
    g_free(text);
    refresh_bookings();
    request_async(notifications_done, NULL, "NOTIFICATIONS", "0", NULL);
}

static void after_register(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    show_message(GTK_MESSAGE_INFO, "Đăng ký thành công. Hãy đăng nhập.");
}

static void ensure_connected_then(GCallback action);

static void do_login(void) {
    request_async(after_login, NULL, "LOGIN", entry_text(app.user_entry), entry_text(app.password_entry), NULL);
}

static void do_register(void) {
    request_async(after_register, NULL, "REGISTER", entry_text(app.user_entry), entry_text(app.email_entry),
                  entry_text(app.password_entry), entry_text(app.phone_entry), NULL);
}

// Kết nối nếu chưa kết nối (chặn giao diện tối đa vài giây khi connect), rồi chạy action
static void ensure_connected_then(GCallback action) {
    if (!cc_is_connected(app.client)) {
        int port = atoi(entry_text(app.port_entry));
        if (port < 1 || port > 65535) {
            show_message(GTK_MESSAGE_WARNING, "Cổng không hợp lệ");
            return;
        }
        set_status("Đang kết nối...");
        int result = cc_connect(app.client, entry_text(app.host_entry), port, "gtk-0.1");
        if (result != 0) {
            show_message(GTK_MESSAGE_ERROR, "Không kết nối được tới server");
            set_status("Chưa kết nối");
            return;
        }
        set_status("Đã kết nối");
    }
    ((void (*)(void))action)();
}

static void on_login_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    ensure_connected_then(G_CALLBACK(do_login));
}

static void on_register_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    ensure_connected_then(G_CALLBACK(do_register));
}

static void on_discover_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    char host[64];
    int port = 0;
    set_status("Đang tìm server trong mạng LAN...");
    if (cc_discover(g_getenv("DISCOVERY_BROADCAST"), CC_DISCOVERY_PORT, 1500, host, sizeof(host), &port) == 0) {
        gtk_entry_set_text(GTK_ENTRY(app.host_entry), host);
        char port_text[8];
        snprintf(port_text, sizeof(port_text), "%d", port);
        gtk_entry_set_text(GTK_ENTRY(app.port_entry), port_text);
        set_status("Đã tìm thấy server");
    }
    else {
        set_status("Không tìm thấy server, hãy nhập địa chỉ");
    }
}

GtkWidget *build_login_page(void) {
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    gtk_widget_set_halign(grid, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(grid, GTK_ALIGN_CENTER);

    GtkWidget *title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(title), "<big><b>Đặt vé máy bay</b></big>");
    gtk_grid_attach(GTK_GRID(grid), title, 0, 0, 2, 1);
    app.host_entry = labeled(grid, 1, "Server", entry_with("127.0.0.1"));
    app.port_entry = labeled(grid, 2, "Cổng", entry_with("5500"));
    GtkWidget *discover = gtk_button_new_with_label("Tìm server trong LAN");
    g_signal_connect(discover, "clicked", G_CALLBACK(on_discover_clicked), NULL);
    gtk_grid_attach(GTK_GRID(grid), discover, 1, 3, 1, 1);
    app.user_entry = labeled(grid, 4, "Tên đăng nhập", gtk_entry_new());
    app.email_entry = labeled(grid, 5, "Email (khi đăng ký)", gtk_entry_new());
    app.phone_entry = labeled(grid, 6, "Điện thoại (khi đăng ký)", gtk_entry_new());
    app.password_entry = labeled(grid, 7, "Mật khẩu", gtk_entry_new());
    gtk_entry_set_visibility(GTK_ENTRY(app.password_entry), FALSE);   // không hiện mật khẩu (protocol.md mục 11.1)
    g_signal_connect(app.password_entry, "activate", G_CALLBACK(on_login_clicked), NULL);

    GtkWidget *login = gtk_button_new_with_label("Đăng nhập");
    GtkWidget *signup = gtk_button_new_with_label("Đăng ký");
    g_signal_connect(login, "clicked", G_CALLBACK(on_login_clicked), NULL);
    g_signal_connect(signup, "clicked", G_CALLBACK(on_register_clicked), NULL);
    gtk_grid_attach(GTK_GRID(grid), login, 0, 8, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), signup, 1, 8, 1, 1);
    return grid;
}
