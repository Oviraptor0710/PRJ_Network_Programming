#include "app.h"
#include <string.h>

// ---------- Đơn và vé ----------

static void bookings_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    gtk_list_store_clear(app.bookings_store);
    for (size_t i = 0; i < response->row_count; i++) {
        char created[32], depart[32];
        cc_format_time(cc_row_field(response, i, 2), created, sizeof(created));
        cc_format_time(cc_row_field(response, i, 5), depart, sizeof(depart));
        GtkTreeIter iter;
        gtk_list_store_append(app.bookings_store, &iter);
        gtk_list_store_set(app.bookings_store, &iter, 0, cc_row_field(response, i, 0), 1, cc_row_field(response, i, 1),
                           2, created, 3, cc_row_field(response, i, 3), 4, cc_row_field(response, i, 4), 5, depart,
                           6, cc_row_field(response, i, 6), -1);
    }
}

void refresh_bookings(void) {
    request_async(bookings_done, NULL, "BOOKINGS", NULL);
}

static void tickets_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    gtk_list_store_clear(app.tickets_store);
    for (size_t i = 0; i < response->row_count; i++) {
        char depart[32], price[48];
        cc_format_time(cc_row_field(response, i, 5), depart, sizeof(depart));
        cc_format_money(cc_row_field(response, i, 9), price, sizeof(price));
        GtkTreeIter iter;
        gtk_list_store_append(app.tickets_store, &iter);
        gtk_list_store_set(app.tickets_store, &iter, 0, cc_row_field(response, i, 0), 1, cc_row_field(response, i, 1),
                           2, cc_row_field(response, i, 2), 3, cc_row_field(response, i, 3),
                           4, cc_row_field(response, i, 4), 5, depart, 6, cc_row_field(response, i, 6),
                           7, cc_row_field(response, i, 7), 8, cc_row_field(response, i, 8), 9, price, -1);
    }
}

static void on_booking_selected(GtkTreeSelection *selection, gpointer data) {
    (void)selection; (void)data;
    char *code = selected_value(app.bookings_view, 0);
    if (code != NULL) request_async(tickets_done, NULL, "TICKETS", code, NULL);
    g_free(code);
}

static void ticket_detail_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    char depart[32], arrive[32], price[48];
    cc_format_time(cc_field(response, 8), depart, sizeof(depart));
    cc_format_time(cc_field(response, 9), arrive, sizeof(arrive));
    cc_format_money(cc_field(response, 12), price, sizeof(price));
    char *text = g_strdup_printf("Vé %s (mã đặt chỗ %s)\nHành khách: %s, giấy tờ %s\n%s %s: %s → %s\nĐi %s, đến %s\n"
                                 "Ghế %s, hạng %s, giá %s\nTrạng thái: %s",
                                 cc_field(response, 0), cc_field(response, 1), cc_field(response, 2), cc_field(response, 3),
                                 cc_field(response, 4), cc_field(response, 5), cc_field(response, 6), cc_field(response, 7),
                                 depart, arrive, cc_field(response, 10), cc_field(response, 11), price,
                                 cc_field(response, 13));
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(app.window), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_NONE,
                                               "%s", text);
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "Xuất file HTML để in", GTK_RESPONSE_ACCEPT, "Đóng", GTK_RESPONSE_CLOSE, NULL);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        GtkWidget *chooser = gtk_file_chooser_dialog_new("Lưu vé", GTK_WINDOW(app.window), GTK_FILE_CHOOSER_ACTION_SAVE,
                                                         "Hủy", GTK_RESPONSE_CANCEL, "Lưu", GTK_RESPONSE_ACCEPT, NULL);
        char *name = g_strdup_printf("ve-%s.html", cc_field(response, 0));
        gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(chooser), name);
        g_free(name);
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(chooser), TRUE);
        if (gtk_dialog_run(GTK_DIALOG(chooser)) == GTK_RESPONSE_ACCEPT) {
            char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(chooser));
            if (cc_export_ticket(response, path) == 0) set_status("Đã lưu vé; mở bằng trình duyệt và nhấn Ctrl+P để in");
            else show_message(GTK_MESSAGE_ERROR, "Không ghi được file");
            g_free(path);
        }
        gtk_widget_destroy(chooser);
    }
    gtk_widget_destroy(dialog);
    g_free(text);
}

