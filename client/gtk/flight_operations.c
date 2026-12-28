#include "app.h"
#include <string.h>

// ---------- Điều hành bay: tìm chuyến, chọn giờ đi mới bằng lịch và ô giờ phút, báo cho hành khách ----------

static GtkWidget *from_combo, *to_combo, *search_picker, *flight_list;
static GtkWidget *flight_entry, *flight_label, *kind_combo, *time_box, *day_picker, *hour_spin, *minute_spin, *reason_entry, *send_button;
static flight_t chosen;            // id rỗng khi chưa chọn từ danh sách
static int search_serial;

static gint64 new_departure(void) {
    GDate date = date_picker_get(day_picker);
    return vietnam_midnight(&date) + gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(hour_spin)) * 3600
         + gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(minute_spin)) * 60;
}

static void set_new_departure(gint64 unix_time) {
    GDate date = vietnam_date(unix_time);
    date_picker_set(day_picker, &date);
    gint64 seconds = unix_time - vietnam_midnight(&date);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(hour_spin), (double)(seconds / 3600));
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(minute_spin), (double)(seconds % 3600 / 60));
}

// ---------- Chọn chuyến ----------

static void on_flight_chosen(GtkWidget *button, gpointer data) {
    (void)data;
    flight_t flight = *button_flight(button);
    gtk_entry_set_text(GTK_ENTRY(flight_entry), flight.id);   // tín hiệu changed xóa chosen, nên gán chosen sau
    chosen = flight;
    char depart[48];
    format_clock(flight.depart_at, "%H:%M ngày %d/%m/%Y", depart, sizeof(depart));
    char *text = g_strdup_printf("%s, %s → %s\nGiờ đi hiện tại: %s", flight.number, city_name(flight.from), city_name(flight.to), depart);
    gtk_label_set_text(GTK_LABEL(flight_label), text);
    g_free(text);
    set_new_departure(flight.depart_at);
}

static void on_flight_id_changed(GtkEditable *entry, gpointer data) {
    (void)entry; (void)data;
    memset(&chosen, 0, sizeof(chosen));
    gtk_label_set_text(GTK_LABEL(flight_label), "Chọn chuyến trong danh sách, hoặc nhập mã chuyến nếu chuyến đã kín chỗ.");
}

// Dòng gọn hơn flight_card: quản trị viên cần giờ bay, không cần giá
static void add_flight_row(const flight_t *flight) {
    GtkWidget *card = box_new(GTK_ORIENTATION_HORIZONTAL, 16, "card");
    GtkWidget *badge = airline_badge(flight->airline_code);
    pack(card, badge);
    GtkWidget *names = box_new(GTK_ORIENTATION_VERTICAL, 2, NULL);
    pack(names, text_label(flight->number, "strong"));
    pack(names, text_label(flight->airline_name, "small muted"));
    gtk_widget_set_size_request(names, 130, -1);
    gtk_widget_set_valign(names, GTK_ALIGN_CENTER);
    pack(card, names);
    char depart[16], arrive[16];
    format_clock(flight->depart_at, "%H:%M", depart, sizeof(depart));
    format_clock(flight->arrive_at, "%H:%M", arrive, sizeof(arrive));
    char *times = g_strdup_printf("%s → %s", depart, arrive);
    pack_fill(card, text_label(times, "h2"));
    g_free(times);
    bool is_rescheduled = strcmp(flight->status, "RESCHEDULED") == 0;
    if (is_rescheduled || strcmp(flight->status, "DELAYED") == 0) {
        GtkWidget *changed = text_label(is_rescheduled ? "Đã đổi lịch" : "Đã dời giờ", "pill wait");
        gtk_widget_set_valign(changed, GTK_ALIGN_CENTER);
        pack(card, changed);
    }
    char *seats = g_strdup_printf("còn %d ghế", flight->free_seats);
    pack(card, text_label(seats, "small muted"));
    g_free(seats);
    pack(card, flight_button(flight, "Chọn", G_CALLBACK(on_flight_chosen), NULL));
    pack(flight_list, card);
}

static void flights_done(const cc_response_t *response, gpointer data) {
    if (GPOINTER_TO_INT(data) != search_serial) return;
    clear_children(flight_list);
    if (report_error(response)) {
        pack(flight_list, empty_state("warning-circle-duotone", "Chưa tải được danh sách chuyến", "Bấm Xem chuyến để thử lại."));
        gtk_widget_show_all(flight_list);
        return;
    }
    if (response->row_count == 0) {
        pack(flight_list, empty_state("airplane-tilt-duotone", "Không có chuyến đang bán", "Hãy đổi tuyến hoặc ngày bay."));
    }
    for (size_t i = 0; i < response->row_count; i++) {
        flight_t flight;
        if (flight_from_row(response, i, &flight)) add_flight_row(&flight);
    }
    gtk_widget_show_all(flight_list);
}

