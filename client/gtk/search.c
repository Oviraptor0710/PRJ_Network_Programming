#include "app.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

// ---------- Tìm kiếm và so sánh ----------

static void search_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    gtk_list_store_clear(app.search_store);
    for (size_t i = 0; i < response->row_count; i++) {
        char depart[32], arrive[32], price[48];
        cc_format_time(cc_row_field(response, i, 7), depart, sizeof(depart));
        cc_format_time(cc_row_field(response, i, 8), arrive, sizeof(arrive));
        cc_format_money(cc_row_field(response, i, 11), price, sizeof(price));
        GtkTreeIter iter;
        gtk_list_store_append(app.search_store, &iter);
        gtk_list_store_set(app.search_store, &iter, 0, cc_row_field(response, i, 0), 1, cc_row_field(response, i, 1),
                           2, cc_row_field(response, i, 3), 3, cc_row_field(response, i, 4),
                           4, cc_row_field(response, i, 5), 5, cc_row_field(response, i, 6), 6, depart, 7, arrive,
                           8, cc_row_field(response, i, 9), 9, cc_row_field(response, i, 10), 10, price,
                           11, cc_row_field(response, i, 12), -1);
    }
    char *text = g_strdup_printf("Tìm thấy %zu chuyến", response->row_count);
    set_status(text);
    g_free(text);
}

static void compare_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    gtk_list_store_clear(app.compare_store);
    for (size_t i = 0; i < response->row_count; i++) {
        char low[48], average[48], earliest[32];
        cc_format_money(cc_row_field(response, i, 3), low, sizeof(low));
        cc_format_money(cc_row_field(response, i, 4), average, sizeof(average));
        cc_format_time(cc_row_field(response, i, 6), earliest, sizeof(earliest));
        GtkTreeIter iter;
        gtk_list_store_append(app.compare_store, &iter);
        gtk_list_store_set(app.compare_store, &iter, 0, cc_row_field(response, i, 1), 1, cc_row_field(response, i, 2),
                           2, low, 3, average, 4, cc_row_field(response, i, 5), 5, earliest, -1);
    }
    set_status("Đã so sánh các hãng");
}

static void on_search_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    char passengers[8];
    snprintf(passengers, sizeof(passengers), "%d", gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app.passengers_spin)));
    app.return_flight[0] = '\0';
    request_async(search_done, NULL, "SEARCH", entry_text(app.from_entry), entry_text(app.to_entry),
                  entry_text(app.date_entry), entry_text(app.return_entry), passengers, combo_text(app.class_combo),
                  combo_text(app.sort_combo), "", NULL);
}

static void on_compare_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    char passengers[8];
    snprintf(passengers, sizeof(passengers), "%d", gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app.passengers_spin)));
    request_async(compare_done, NULL, "COMPARE", entry_text(app.from_entry), entry_text(app.to_entry),
                  entry_text(app.date_entry), passengers, combo_text(app.class_combo), NULL);
}

// ---------- Đặt vé: sơ đồ ghế, hành khách, thanh toán ----------

typedef struct {
    GtkWidget *dialog;
    GtkWidget *grid;                 // sơ đồ ghế
    GtkWidget *email_entry;
    GtkWidget *name_entries[9], *birth_entries[9], *id_entries[9];
    GtkWidget *book_button, *pay_button, *result_label;
    int passengers;
    char flight_id[16];
    char return_flight_id[16];
    char seat_class[12];
    GPtrArray *chosen_seats;         // ghế đã bấm, theo thứ tự (chuỗi sở hữu bởi mảng)
    char order_id[16];
    gint64 hold_deadline;            // giờ máy (giây) khi hết hạn giữ ghế
    guint timer;
} booking_t;

static void seat_toggled(GtkToggleButton *button, gpointer pointer) {
    booking_t *booking = pointer;
    const char *seat = gtk_button_get_label(GTK_BUTTON(button));
    if (gtk_toggle_button_get_active(button)) {
        if ((int)booking->chosen_seats->len >= booking->passengers) {
            gtk_toggle_button_set_active(button, FALSE);   // chọn thừa số ghế theo số khách
            return;
        }
        g_ptr_array_add(booking->chosen_seats, g_strdup(seat));
    }
    else {
        for (guint i = 0; i < booking->chosen_seats->len; i++) {
            if (strcmp(g_ptr_array_index(booking->chosen_seats, i), seat) == 0) {
                g_ptr_array_remove_index(booking->chosen_seats, i);
                break;
            }
        }
    }
}