static void on_detail_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    char *ticket = selected_value(app.tickets_view, 0);
    if (ticket == NULL) {
        show_message(GTK_MESSAGE_INFO, "Hãy chọn một vé");
        return;
    }
    request_async(ticket_detail_done, NULL, "TICKET", ticket, NULL);
    g_free(ticket);
}

static void cancel_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    char refund[48];
    cc_format_money(cc_field(response, 1), refund, sizeof(refund));
    char *text = g_strdup_printf("Vé đã hủy (%s). Số tiền hoàn: %s. Kết quả hoàn tiền sẽ báo qua thông báo.",
                                 cc_field(response, 0), refund);
    show_message(GTK_MESSAGE_INFO, text);
    g_free(text);
    on_booking_selected(NULL, NULL);
    refresh_bookings();
}

static void cancel_quote_done(const cc_response_t *response, gpointer data) {
    char *ticket = data;
    if (!report_error(response)) {
        char fee[48], refund[48];
        cc_format_money(cc_field(response, 0), fee, sizeof(fee));
        cc_format_money(cc_field(response, 1), refund, sizeof(refund));
        char *text = g_strdup_printf("Hủy vé %s?\nPhí hủy: %s\nSố tiền được hoàn: %s", ticket, fee, refund);
        if (confirm(text)) request_async(cancel_done, NULL, "CANCEL", ticket, NULL);
        g_free(text);
    }
    g_free(ticket);
}

static void on_cancel_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    char *ticket = selected_value(app.tickets_view, 0);
    if (ticket == NULL) {
        show_message(GTK_MESSAGE_INFO, "Hãy chọn một vé");
        return;
    }
    request_async(cancel_quote_done, ticket, "CANCEL_QUOTE", ticket, NULL);   // cancel_quote_done giải phóng ticket
}

typedef struct {
    char *ticket, *flight, *seat_class;
} change_t;

static void change_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    if (strcmp(cc_text(response), "DONE") == 0) {
        show_message(GTK_MESSAGE_INFO, "Đã đổi vé. Vé mới đã được cấp.");
        on_booking_selected(NULL, NULL);
    }
    else {
        // PAYMENT_REQUIRED: cần trả thêm, tiếp tục thanh toán qua VNPAY
        request_async(pay_done, NULL, "PAY", cc_field(response, 0), NULL);
        show_message(GTK_MESSAGE_INFO, "Cần thanh toán phần chênh lệch; trang VNPAY sẽ được mở.");
    }
    refresh_bookings();
}

static void change_quote_done(const cc_response_t *response, gpointer data) {
    change_t *change = data;
    if (!report_error(response)) {
        char fee[48], difference[48], total[48];
        cc_format_money(cc_field(response, 0), fee, sizeof(fee));
        cc_format_money(cc_field(response, 1), difference, sizeof(difference));
        cc_format_money(cc_field(response, 2), total, sizeof(total));
        char *text = g_strdup_printf("Đổi vé %s sang chuyến %s?\nPhí đổi: %s\nChênh lệch giá: %s\nTổng phải trả: %s",
                                     change->ticket, change->flight, fee, difference, total);
        if (confirm(text)) request_async(change_done, NULL, "CHANGE", change->ticket, change->flight, change->seat_class, "", NULL);
        g_free(text);
    }
    g_free(change->ticket);
    g_free(change->flight);
    g_free(change->seat_class);
    g_free(change);
}