static void load_flights(void) {
    GDate date = date_picker_get(search_picker);
    char date_text[16];
    format_iso_date(&date, date_text, sizeof(date_text));
    search_serial++;
    request_async(flights_done, GINT_TO_POINTER(search_serial), "SEARCH", combo_text(from_combo), combo_text(to_combo), date_text,
                  "", "1", "ECONOMY", "DEPART", "", NULL);
}

void refresh_flight_operations(void) {
    load_flights();
}

static void on_search_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    load_flights();
}

// ---------- Gửi thay đổi ----------

static void flight_operations_done(const cc_response_t *response, gpointer data) {
    (void)data;
    gtk_widget_set_sensitive(send_button, TRUE);
    if (report_error(response)) return;
    char *text = g_strdup_printf("Đã cập nhật chuyến bay, %s vé bị ảnh hưởng", affected_ticket_count(response));
    show_toast(text, false);
    g_free(text);
    gtk_entry_set_text(GTK_ENTRY(flight_entry), "");
    gtk_entry_set_text(GTK_ENTRY(reason_entry), "");
    load_flights();
}

static void on_send_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    const char *kind = combo_text(kind_combo);
    bool is_cancel = strcmp(kind, "CANCEL") == 0;
    gint64 depart_at = new_departure();
    if (entry_text(flight_entry)[0] == '\0') {
        show_toast("Hãy chọn chuyến bay cần thay đổi", true);
        return;
    }
    if (entry_text(reason_entry)[0] == '\0') {
        show_toast("Hãy nhập lý do để báo cho hành khách", true);
        gtk_widget_grab_focus(reason_entry);
        return;
    }
    if (chosen.id[0] != '\0' && strcmp(kind, "DELAY") == 0 && depart_at <= chosen.depart_at) {
        show_toast("Trễ chuyến thì giờ đi mới phải muộn hơn giờ đi hiện tại", true);
        return;
    }
    char *name = g_strdup(chosen.id[0] != '\0' ? chosen.number : entry_text(flight_entry));
    char when[48], unix_text[32];
    format_clock(depart_at, "%H:%M ngày %d/%m/%Y", when, sizeof(when));
    char *title = g_strdup_printf(is_cancel ? "Hủy chuyến %s?" : "Đổi giờ bay chuyến %s?", name);
    char *hint = is_cancel ? g_strdup("Mọi hành khách có vé sẽ được báo. Bạn không thể hoàn tác.")
                           : g_strdup_printf("Giờ đi mới là %s. Mọi hành khách có vé sẽ được báo.", when);
    confirm_t question = {
        .title = title,
        .hint = hint,
        .accept_label = is_cancel ? "Hủy chuyến" : "Đổi giờ bay",
        .is_danger = is_cancel,
    };
    if (confirm(&question)) {
        snprintf(unix_text, sizeof(unix_text), "%lld", (long long)depart_at);
        gtk_widget_set_sensitive(send_button, FALSE);
        request_async(flight_operations_done, NULL, "SET_FLIGHT_STATUS", entry_text(flight_entry), kind, is_cancel ? "" : unix_text,
                      entry_text(reason_entry), NULL);
    }
    g_free(title);
    g_free(hint);
    g_free(name);
}

static void on_kind_changed(GtkComboBox *combo, gpointer data) {
    (void)combo; (void)data;
    gtk_widget_set_visible(time_box, strcmp(combo_text(kind_combo), "CANCEL") != 0);
}

static void on_add_minutes(GtkButton *button, gpointer data) {
    (void)button;
    set_new_departure(new_departure() + GPOINTER_TO_INT(data) * 60);
}

// Ô giờ, phút luôn hiện hai chữ số: 07, 05
static gboolean on_two_digits(GtkSpinButton *spin, gpointer data) {
    (void)data;
    char text[8];
    snprintf(text, sizeof(text), "%02d", (int)gtk_adjustment_get_value(gtk_spin_button_get_adjustment(spin)));
    gtk_entry_set_text(GTK_ENTRY(spin), text);
    return TRUE;
}

static GtkWidget *time_spin(int maximum, int step) {
    GtkWidget *spin = gtk_spin_button_new_with_range(0, maximum, step);
    // step 5 của ô phút chỉ là bước bấm mũi tên, gõ tay vẫn được phút lẻ
    gtk_spin_button_set_snap_to_ticks(GTK_SPIN_BUTTON(spin), FALSE);
    gtk_spin_button_set_wrap(GTK_SPIN_BUTTON(spin), TRUE);
    g_signal_connect(spin, "output", G_CALLBACK(on_two_digits), NULL);
    return spin;
}

