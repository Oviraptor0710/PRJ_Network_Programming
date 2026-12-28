#include "app.h"
#include <string.h>

// ---------- Tìm chuyến bay: ô tìm kiếm, so sánh hãng, chọn chuyến đi rồi chuyến về ----------

enum { OUTBOUND, INBOUND };

typedef struct {
    char from[8], to[8];
    GDate date;
    char airline[8];               // lọc theo hãng; rỗng: mọi hãng
} leg_t;

static GtkWidget *one_way_radio, *round_trip_radio, *from_combo, *to_combo, *depart_picker, *return_picker, *return_field;
static GtkWidget *passengers_spin, *class_combo, *sort_combo;
static GtkWidget *results, *results_back, *results_title, *results_day, *previous_day_button, *chosen_strip, *chosen_label;
static GtkWidget *airline_chips, *flight_list, *popular, *intro;

// Điều kiện của lần tìm gần nhất. Tách khỏi ô nhập để sửa ô nhập không ảnh hưởng kết quả đang xem.
static leg_t legs[2];
static int current_leg;
static bool is_round_trip;
static int passenger_count;
static char seat_class[12];
static flight_t outbound_flight;
static int search_serial;          // tăng mỗi lần tải lại; phản hồi mang số cũ thì bỏ
static int airline_serial;         // như trên, cho lần so sánh hãng
static int airline_columns = 1;    // số thẻ hãng trên một hàng
static int airline_chip_count;     // số thẻ hãng đã xếp

static void load_flights(void);
static void load_airlines(void);

// ---------- Kết quả ----------

static void show_flights_placeholder(GtkWidget *widget) {
    clear_children(flight_list);
    pack(flight_list, widget);
    gtk_widget_show_all(flight_list);
}

static void on_flight_chosen(GtkWidget *button, gpointer data) {
    (void)data;
    flight_t flight = *button_flight(button);   // chép ra vì danh sách chứa nút này có thể bị xóa ngay sau đây
    if (current_leg == OUTBOUND && is_round_trip) {
        outbound_flight = flight;
        current_leg = INBOUND;
        load_airlines();
        load_flights();
    }
    else if (current_leg == INBOUND) {
        open_booking(&outbound_flight, &flight, passenger_count, seat_class);
    }
    else {
        open_booking(&flight, NULL, passenger_count, seat_class);
    }
}

static void flights_done(const cc_response_t *response, gpointer data) {
    if (GPOINTER_TO_INT(data) != search_serial) return;
    if (report_error(response)) {
        show_flights_placeholder(empty_state("warning-circle-duotone", "Chưa tải được chuyến bay",
                                             response->code == 0 ? "Kết nối bị gián đoạn, hãy bấm Tìm chuyến bay lần nữa."
                                                                 : cc_text(response)));
        return;
    }
    clear_children(flight_list);
    int shown = 0;
    for (size_t i = 0; i < response->row_count; i++) {
        flight_t flight;
        if (!flight_from_row(response, i, &flight)) continue;
        // Về cùng ngày: chuyến về phải cất cánh sau khi chuyến đi hạ cánh, server cũng từ chối nếu không
        if (current_leg == INBOUND && flight.depart_at <= outbound_flight.arrive_at) continue;
        const char *text = current_leg == OUTBOUND && is_round_trip ? "Chọn chuyến đi"
                         : current_leg == INBOUND ? "Chọn chuyến về" : "Đặt vé";
        pack(flight_list, flight_card(&flight, text, G_CALLBACK(on_flight_chosen), NULL));
        shown++;
    }
    if (shown == 0) {
        show_flights_placeholder(empty_state("airplane-tilt-duotone", "Không có chuyến phù hợp",
                                             "Thử ngày khác, chọn mọi hãng, hoặc giảm số khách."));
    }
    gtk_widget_show_all(flight_list);
}

