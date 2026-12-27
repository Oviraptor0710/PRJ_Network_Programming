#include <string.h>
#include "app.h"

// Thẻ chuyến bay và các mảnh ghép của nó, dùng ở trang tìm chuyến, đổi vé, thanh toán và quản trị.

// ---------- Chuyến bay ----------

bool flight_from_row(const cc_response_t *response, size_t row, flight_t *flight) {
    memset(flight, 0, sizeof(*flight));
    g_strlcpy(flight->id, cc_row_field(response, row, 1), sizeof(flight->id));
    g_strlcpy(flight->airline_code, cc_row_field(response, row, 2), sizeof(flight->airline_code));
    g_strlcpy(flight->airline_name, cc_row_field(response, row, 3), sizeof(flight->airline_name));
    g_strlcpy(flight->number, cc_row_field(response, row, 4), sizeof(flight->number));
    g_strlcpy(flight->from, cc_row_field(response, row, 5), sizeof(flight->from));
    g_strlcpy(flight->to, cc_row_field(response, row, 6), sizeof(flight->to));
    flight->depart_at = g_ascii_strtoll(cc_row_field(response, row, 7), NULL, 10);
    flight->arrive_at = g_ascii_strtoll(cc_row_field(response, row, 8), NULL, 10);
    flight->minutes = (int)g_ascii_strtoll(cc_row_field(response, row, 9), NULL, 10);
    flight->price = g_ascii_strtoll(cc_row_field(response, row, 11), NULL, 10);
    flight->free_seats = (int)g_ascii_strtoll(cc_row_field(response, row, 12), NULL, 10);
    g_strlcpy(flight->status, cc_row_field(response, row, 13), sizeof(flight->status));
    return flight->id[0] != '\0' && flight->depart_at > 0;
}

GtkWidget *airline_badge(const char *airline_code) {
    char *lower = g_ascii_strdown(airline_code, -1);
    char *svg_path = g_strdup_printf("/vn/edu/flightbooking/airlines/%s.svg", lower);
    char *png_path = g_strdup_printf("/vn/edu/flightbooking/airlines/%s.png", lower);
    // Nạp ở độ phân giải 2x (208x52) rồi hiển thị ở 104x26 (scale=2) để logo cực nét trên HiDPI
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_resource_at_scale(svg_path, 208, 52, TRUE, NULL);
    if (pixbuf == NULL) pixbuf = gdk_pixbuf_new_from_resource_at_scale(png_path, 208, 52, TRUE, NULL);
    g_free(svg_path);
    g_free(png_path);
    if (pixbuf != NULL) {
        GtkWidget *box = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "airline-logo");
        gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
        cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf(pixbuf, 2, NULL);
        GtkWidget *image = gtk_image_new_from_surface(surface);
        cairo_surface_destroy(surface);
        gtk_widget_set_halign(image, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(image, GTK_ALIGN_CENTER);
        pack_fill(box, image);
        g_object_unref(pixbuf);
        g_free(lower);
        return box;
    }
    GtkWidget *badge = add_class(gtk_label_new(airline_code), "airline");
    add_class(badge, lower);
    g_free(lower);
    gtk_widget_set_valign(badge, GTK_ALIGN_CENTER);
    return badge;
}

void set_city_cover_class(GtkWidget *widget, const char *airport_code) {
    static const char *const CITIES[] = { "HAN", "DAD", "SGN", "PQC", "CXR", "DLI", "HUI", "HPH", "VCA", "VII" };
    static const char *const CLASSES[] = { "han", "dad", "sgn", "pqc", "cxr", "dli", "hui", "hph", "vca", "vii" };
    for (size_t i = 0; i < G_N_ELEMENTS(CITIES); i++) {
        set_class(widget, CLASSES[i], strcmp(CITIES[i], airport_code) == 0);
    }
}

const flight_t *button_flight(GtkWidget *button) {
    return g_object_get_data(G_OBJECT(button), "flight");
}

GtkWidget *flight_button(const flight_t *flight, const char *text, GCallback callback, gpointer data) {
    GtkWidget *button = action_button(text, "primary", callback, data);
    flight_t *copy = g_new(flight_t, 1);
    *copy = *flight;
    g_object_set_data_full(G_OBJECT(button), "flight", copy, g_free);
    return button;
}