static GtkWidget *build_time_box(void) {
    static const struct { const char *label; int minutes; } STEPS[] = {
        { "+30 phút", 30 }, { "+1 giờ", 60 }, { "+3 giờ", 180 }, { "+1 ngày", 1440 },
    };
    time_box = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    day_picker = date_picker_new(NULL, NULL);
    pack(time_box, field("Ngày đi mới", day_picker));
    GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 10, NULL);
    hour_spin = time_spin(23, 1);
    minute_spin = time_spin(59, 5);
    pack_fill(row, field("Giờ", hour_spin));
    pack_fill(row, field("Phút", minute_spin));
    pack(time_box, row);
    GtkWidget *steps = box_new(GTK_ORIENTATION_HORIZONTAL, 6, NULL);
    for (size_t i = 0; i < G_N_ELEMENTS(STEPS); i++) {
        pack_fill(steps, action_button(STEPS[i].label, "chip", G_CALLBACK(on_add_minutes), GINT_TO_POINTER(STEPS[i].minutes)));
    }
    pack(time_box, steps);
    pack(time_box, text_label("Giờ Việt Nam", "small muted"));
    return time_box;
}

GtkWidget *build_flight_operations_page(void) {
    GtkWidget *page = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "page");

    GtkWidget *left = box_new(GTK_ORIENTATION_VERTICAL, 12, NULL);
    add_class(left, "page-body");
    pack(left, text_label("Điều hành bay", "h2"));
    pack(left, text_label("Chọn chuyến bay (hạng phổ thông còn ghế)", "strong"));
    GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 10, NULL);
    from_combo = airport_combo_new("HAN");
    to_combo = airport_combo_new("SGN");
    search_picker = date_picker_new(NULL, NULL);
    GtkWidget *places = box_new(GTK_ORIENTATION_HORIZONTAL, 10, NULL);
    pack(places, field("Điểm đi", from_combo));
    pack(places, field("Điểm đến", to_combo));
    GtkWidget *day = box_new(GTK_ORIENTATION_HORIZONTAL, 10, NULL);
    pack(day, field("Ngày bay", search_picker));
    GtkWidget *search = action_button("Xem chuyến", "plain", G_CALLBACK(on_search_clicked), NULL);
    gtk_widget_set_valign(search, GTK_ALIGN_END);
    pack(day, search);
    pack(row, places);
    pack(row, day);
    stack_when_narrow(row, false);
    pack(left, row);
    flight_list = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    pack(left, flight_list);
    pack_fill(page, scrolled(left));

    GtkWidget *right = box_new(GTK_ORIENTATION_VERTICAL, 12, NULL);
    add_class(right, "page-body");
    GtkWidget *card = box_new(GTK_ORIENTATION_VERTICAL, 12, "card");
    pack(card, text_label("Thay đổi chuyến bay", "h2"));
    flight_entry = gtk_entry_new();
    pack(card, field("Mã chuyến bay", flight_entry));
    flight_label = wrap_label("", "small muted");
    gtk_label_set_max_width_chars(GTK_LABEL(flight_label), 38);
    pack(card, flight_label);
    g_signal_connect(flight_entry, "changed", G_CALLBACK(on_flight_id_changed), NULL);
    on_flight_id_changed(NULL, NULL);
    kind_combo = combo_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(kind_combo), "DELAY", "Trễ chuyến");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(kind_combo), "RESCHEDULE", "Đổi lịch bay");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(kind_combo), "CANCEL", "Hủy chuyến");
    gtk_combo_box_set_active(GTK_COMBO_BOX(kind_combo), 0);
    g_signal_connect(kind_combo, "changed", G_CALLBACK(on_kind_changed), NULL);
    pack(card, field("Loại thay đổi", kind_combo));
    pack(card, build_time_box());
    reason_entry = vietnamese_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(reason_entry), "Ví dụ: thời tiết xấu");
    pack(card, field("Lý do (gửi cho hành khách)", reason_entry));
    send_button = action_button("Lưu và báo hành khách", "primary", G_CALLBACK(on_send_clicked), NULL);
    pack(card, send_button);
    pack(right, card);
    GtkWidget *right_scroll = scrolled(right);
    gtk_widget_set_size_request(right_scroll, 440, -1);
    gtk_box_pack_start(GTK_BOX(page), right_scroll, FALSE, TRUE, 0);
    stack_when_narrow(page, true);
    GtkWidget *whole = box_new(GTK_ORIENTATION_VERTICAL, 0, "page");
    pack(whole, page_back("Quay lại", G_CALLBACK(on_page_back)));
    pack_fill(whole, page);
    return whole;
}
