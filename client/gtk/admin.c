#include "app.h"

// ---------- Quản trị ----------

static void admin_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    char *text = g_strdup_printf("Đã cập nhật chuyến bay, %s vé bị ảnh hưởng", cc_field(response, 0));
    show_message(GTK_MESSAGE_INFO, text);
    g_free(text);
}

static void on_admin_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    request_async(admin_done, NULL, "ADMIN_FLIGHT", entry_text(app.admin_flight), combo_text(app.admin_kind),
                  entry_text(app.admin_time), entry_text(app.admin_reason), NULL);
}

GtkWidget *build_admin_page(void) {
    GtkWidget *grid = gtk_grid_new();
    gtk_container_set_border_width(GTK_CONTAINER(grid), 12);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
    app.admin_flight = labeled(grid, 0, "Mã chuyến bay", gtk_entry_new());
    app.admin_kind = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app.admin_kind), "DELAY", "Trễ chuyến");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app.admin_kind), "RESCHEDULE", "Đổi lịch");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app.admin_kind), "CANCEL", "Hủy chuyến");
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.admin_kind), 0);
    labeled(grid, 1, "Loại thay đổi", app.admin_kind);
    app.admin_time = labeled(grid, 2, "Giờ đi mới (giờ Unix; trống nếu hủy)", gtk_entry_new());
    app.admin_reason = labeled(grid, 3, "Lý do", gtk_entry_new());
    GtkWidget *send = gtk_button_new_with_label("Gửi thay đổi và thông báo");
    g_signal_connect(send, "clicked", G_CALLBACK(on_admin_clicked), NULL);
    gtk_grid_attach(GTK_GRID(grid), send, 1, 4, 1, 1);
    return grid;
}