static void load_flights(void) {
    leg_t *leg = &legs[current_leg];
    char date[16], passengers[8], day[48];
    format_iso_date(&leg->date, date, sizeof(date));
    snprintf(passengers, sizeof(passengers), "%d", passenger_count);
    format_day(vietnam_midnight(&leg->date), day, sizeof(day));

    char *title = g_strdup_printf("%s%s → %s", !is_round_trip ? "" : current_leg == OUTBOUND ? "Chiều đi: " : "Chiều về: ",
                                  city_name(leg->from), city_name(leg->to));
    gtk_label_set_text(GTK_LABEL(results_title), title);
    g_free(title);
    char *detail = g_strdup_printf("%s · %d khách · %s", day, passenger_count, seat_class_name(seat_class));
    gtk_label_set_text(GTK_LABEL(results_day), detail);
    g_free(detail);
    GDate earliest = current_leg == INBOUND ? legs[OUTBOUND].date : vietnam_date(server_now());
    gtk_widget_set_sensitive(previous_day_button, g_date_compare(&leg->date, &earliest) > 0);

    gtk_widget_set_visible(chosen_strip, current_leg == INBOUND);
    if (current_leg == INBOUND) {
        char clock_text[16], chosen_day[48], price[48];
        format_clock(outbound_flight.depart_at, "%H:%M", clock_text, sizeof(clock_text));
        format_day(outbound_flight.depart_at, chosen_day, sizeof(chosen_day));
        format_money(outbound_flight.price, price, sizeof(price));
        char *text = g_strdup_printf("Đã chọn chuyến đi %s, %s %s, %s mỗi khách", outbound_flight.number, clock_text, chosen_day, price);
        gtk_label_set_text(GTK_LABEL(chosen_label), text);
        g_free(text);
    }
    gtk_widget_hide(popular);
    gtk_widget_hide(intro);        // nhường chỗ cho danh sách chuyến bay
    gtk_widget_show(results_back);
    gtk_widget_show(results);

    show_flights_placeholder(add_class(gtk_label_new("Đang tìm chuyến bay..."), "card muted"));
    search_serial++;
    // Mỗi chiều tìm riêng, để lọc hãng và đổi ngày chiều này không đụng chiều kia
    request_async(flights_done, GINT_TO_POINTER(search_serial), "SEARCH", leg->from, leg->to, date, "", passengers, seat_class,
                  combo_text(sort_combo), leg->airline, NULL);
}

// ---------- So sánh và lọc theo hãng ----------

static void on_airline_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    const char *code = g_object_get_data(G_OBJECT(button), "airline");
    g_strlcpy(legs[current_leg].airline, code, sizeof(legs[current_leg].airline));
    GList *chips = gtk_container_get_children(GTK_CONTAINER(airline_chips));
    for (GList *item = chips; item != NULL; item = item->next) set_class(item->data, "active", item->data == button);
    g_list_free(chips);
    load_flights();
}

static void add_airline_chip(const char *code, const char *title, const char *line, const char *detail) {
    GtkWidget *button = add_class(gtk_button_new(), "chip");
    GtkWidget *box = box_new(GTK_ORIENTATION_VERTICAL, 2, NULL);
    pack(box, text_label(title, "strong"));
    pack(box, wrap_label(line, "small"));
    pack(box, wrap_label(detail, "small muted"));
    gtk_container_add(GTK_CONTAINER(button), box);
    g_object_set_data_full(G_OBJECT(button), "airline", g_strdup(code), g_free);
    g_signal_connect(button, "clicked", G_CALLBACK(on_airline_clicked), NULL);
    set_class(button, "active", strcmp(legs[current_leg].airline, code) == 0);
    int index = airline_chip_count++;
    gtk_widget_set_hexpand(button, TRUE);
    gtk_grid_attach(GTK_GRID(airline_chips), button, index % airline_columns, index / airline_columns, 1, 1);
}