GtkWidget *flight_path(const char *above, const char *below, const char *below_class) {
    GtkWidget *box = box_new(GTK_ORIENTATION_VERTICAL, 4, NULL);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    if (above != NULL) pack(box, add_class(gtk_label_new(above), "small muted"));
    GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 5, NULL);
    for (int side = 0; side < 2; side++) {
        GtkWidget *dot = box_new(GTK_ORIENTATION_HORIZONTAL, 0, side == 0 ? "dot" : "dot end");
        GtkWidget *line = box_new(GTK_ORIENTATION_HORIZONTAL, 0, side == 0 ? "flight-line" : "flight-line end");
        gtk_widget_set_valign(dot, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(line, GTK_ALIGN_CENTER);
        gtk_widget_set_size_request(line, 54, 2);
        if (side == 0) {
            pack(row, dot);
            pack_fill(row, line);
            pack(row, add_class(svg_icon("airplane-tilt-fill", 18, "#2563eb"), "plane"));
        }
        else {
            pack_fill(row, line);
            pack(row, dot);
        }
    }
    pack(box, row);
    if (below != NULL) pack(box, add_class(gtk_label_new(below), below_class));
    return box;
}

static GtkWidget *time_column(gint64 unix_time, const char *airport) {
    char clock_text[16];
    format_clock(unix_time, "%H:%M", clock_text, sizeof(clock_text));
    GtkWidget *box = box_new(GTK_ORIENTATION_VERTICAL, 2, NULL);
    pack(box, add_class(gtk_label_new(clock_text), "clock"));
    char *place = g_strdup_printf("%s (%s)", city_name(airport), airport);
    pack(box, add_class(gtk_label_new(place), "small muted"));
    g_free(place);
    return box;
}

GtkWidget *flight_card(const flight_t *flight, const char *button_text, GCallback callback, gpointer data) {
    GtkWidget *card = box_new(GTK_ORIENTATION_HORIZONTAL, 18, "card");

    GtkWidget *airline = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack(airline, airline_badge(flight->airline_code));
    GtkWidget *names = box_new(GTK_ORIENTATION_VERTICAL, 2, NULL);
    gtk_widget_set_valign(names, GTK_ALIGN_CENTER);
    pack(names, text_label(flight->airline_name, "strong"));
    pack(names, text_label(flight->number, "small muted"));
    if (strcmp(flight->status, "DELAYED") == 0) pack(names, text_label("Đã dời giờ", "pill wait"));
    pack(airline, names);
    gtk_widget_set_size_request(airline, 210, -1);
    pack(card, airline);
    stack_when_narrow(card, false);

    // Giờ đi ─ thời gian bay ─ giờ đến
    GtkWidget *route = box_new(GTK_ORIENTATION_HORIZONTAL, 14, NULL);
    gtk_widget_set_halign(route, GTK_ALIGN_CENTER);
    pack(route, time_column(flight->depart_at, flight->from));
    char duration[48];
    format_duration(flight->minutes, duration, sizeof(duration));
    pack(route, flight_path(duration, "Bay thẳng", "direct"));
    pack(route, time_column(flight->arrive_at, flight->to));
    pack_fill(card, route);

    GtkWidget *price_box = box_new(GTK_ORIENTATION_VERTICAL, 2, NULL);
    gtk_widget_set_valign(price_box, GTK_ALIGN_CENTER);
    char price[48];
    format_money(flight->price, price, sizeof(price));
    GtkWidget *price_label = text_label(price, "price");
    gtk_label_set_xalign(GTK_LABEL(price_label), 1);
    pack(price_box, price_label);
    char *seats = g_strdup_printf("mỗi khách · còn %d ghế", flight->free_seats);
    GtkWidget *seats_label = text_label(seats, flight->free_seats <= 5 ? "small error-text" : "small muted");
    gtk_label_set_xalign(GTK_LABEL(seats_label), 1);
    pack(price_box, seats_label);
    g_free(seats);
    GtkWidget *buy = box_new(GTK_ORIENTATION_HORIZONTAL, 18, NULL);
    gtk_widget_set_halign(buy, GTK_ALIGN_END);
    pack(buy, price_box);
    pack(buy, flight_button(flight, button_text, callback, data));
    pack(card, buy);
    return card;
}