static void seatmap_done(const cc_response_t *response, gpointer pointer) {
    booking_t *booking = pointer;
    if (report_error(response)) return;
    for (size_t i = 0; i < response->row_count; i++) {
        const char *seat = cc_row_field(response, i, 0);
        bool is_free = strcmp(cc_row_field(response, i, 1), "FREE") == 0;
        GtkWidget *button = gtk_toggle_button_new_with_label(seat);
        gtk_widget_set_sensitive(button, is_free);
        g_signal_connect(button, "toggled", G_CALLBACK(seat_toggled), booking);
        // Hàng là số đứng đầu, cột là chữ cái cuối: 12A -> hàng 12, cột A
        int row = atoi(seat);
        int column = seat[strlen(seat) - 1] - 'A';
        gtk_grid_attach(GTK_GRID(booking->grid), button, column + (column >= 3 ? 1 : 0), row, 1, 1);   // chừa lối đi sau cột C
    }
    gtk_widget_show_all(booking->grid);
}

static gboolean hold_tick(gpointer pointer) {
    booking_t *booking = pointer;
    gint64 remaining = booking->hold_deadline - g_get_real_time() / G_USEC_PER_SEC;
    char *text;
    if (remaining > 0) text = g_strdup_printf("Còn %02d:%02d để thanh toán", (int)(remaining / 60), (int)(remaining % 60));
    else text = g_strdup("Đơn đã hết hạn giữ ghế");
    gtk_label_set_text(GTK_LABEL(booking->result_label), text);
    g_free(text);
    return remaining > 0 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

void pay_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    // Mở trang thanh toán VNPAY bằng trình duyệt; trạng thái đơn đến sau bằng PUSH|ORDER và PUSH|TICKET
    const char *link = cc_field(response, 0);
    GError *error = NULL;
    if (!gtk_show_uri_on_window(GTK_WINDOW(app.window), link, GDK_CURRENT_TIME, &error)) {
        show_message(GTK_MESSAGE_WARNING, "Không mở được trình duyệt. Link thanh toán đã được chép vào ô nhớ tạm.");
        gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), link, -1);
        g_clear_error(&error);
    }
    set_status("Đã mở trang thanh toán VNPAY, vé sẽ đến khi thanh toán được xác nhận");
}

static void on_pay_clicked(GtkButton *button, gpointer pointer) {
    (void)button;
    booking_t *booking = pointer;
    request_async(pay_done, NULL, "PAY", booking->order_id, NULL);
}

static void book_done(const cc_response_t *response, gpointer pointer) {
    booking_t *booking = pointer;
    if (report_error(response)) return;
    snprintf(booking->order_id, sizeof(booking->order_id), "%s", cc_field(response, 2));
    int64_t expires = atoll(cc_field(response, 4));
    booking->hold_deadline = g_get_real_time() / G_USEC_PER_SEC + (expires - ((int64_t)time(NULL) + cc_clock_offset(app.client)));
    char total[48];
    cc_format_money(cc_field(response, 3), total, sizeof(total));
    char *text = g_strdup_printf("Mã đặt chỗ %s, đơn %s, tổng %s", cc_field(response, 1), booking->order_id, total);
    set_status(text);
    g_free(text);
    gtk_widget_set_sensitive(booking->book_button, FALSE);
    gtk_widget_set_sensitive(booking->pay_button, TRUE);
    booking->timer = g_timeout_add_seconds(1, hold_tick, booking);
    hold_tick(booking);
    refresh_bookings();
}

static void on_book_clicked(GtkButton *button, gpointer pointer) {
    (void)button;
    booking_t *booking = pointer;
    GPtrArray *args = g_ptr_array_new();
    char count_text[8];
    snprintf(count_text, sizeof(count_text), "%d", booking->passengers);
    g_ptr_array_add(args, booking->seat_class);
    g_ptr_array_add(args, (gpointer)entry_text(booking->email_entry));
    g_ptr_array_add(args, booking->flight_id);
    g_ptr_array_add(args, booking->return_flight_id);
    g_ptr_array_add(args, count_text);
    for (int i = 0; i < booking->passengers; i++) {
        const char *name = entry_text(booking->name_entries[i]);
        const char *id = entry_text(booking->id_entries[i]);
        if (name[0] == '\0' || id[0] == '\0') {
            show_message(GTK_MESSAGE_WARNING, "Mỗi hành khách cần họ tên và số giấy tờ");
            g_ptr_array_free(args, TRUE);
            return;
        }
        g_ptr_array_add(args, (gpointer)name);
        g_ptr_array_add(args, (gpointer)entry_text(booking->birth_entries[i]));
        g_ptr_array_add(args, (gpointer)id);
        g_ptr_array_add(args, (gint)i < (gint)booking->chosen_seats->len ? g_ptr_array_index(booking->chosen_seats, (guint)i) : (gpointer)"");
        g_ptr_array_add(args, (gpointer)"");   // ghế chiều về: để server tự chọn
    }
    request_start(book_done, booking, "BOOK", (const char *const *)args->pdata, args->len);
    g_ptr_array_free(args, TRUE);
}