static void airlines_done(const cc_response_t *response, gpointer data) {
    if (GPOINTER_TO_INT(data) != airline_serial || response->code != 101) return;   // lỗi đã được flights_done báo
    clear_children(airline_chips);
    gint64 total = 0, lowest = G_MAXINT64;
    bool is_filter_present = legs[current_leg].airline[0] == '\0';
    for (size_t i = 0; i < response->row_count; i++) {
        airline_offer_t offer;
        airline_offer_from_row(response, i, &offer);
        total += offer.flight_count;
        lowest = MIN(lowest, offer.lowest_price);
        if (strcmp(offer.code, legs[current_leg].airline) == 0) is_filter_present = true;
    }
    if (!is_filter_present) {      // đổi ngày mà hãng đang lọc không bay: về lại mọi hãng
        legs[current_leg].airline[0] = '\0';
        load_flights();
    }
    if (total == 0) return;
    // Tối đa 4 thẻ một hàng; nhiều hãng hơn thì chia hàng 3 thẻ để chữ không bị ép hẹp
    int chips = (int)response->row_count + 1;
    airline_columns = chips <= 4 ? chips : 3;
    airline_chip_count = 0;
    char price[48], average[48], duration[48], earliest[16];
    format_money(lowest, price, sizeof(price));
    char *line = g_strdup_printf("Từ %s", price);
    char *detail = g_strdup_printf("%lld chuyến", (long long)total);
    add_airline_chip("", "Tất cả hãng", line, detail);
    g_free(line);
    g_free(detail);
    for (size_t i = 0; i < response->row_count; i++) {
        airline_offer_t offer;
        airline_offer_from_row(response, i, &offer);
        format_money(offer.lowest_price, price, sizeof(price));
        format_money(offer.average_price, average, sizeof(average));
        format_duration(offer.shortest_minutes, duration, sizeof(duration));
        format_clock(offer.earliest_depart_at, "%H:%M", earliest, sizeof(earliest));
        line = g_strdup_printf("Từ %s, trung bình %s", price, average);
        detail = g_strdup_printf("%lld chuyến, sớm nhất %s, bay %s", (long long)offer.flight_count, earliest, duration);
        add_airline_chip(offer.code, offer.name, line, detail);
        g_free(line);
        g_free(detail);
    }
    gtk_widget_show_all(airline_chips);
}

static void load_airlines(void) {
    const leg_t *leg = &legs[current_leg];
    char date[16], passengers[8];
    format_iso_date(&leg->date, date, sizeof(date));
    snprintf(passengers, sizeof(passengers), "%d", passenger_count);
    clear_children(airline_chips);
    airline_serial++;
    request_async(airlines_done, GINT_TO_POINTER(airline_serial), "COMPARE", leg->from, leg->to, date, passengers, seat_class, NULL);
}

// ---------- Ô tìm kiếm ----------

static void on_search_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    const char *from = combo_text(from_combo);
    const char *to = combo_text(to_combo);
    if (strcmp(from, to) == 0) {
        show_toast("Điểm đi và điểm đến phải khác nhau", true);
        return;
    }
    memset(legs, 0, sizeof(legs));
    g_strlcpy(legs[OUTBOUND].from, from, sizeof(legs[OUTBOUND].from));
    g_strlcpy(legs[OUTBOUND].to, to, sizeof(legs[OUTBOUND].to));
    g_strlcpy(legs[INBOUND].from, to, sizeof(legs[INBOUND].from));
    g_strlcpy(legs[INBOUND].to, from, sizeof(legs[INBOUND].to));
    legs[OUTBOUND].date = date_picker_get(depart_picker);
    legs[INBOUND].date = date_picker_get(return_picker);
    is_round_trip = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(round_trip_radio));
    passenger_count = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(passengers_spin));
    g_strlcpy(seat_class, combo_text(class_combo), sizeof(seat_class));
    current_leg = OUTBOUND;
    load_airlines();
    load_flights();
}

