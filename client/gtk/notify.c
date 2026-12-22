#include "app.h"
#include <string.h>

// ---------- Thông báo ----------

void notifications_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    gtk_list_store_clear(app.notify_store);
    for (size_t i = 0; i < response->row_count; i++) {
        char created[32];
        cc_format_time(cc_row_field(response, i, 2), created, sizeof(created));
        GtkTreeIter iter;
        gtk_list_store_append(app.notify_store, &iter);
        gtk_list_store_set(app.notify_store, &iter, 0, cc_row_field(response, i, 0), 1, cc_row_field(response, i, 1),
                           2, created, 3, strcmp(cc_row_field(response, i, 3), "1") == 0 ? "Đã đọc" : "Mới",
                           4, cc_row_field(response, i, 4), -1);
    }
}

void refresh_notifications(void) {
    request_async(notifications_done, NULL, "NOTIFICATIONS", "0", NULL);
}

static void mark_read_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (!report_error(response)) refresh_notifications();
}

static void on_mark_read_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    char *id = selected_value(app.notify_view, 0);
    if (id != NULL) request_async(mark_read_done, NULL, "NOTIFY_READ", id, NULL);
    g_free(id);
}

static void on_notify_refresh_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    refresh_notifications();
}

GtkWidget *build_notify_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(page), 8);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *refresh = gtk_button_new_with_label("Làm mới");
    GtkWidget *read = gtk_button_new_with_label("Đánh dấu đã đọc");
    g_signal_connect(refresh, "clicked", G_CALLBACK(on_notify_refresh_clicked), NULL);
    g_signal_connect(read, "clicked", G_CALLBACK(on_mark_read_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(bar), refresh, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), read, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(page), bar, FALSE, FALSE, 0);
    const char *titles[] = { "Mã", "Loại", "Thời gian", "Trạng thái", "Nội dung" };
    gtk_box_pack_start(GTK_BOX(page), make_list(&app.notify_store, titles, 5, &app.notify_view), TRUE, TRUE, 0);
    return page;
}