static void open_booking_dialog(const char *flight_id, const char *return_flight_id) {
    booking_t *booking = g_new0(booking_t, 1);
    booking->passengers = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(app.passengers_spin));
    snprintf(booking->flight_id, sizeof(booking->flight_id), "%s", flight_id);
    snprintf(booking->return_flight_id, sizeof(booking->return_flight_id), "%s", return_flight_id);
    snprintf(booking->seat_class, sizeof(booking->seat_class), "%s", combo_text(app.class_combo));
    booking->chosen_seats = g_ptr_array_new_with_free_func(g_free);

    booking->dialog = gtk_dialog_new_with_buttons("Đặt vé", GTK_WINDOW(app.window), GTK_DIALOG_MODAL, "Đóng",
                                                  GTK_RESPONSE_CLOSE, NULL);
    gtk_window_set_default_size(GTK_WINDOW(booking->dialog), 720, 560);
    GtkWidget *content = gtk_dialog_get_content_area(GTK_DIALOG(booking->dialog));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_pack_start(GTK_BOX(content), box, TRUE, TRUE, 8);

    // Bên trái: sơ đồ ghế
    GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    char *caption = g_strdup_printf("Chọn tối đa %d ghế chiều đi (bỏ trống để hệ thống tự chọn)", booking->passengers);
    gtk_box_pack_start(GTK_BOX(left), gtk_label_new(caption), FALSE, FALSE, 0);
    g_free(caption);
    booking->grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(booking->grid), 2);
    gtk_grid_set_column_spacing(GTK_GRID(booking->grid), 2);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_container_add(GTK_CONTAINER(scroll), booking->grid);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_pack_start(GTK_BOX(left), scroll, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), left, TRUE, TRUE, 0);

    // Bên phải: hành khách
    GtkWidget *right = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(right), 4);
    gtk_grid_set_column_spacing(GTK_GRID(right), 6);
    booking->email_entry = labeled(right, 0, "Email liên hệ", gtk_entry_new());
    for (int i = 0; i < booking->passengers; i++) {
        char *label = g_strdup_printf("Hành khách %d", i + 1);
        gtk_grid_attach(GTK_GRID(right), gtk_label_new(label), 0, 1 + i * 3, 2, 1);
        g_free(label);
        booking->name_entries[i] = labeled(right, 2 + i * 3 - 0, "Họ tên", gtk_entry_new());
        booking->birth_entries[i] = labeled(right, 3 + i * 3 - 0, "Ngày sinh (YYYY-MM-DD)", gtk_entry_new());
        booking->id_entries[i] = labeled(right, 4 + i * 3 - 0, "Số CCCD/hộ chiếu", gtk_entry_new());
    }
    gtk_box_pack_start(GTK_BOX(box), right, FALSE, FALSE, 0);

    booking->result_label = gtk_label_new("");
    booking->book_button = gtk_button_new_with_label("Giữ ghế và tạo đơn");
    booking->pay_button = gtk_button_new_with_label("Thanh toán VNPAY");
    gtk_widget_set_sensitive(booking->pay_button, FALSE);
    g_signal_connect(booking->book_button, "clicked", G_CALLBACK(on_book_clicked), booking);
    g_signal_connect(booking->pay_button, "clicked", G_CALLBACK(on_pay_clicked), booking);
    // GTK_RESPONSE_NONE: bấm nút không đóng hộp thoại
    gtk_dialog_add_action_widget(GTK_DIALOG(booking->dialog), booking->result_label, GTK_RESPONSE_NONE);
    gtk_dialog_add_action_widget(GTK_DIALOG(booking->dialog), booking->book_button, GTK_RESPONSE_NONE);
    gtk_dialog_add_action_widget(GTK_DIALOG(booking->dialog), booking->pay_button, GTK_RESPONSE_NONE);

    request_async(seatmap_done, booking, "SEATMAP", flight_id, booking->seat_class, NULL);
    gtk_widget_show_all(booking->dialog);
    while (gtk_dialog_run(GTK_DIALOG(booking->dialog)) == GTK_RESPONSE_NONE) {
    }
    if (booking->timer != 0) g_source_remove(booking->timer);
    gtk_widget_destroy(booking->dialog);
    // booking còn có thể được tham chiếu bởi phản hồi đang bay (seatmap_done); để rò rỉ một struct nhỏ còn hơn
    // truy cập bộ nhớ đã giải phóng. Dọn danh sách ghế vì không ai dùng nữa.
    g_ptr_array_free(booking->chosen_seats, TRUE);
    booking->chosen_seats = g_ptr_array_new();
}