static void on_day_step(GtkButton *button, gpointer data) {
    (void)button;
    leg_t *leg = &legs[current_leg];
    if (GPOINTER_TO_INT(data) > 0) g_date_add_days(&leg->date, 1);
    else g_date_subtract_days(&leg->date, 1);
    if (g_date_compare(&legs[INBOUND].date, &legs[OUTBOUND].date) < 0) legs[INBOUND].date = legs[OUTBOUND].date;
    load_airlines();
    load_flights();
}

static void on_change_outbound(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    current_leg = OUTBOUND;
    load_airlines();
    load_flights();
}

static void on_sort_changed(GtkComboBox *combo, gpointer data) {
    (void)combo; (void)data;
    if (passenger_count > 0) load_flights();
}

static void on_trip_type_toggled(GtkToggleButton *button, gpointer data) {
    (void)data;
    gtk_widget_set_sensitive(return_field, gtk_toggle_button_get_active(button));
}

static void on_depart_changed(GtkWidget *picker, gpointer data) {
    (void)data;
    GDate date = date_picker_get(picker);
    date_picker_set_min(return_picker, &date);
}

static void on_swap_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    char *from = g_strdup(combo_text(from_combo));
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(from_combo), combo_text(to_combo));
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(to_combo), from);
    g_free(from);
}

void reset_search(void) {
    airline_serial++;
    search_serial++;               // phản hồi của phiên trước không được hiện ở phiên này
    passenger_count = 0;
    gtk_widget_hide(results);
    gtk_widget_hide(results_back);
    gtk_widget_show(popular);
    gtk_widget_show(intro);
}

void reload_search(void) {
    if (passenger_count == 0) return;
    current_leg = OUTBOUND;
    load_airlines();
    load_flights();
}

void set_search_passengers(int count) {
    if (passenger_count == 0 || passenger_count == count) return;
    passenger_count = count;
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(passengers_spin), count);
    load_airlines();
    load_flights();
}

// Đang chọn chiều về thì lùi về chiều đi; đang chọn chiều đi thì về trang chủ, ô tìm kiếm giữ nguyên
static void on_results_back(GtkButton *button, gpointer data) {
    if (current_leg == INBOUND) on_change_outbound(button, data);
    else reset_search();
}

static GtkWidget *build_search_card(void) {
    GtkWidget *card = box_new(GTK_ORIENTATION_VERTICAL, 16, "search-card");

    GtkWidget *trip = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "segmented");
    gtk_widget_set_halign(trip, GTK_ALIGN_START);
    one_way_radio = gtk_radio_button_new_with_label(NULL, "Một chiều");
    round_trip_radio = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(one_way_radio), "Khứ hồi");
    gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(one_way_radio), FALSE);   // vẽ thành thẻ bấm, không có chấm tròn
    gtk_toggle_button_set_mode(GTK_TOGGLE_BUTTON(round_trip_radio), FALSE);
    g_signal_connect(round_trip_radio, "toggled", G_CALLBACK(on_trip_type_toggled), NULL);
    pack(trip, one_way_radio);
    pack(trip, round_trip_radio);
    pack(card, trip);

    from_combo = airport_combo_new("HAN");
    to_combo = airport_combo_new("SGN");
    GtkWidget *swap = gtk_button_new();
    gtk_container_add(GTK_CONTAINER(swap), svg_icon("arrows-left-right", 18, "#2563eb"));
    add_class(swap, "round");
    gtk_widget_set_valign(swap, GTK_ALIGN_END);
    gtk_widget_set_tooltip_text(swap, "Đổi điểm đi và điểm đến");
    g_signal_connect(swap, "clicked", G_CALLBACK(on_swap_clicked), NULL);
    return_picker = date_picker_new(NULL, NULL);
    depart_picker = date_picker_new(on_depart_changed, NULL);
    GDate next = date_picker_get(depart_picker);
    date_picker_set_min(return_picker, &next);
    g_date_add_days(&next, 2);
    date_picker_set(return_picker, &next);
    return_field = field("Ngày về", return_picker);
    gtk_widget_set_sensitive(return_field, FALSE);
    passengers_spin = gtk_spin_button_new_with_range(1, 9, 1);
    class_combo = class_combo_new();

    GtkWidget *place_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    GtkWidget *places = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack_fill(places, field("Điểm đi", from_combo));
    pack(places, swap);
    pack_fill(places, field("Điểm đến", to_combo));
    GtkWidget *dates = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack_fill(dates, field("Ngày đi", depart_picker));
    pack_fill(dates, return_field);
    pack_fill(place_row, places);
    pack_fill(place_row, dates);
    stack_when_narrow(place_row, false);
    pack(card, place_row);

    GtkWidget *people_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack(people_row, field("Số khách", passengers_spin));
    pack(people_row, field("Hạng ghế", class_combo));
    GtkWidget *search = action_button("Tìm chuyến bay", "primary", G_CALLBACK(on_search_clicked), NULL);
    gtk_widget_set_valign(search, GTK_ALIGN_END);
    add_class(search, "large");
    gtk_box_pack_end(GTK_BOX(people_row), search, FALSE, FALSE, 0);
    pack(card, people_row);
    return card;
}

