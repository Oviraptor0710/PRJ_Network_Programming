#include "app.h"
#include <string.h>

app_t app;

// ---------- Tin PUSH ----------

typedef struct {
    char **fields;
} push_t;

static gboolean push_arrived(gpointer pointer) {
    push_t *push = pointer;
    const char *kind = push->fields[1];
    char *text = NULL;
    if (g_strcmp0(kind, "ORDER") == 0 && g_strv_length(push->fields) >= 6) {
        text = g_strdup_printf("Đơn %s: %s. %s", push->fields[2], push->fields[3], push->fields[5]);
    }
    else if (g_strcmp0(kind, "TICKET") == 0 && g_strv_length(push->fields) >= 5) {
        text = g_strdup_printf("Đã cấp %s vé cho mã đặt chỗ %s", push->fields[4], push->fields[2]);
    }
    else if (g_strcmp0(kind, "FLIGHT") == 0 && g_strv_length(push->fields) >= 9) {
        text = g_strdup_printf("Chuyến %s: %s (%s)", push->fields[3], push->fields[4], push->fields[8]);
    }
    else if (g_strcmp0(kind, "REFUND") == 0 && g_strv_length(push->fields) >= 5) {
        text = g_strdup_printf("Vé %s: %s, số tiền %s đ", push->fields[2], push->fields[3], push->fields[4]);
    }
    else if (g_strcmp0(kind, "SESSION") == 0) {
        text = g_strdup("Tài khoản đăng nhập ở nơi khác, kết nối này bị ngắt");
    }
    // Loại tin không biết: bỏ qua (protocol.md mục 8)
    if (text != NULL) {
        set_status(text);
        if (app.is_admin || app.username[0] != '\0') {
            refresh_notifications();
            refresh_bookings();
        }
        show_message(GTK_MESSAGE_INFO, text);
        g_free(text);
    }
    g_strfreev(push->fields);
    g_free(push);
    return G_SOURCE_REMOVE;
}

static void on_push(const char *const fields[], size_t count, void *user) {
    (void)user;
    push_t *push = g_new0(push_t, 1);
    push->fields = g_new0(char *, count + 1);
    for (size_t i = 0; i < count; i++) push->fields[i] = g_strdup(fields[i]);
    g_idle_add(push_arrived, push);
}

static gboolean connection_closed(gpointer unused) {
    (void)unused;
    set_status("Mất kết nối tới server");
    gtk_stack_set_visible_child_name(GTK_STACK(app.stack), "login");
    return G_SOURCE_REMOVE;
}

static void on_closed(void *user) {
    (void)user;
    g_idle_add(connection_closed, NULL);
}

static void on_logout_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    request_async(NULL, NULL, "LOGOUT", NULL);
    app.username[0] = '\0';
    app.is_admin = false;
    gtk_stack_set_visible_child_name(GTK_STACK(app.stack), "login");
    set_status("Đã đăng xuất");
}

// ---------- Cửa sổ chính ----------

static GtkWidget *build_main_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *logout = gtk_button_new_with_label("Đăng xuất");
    g_signal_connect(logout, "clicked", G_CALLBACK(on_logout_clicked), NULL);
    gtk_box_pack_end(GTK_BOX(top), logout, FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(page), top, FALSE, FALSE, 0);

    app.notebook = gtk_notebook_new();
    gtk_notebook_append_page(GTK_NOTEBOOK(app.notebook), build_search_page(), gtk_label_new("Tìm chuyến"));
    gtk_notebook_append_page(GTK_NOTEBOOK(app.notebook), build_tickets_page(), gtk_label_new("Đơn và vé"));
    gtk_notebook_append_page(GTK_NOTEBOOK(app.notebook), build_notify_page(), gtk_label_new("Thông báo"));
    app.admin_page = build_admin_page();
    gtk_notebook_append_page(GTK_NOTEBOOK(app.notebook), app.admin_page, gtk_label_new("Quản trị"));
    gtk_box_pack_start(GTK_BOX(page), app.notebook, TRUE, TRUE, 0);
    return page;
}

static void on_activate(GtkApplication *gtk_app, gpointer data) {
    (void)data;
    app.client = cc_create(on_push, on_closed, NULL);
    app.window = gtk_application_window_new(gtk_app);
    gtk_window_set_title(GTK_WINDOW(app.window), "Đặt vé máy bay");
    gtk_window_set_default_size(GTK_WINDOW(app.window), 1000, 640);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    app.stack = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(app.stack), build_login_page(), "login");
    gtk_stack_add_named(GTK_STACK(app.stack), build_main_page(), "main");
    gtk_box_pack_start(GTK_BOX(root), app.stack, TRUE, TRUE, 0);
    app.status = gtk_label_new("Chưa kết nối");
    gtk_widget_set_halign(app.status, GTK_ALIGN_START);
    gtk_box_pack_end(GTK_BOX(root), app.status, FALSE, FALSE, 4);
    gtk_container_add(GTK_CONTAINER(app.window), root);
    gtk_widget_show_all(app.window);
    gtk_widget_set_visible(app.admin_page, FALSE);   // chỉ hiện cho tài khoản quản trị
    gtk_stack_set_visible_child_name(GTK_STACK(app.stack), "login");
}

int main(int argc, char *argv[]) {
    GtkApplication *gtk_app = gtk_application_new("vn.edu.flightbooking.client", G_APPLICATION_FLAGS_NONE);
    g_signal_connect(gtk_app, "activate", G_CALLBACK(on_activate), NULL);
    int status = g_application_run(G_APPLICATION(gtk_app), argc, argv);
    if (app.client != NULL) cc_destroy(app.client);
    g_object_unref(gtk_app);
    return status;
}