static void on_book_selected_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    char *direction = selected_value(app.search_view, 0);
    char *flight_id = selected_value(app.search_view, 1);
    if (flight_id == NULL) {
        show_message(GTK_MESSAGE_INFO, "Hãy chọn một chuyến trong danh sách");
        return;
    }
    if (g_strcmp0(direction, "RET") == 0) {
        snprintf(app.return_flight, sizeof(app.return_flight), "%s", flight_id);
        set_status("Đã chọn chuyến về. Chọn một chuyến đi (OUT) rồi bấm Đặt vé.");
    }
    else {
        open_booking_dialog(flight_id, app.return_flight);
    }
    g_free(direction);
    g_free(flight_id);
}

GtkWidget *build_search_page(void) {
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(page), 8);

    GtkWidget *form = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(form), 6);
    gtk_grid_set_row_spacing(GTK_GRID(form), 4);
    app.from_entry = entry_with("HAN");
    app.to_entry = entry_with("SGN");
    app.date_entry = entry_with("");
    gtk_entry_set_placeholder_text(GTK_ENTRY(app.date_entry), "YYYY-MM-DD");
    app.return_entry = entry_with("");
    gtk_entry_set_placeholder_text(GTK_ENTRY(app.return_entry), "ngày về (khứ hồi)");
    app.passengers_spin = gtk_spin_button_new_with_range(1, 9, 1);
    app.class_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app.class_combo), "ECONOMY", "Phổ thông");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app.class_combo), "BUSINESS", "Thương gia");
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.class_combo), 0);
    app.sort_combo = gtk_combo_box_text_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app.sort_combo), "PRICE", "Giá thấp nhất");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app.sort_combo), "DURATION", "Bay ngắn nhất");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(app.sort_combo), "DEPART", "Giờ đi sớm nhất");
    gtk_combo_box_set_active(GTK_COMBO_BOX(app.sort_combo), 0);
    GtkWidget *search = gtk_button_new_with_label("Tìm chuyến");
    GtkWidget *compare = gtk_button_new_with_label("So sánh các hãng");
    GtkWidget *book = gtk_button_new_with_label("Đặt vé chuyến đã chọn");
    g_signal_connect(search, "clicked", G_CALLBACK(on_search_clicked), NULL);
    g_signal_connect(compare, "clicked", G_CALLBACK(on_compare_clicked), NULL);
    g_signal_connect(book, "clicked", G_CALLBACK(on_book_selected_clicked), NULL);

    GtkWidget *widgets[] = { gtk_label_new("Từ"), app.from_entry, gtk_label_new("Đến"), app.to_entry,
                             gtk_label_new("Ngày đi"), app.date_entry, app.return_entry,
                             gtk_label_new("Số khách"), app.passengers_spin, app.class_combo, app.sort_combo };
    for (size_t i = 0; i < sizeof(widgets) / sizeof(widgets[0]); i++) gtk_grid_attach(GTK_GRID(form), widgets[i], (gint)i, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(form), search, 0, 1, 2, 1);
    gtk_grid_attach(GTK_GRID(form), compare, 2, 1, 2, 1);
    gtk_grid_attach(GTK_GRID(form), book, 4, 1, 3, 1);
    gtk_box_pack_start(GTK_BOX(page), form, FALSE, FALSE, 0);

    GtkWidget *results = gtk_notebook_new();
    const char *search_titles[] = { "Chiều", "Mã chuyến", "Hãng", "Số hiệu", "Từ", "Đến", "Giờ đi", "Giờ đến", "Phút bay",
                                    "Hạng", "Giá/khách", "Ghế trống" };
    gtk_notebook_append_page(GTK_NOTEBOOK(results),
                             make_list(&app.search_store, search_titles, 12, &app.search_view), gtk_label_new("Chuyến bay"));
    const char *compare_titles[] = { "Hãng", "Số chuyến", "Giá thấp nhất", "Giá trung bình", "Phút bay ngắn nhất", "Giờ đi sớm nhất" };
    GtkWidget *compare_view;
    gtk_notebook_append_page(GTK_NOTEBOOK(results), make_list(&app.compare_store, compare_titles, 6, &compare_view),
                             gtk_label_new("So sánh"));
    gtk_box_pack_start(GTK_BOX(page), results, TRUE, TRUE, 0);
    return page;
}