// Bấm một điểm đến là tìm luôn, theo ngày và số khách đang chọn trong ô tìm kiếm
static void on_destination_clicked(GtkWidget *button, gpointer data) {
    (void)button;
    const char *code = data;
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(to_combo), code);
    if (strcmp(combo_text(from_combo), code) == 0) {
        gtk_combo_box_set_active_id(GTK_COMBO_BOX(from_combo), strcmp(code, "HAN") == 0 ? "SGN" : "HAN");
    }
    on_search_clicked(NULL, NULL);
}

static GtkWidget *build_popular(void) {
    static const struct { const char *code, *css_class, *hint; } PLACES[] = {
        { "DAD", "dad", "Cầu Vàng, Bà Nà" }, { "PQC", "pqc", "Hoàng hôn trên biển" },
        { "SGN", "sgn", "Thành phố về đêm" }, { "HAN", "han", "Nhà hát Lớn" },
        { "CXR", "cxr", "Thành phố bên bờ biển" }, { "DLI", "dli", "Hồ Xuân Hương" },
        { "HUI", "hui", "Đại Nội" }, { "UIH", "uih", "Bãi biển Kỳ Co" },
    };
    popular = box_new(GTK_ORIENTATION_VERTICAL, 4, "padded");
    pack(popular, text_label("Điểm đến phổ biến", "h1"));
    pack(popular, text_label("Chọn một thành phố để xem chuyến bay theo ngày đang chọn", "muted"));
    GtkWidget *row = NULL;         // bốn ảnh một hàng
    GtkWidget *pair = NULL;        // hai ảnh một nhóm: cửa sổ hẹp thì thành hai hàng, mỗi hàng hai ảnh
    for (size_t i = 0; i < G_N_ELEMENTS(PLACES); i++) {
        if (i % 4 == 0) {
            row = box_new(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
            gtk_box_set_homogeneous(GTK_BOX(row), TRUE);     // các cột thẳng nhau giữa hai hàng
            gtk_widget_set_margin_top(row, 12);
            stack_when_narrow(row, false);
            pack(popular, row);
        }
        GtkWidget *button = add_class(add_class(gtk_button_new(), "destination"), PLACES[i].css_class);
        gtk_widget_set_size_request(button, -1, 230);
        GtkWidget *texts = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
        gtk_widget_set_valign(texts, GTK_ALIGN_END);
        pack(texts, text_label(city_name(PLACES[i].code), "place"));
        pack(texts, text_label(PLACES[i].hint, "hint"));
        gtk_container_add(GTK_CONTAINER(button), texts);
        g_signal_connect(button, "clicked", G_CALLBACK(on_destination_clicked), (gpointer)PLACES[i].code);
        if (i % 2 == 0) {
            pair = box_new(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
            gtk_box_set_homogeneous(GTK_BOX(pair), TRUE);
            pack_fill(row, pair);
        }
        pack_fill(pair, button);
    }
    return popular;
}

static GtkWidget *build_results(void) {
    results = box_new(GTK_ORIENTATION_VERTICAL, 12, NULL);
    add_class(results, "padded");

    chosen_strip = box_new(GTK_ORIENTATION_HORIZONTAL, 12, "strip");
    chosen_label = text_label("", NULL);
    pack_fill(chosen_strip, chosen_label);
    pack(chosen_strip, action_button("Đổi chuyến đi", "link", G_CALLBACK(on_change_outbound), NULL));
    pack(results, chosen_strip);

    GtkWidget *head = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    GtkWidget *titles = box_new(GTK_ORIENTATION_VERTICAL, 2, NULL);
    results_title = text_label("", "h2");
    results_day = text_label("", "muted");
    pack(titles, results_title);
    pack(titles, results_day);
    pack_fill(head, titles);
    GtkWidget *tools = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    pack(head, tools);
    stack_when_narrow(head, false);
    previous_day_button = action_button("‹ Ngày trước", "plain", G_CALLBACK(on_day_step), GINT_TO_POINTER(-1));
    pack(tools, previous_day_button);
    pack(tools, action_button("Ngày sau ›", "plain", G_CALLBACK(on_day_step), GINT_TO_POINTER(1)));
    sort_combo = combo_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sort_combo), "PRICE", "Giá thấp nhất");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sort_combo), "DURATION", "Bay ngắn nhất");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(sort_combo), "DEPART", "Giờ đi sớm nhất");
    gtk_combo_box_set_active(GTK_COMBO_BOX(sort_combo), 0);
    gtk_widget_set_valign(sort_combo, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(sort_combo, "Sắp xếp kết quả");
    g_signal_connect(sort_combo, "changed", G_CALLBACK(on_sort_changed), NULL);
    pack(tools, sort_combo);
    pack(results, head);

    airline_chips = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(airline_chips), 10);
    gtk_grid_set_column_spacing(GTK_GRID(airline_chips), 10);
    gtk_grid_set_column_homogeneous(GTK_GRID(airline_chips), TRUE);
    pack(results, airline_chips);
    flight_list = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    pack(results, flight_list);
    gtk_widget_show_all(results);
    gtk_widget_set_no_show_all(results, TRUE);   // chỉ hiện sau lần tìm đầu tiên
    gtk_widget_hide(results);
    return results;
}