static void on_change_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    char *ticket = selected_value(app.tickets_view, 0);
    if (ticket == NULL) {
        show_message(GTK_MESSAGE_INFO, "Hãy chọn một vé");
        return;
    }
    GtkWidget *dialog = gtk_dialog_new_with_buttons("Đổi vé", GTK_WINDOW(app.window), GTK_DIALOG_MODAL, "Hủy",
                                                    GTK_RESPONSE_CANCEL, "Xem báo giá", GTK_RESPONSE_OK, NULL);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
    GtkWidget *flight = labeled(grid, 0, "Mã chuyến mới (xem cột \"Mã chuyến\" ở tab Tìm chuyến)", gtk_entry_new());
    GtkWidget *seat_class = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(seat_class), "ECONOMY", "Phổ thông");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(seat_class), "BUSINESS", "Thương gia");
    gtk_combo_box_set_active(GTK_COMBO_BOX(seat_class), 0);
    labeled(grid, 1, "Hạng mới", seat_class);
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), grid, TRUE, TRUE, 8);
    gtk_widget_show_all(dialog);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK) {
        change_t *change = g_new0(change_t, 1);
        change->ticket = ticket;
        change->flight = g_strdup(entry_text(flight));
        change->seat_class = g_strdup(combo_text(seat_class));
        request_async(change_quote_done, change, "CHANGE_QUOTE", change->ticket, change->flight, change->seat_class, NULL);
    }
    else {
        g_free(ticket);
    }
    gtk_widget_destroy(dialog);
}

static void order_status_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    char amount[48], expires[32];
    cc_format_money(cc_field(response, 3), amount, sizeof(amount));
    cc_format_time(cc_field(response, 4), expires, sizeof(expires));
    char *text = g_strdup_printf("Đơn %s (%s): %s\nSố tiền %s, hạn giữ ghế %s\nMã đặt chỗ %s", cc_field(response, 0),
                                 cc_field(response, 1), cc_field(response, 2), amount, expires, cc_field(response, 5));
    show_message(GTK_MESSAGE_INFO, text);
    g_free(text);
}

// Hỏi mã đơn rồi gọi lệnh (ORDER hoặc PAY)
static void ask_order_then(const char *title, const char *command, done_fn done) {
    GtkWidget *dialog = gtk_dialog_new_with_buttons(title, GTK_WINDOW(app.window), GTK_DIALOG_MODAL, "Hủy",
                                                    GTK_RESPONSE_CANCEL, "OK", GTK_RESPONSE_OK, NULL);
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Mã đơn (order id)");
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), entry, TRUE, TRUE, 8);
    gtk_widget_show_all(dialog);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_OK) request_async(done, NULL, command, entry_text(entry), NULL);
    gtk_widget_destroy(dialog);
}

static void on_order_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    ask_order_then("Trạng thái đơn", "ORDER", order_status_done);
}

static void on_pay_order_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    ask_order_then("Thanh toán đơn", "PAY", pay_done);
}

static void on_refresh_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    refresh_bookings();
}

GtkWidget *build_tickets_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(page), 8);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    struct { const char *label; GCallback callback; } buttons[] = {
        { "Làm mới", G_CALLBACK(on_refresh_clicked) }, { "Chi tiết / In vé", G_CALLBACK(on_detail_clicked) },
        { "Hủy vé", G_CALLBACK(on_cancel_clicked) }, { "Đổi vé", G_CALLBACK(on_change_clicked) },
        { "Trạng thái đơn", G_CALLBACK(on_order_clicked) }, { "Thanh toán đơn", G_CALLBACK(on_pay_order_clicked) },
    };
    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
        GtkWidget *button = gtk_button_new_with_label(buttons[i].label);
        g_signal_connect(button, "clicked", buttons[i].callback, NULL);
        gtk_box_pack_start(GTK_BOX(bar), button, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(page), bar, FALSE, FALSE, 0);

    const char *booking_titles[] = { "Mã đặt chỗ", "Loại", "Ngày tạo", "Từ", "Đến", "Giờ đi", "Trạng thái đơn" };
    gtk_box_pack_start(GTK_BOX(page), make_list(&app.bookings_store, booking_titles, 7, &app.bookings_view), TRUE, TRUE, 0);
    g_signal_connect(gtk_tree_view_get_selection(GTK_TREE_VIEW(app.bookings_view)), "changed",
                     G_CALLBACK(on_booking_selected), NULL);
    const char *ticket_titles[] = { "Số vé", "Hành khách", "Chuyến", "Từ", "Đến", "Giờ đi", "Ghế", "Hạng", "Trạng thái", "Giá" };
    gtk_box_pack_start(GTK_BOX(page), make_list(&app.tickets_store, ticket_titles, 10, &app.tickets_view), TRUE, TRUE, 0);
    return page;
}