GtkWidget *build_search_page(void) {
    GtkWidget *page = box_new(GTK_ORIENTATION_VERTICAL, 0, "page");
    GtkWidget *hero = box_new(GTK_ORIENTATION_VERTICAL, 6, "hero");
    GtkWidget *title = add_class(gtk_label_new("Bạn muốn bay đến đâu?"), "headline");
    results_back = back_button("Quay lại", "hero-btn", G_CALLBACK(on_results_back));
    gtk_widget_set_margin_bottom(results_back, 8);
    gtk_widget_show_all(results_back);
    gtk_widget_set_no_show_all(results_back, TRUE);   // trang chủ không có nút quay lại
    gtk_widget_hide(results_back);
    pack(hero, results_back);
    intro = box_new(GTK_ORIENTATION_VERTICAL, 6, NULL);
    gtk_widget_set_margin_top(intro, 12);
    pack(intro, title);
    GtkWidget *hint = add_class(gtk_label_new("So sánh chuyến bay nội địa của 5 hãng hàng không Việt Nam"), "tagline");
    gtk_widget_set_margin_bottom(hint, 22);
    pack(intro, hint);
    pack(hero, intro);
    pack(hero, clamp_new(build_search_card(), 1140));
    pack(page, hero);
    pack(page, clamp_new(build_popular(), 1188));
    pack(page, clamp_new(build_results(), 1188));
    return scrolled(page);
}
