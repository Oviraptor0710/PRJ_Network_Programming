#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "app.h"

#define TOAST_SECONDS 6

// ---------- Báo cho người dùng ----------

static GtkWidget *toast_revealer, *toast_box, *toast_label;
static guint toast_timer;

void show_message(GtkMessageType type, const char *text) {
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(app.window), GTK_DIALOG_MODAL, type, GTK_BUTTONS_OK, "%s", text);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

static gboolean hide_toast(gpointer unused) {
    (void)unused;
    gtk_revealer_set_reveal_child(GTK_REVEALER(toast_revealer), FALSE);
    toast_timer = 0;
    return G_SOURCE_REMOVE;
}

static void on_toast_closed(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    if (toast_timer != 0) g_source_remove(toast_timer);
    hide_toast(NULL);
}

void show_toast(const char *text, bool is_error) {
    gtk_label_set_text(GTK_LABEL(toast_label), text);
    set_class(toast_box, "error", is_error);
    gtk_revealer_set_reveal_child(GTK_REVEALER(toast_revealer), TRUE);
    if (toast_timer != 0) g_source_remove(toast_timer);
    toast_timer = g_timeout_add_seconds(TOAST_SECONDS, hide_toast, NULL);
}

GtkWidget *build_toast(void) {
    toast_revealer = gtk_revealer_new();
    gtk_widget_set_halign(toast_revealer, GTK_ALIGN_END);   // góc phải, không che tiêu đề trang
    gtk_widget_set_valign(toast_revealer, GTK_ALIGN_START);
    toast_box = box_new(GTK_ORIENTATION_HORIZONTAL, 14, "toast");
    toast_label = wrap_label("", NULL);
    gtk_label_set_max_width_chars(GTK_LABEL(toast_label), 80);
    pack(toast_box, toast_label);
    GtkWidget *close = gtk_button_new();
    gtk_container_add(GTK_CONTAINER(close), svg_icon("x", 16, "#ffffff"));
    gtk_widget_set_tooltip_text(close, "Đóng");
    g_signal_connect(close, "clicked", G_CALLBACK(on_toast_closed), NULL);
    pack(toast_box, close);
    gtk_container_add(GTK_CONTAINER(toast_revealer), toast_box);
    return toast_revealer;
}

bool confirm(const char *text, const char *accept_label) {
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(app.window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                               GTK_BUTTONS_NONE, "%s", text);
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "Quay lại", GTK_RESPONSE_CANCEL, accept_label, GTK_RESPONSE_ACCEPT, NULL);
    gtk_widget_set_size_request(dialog, 440, -1);   // đủ rộng để mỗi dòng số tiền không bị ngắt
    int answer = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    return answer == GTK_RESPONSE_ACCEPT;
}

// ---------- Widget nhỏ ----------

const char *entry_text(GtkWidget *entry) {
    return gtk_entry_get_text(GTK_ENTRY(entry));
}

// WSL không tự bật ibus như máy Ubuntu có màn hình desktop, và UniKey của Windows không tác động được vào cửa sổ Linux.
// ibus đang chạy sẵn thì giữ nguyên bộ gõ người dùng đã chọn. Chạy nền vì ibus-daemon cần một lúc mới sẵn sàng.
void start_vietnamese_input(void) {
    static const char SCRIPT[] =
        "command -v ibus-daemon && [ \"$(ibus address)\" = '(null)' ] || exit 0\n"
        "ibus-daemon --daemonize --panel disable\n"
        "for attempt in 1 2 3 4 5 6 7 8 9 10; do ibus engine Unikey && exit 0; sleep 0.5; done";
    char *argv[] = { "sh", "-c", (char *)SCRIPT, NULL };
    g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
}

GtkWidget *vietnamese_entry_new(void) {
    GtkWidget *entry = gtk_entry_new();
    g_object_set(entry, "im-module", "ibus", NULL);
    gtk_widget_set_tooltip_text(entry, "Gõ dấu kiểu Telex. Nếu đang bật UniKey trên Windows thì chuyển nó sang chế độ E.");
    return entry;
}

// Cửa sổ chứa danh sách phải trong suốt thì bốn góc bo mới không lộ nền vuông
static void on_combo_realized(GtkWidget *combo, gpointer data) {
    (void)data;
    AtkObject *list = gtk_combo_box_get_popup_accessible(GTK_COMBO_BOX(combo));
    if (!GTK_IS_ACCESSIBLE(list)) return;
    GtkWidget *popup = gtk_widget_get_toplevel(gtk_accessible_get_widget(GTK_ACCESSIBLE(list)));
    GdkVisual *visual = gdk_screen_get_rgba_visual(gtk_widget_get_screen(combo));
    if (visual == NULL || !GTK_IS_WINDOW(popup)) return;
    if (gtk_widget_get_realized(popup)) gtk_widget_unrealize(popup);
    gtk_widget_set_visual(popup, visual);
    add_class(popup, "combo-list");
}

GtkWidget *combo_new(void) {
    GtkWidget *combo = gtk_combo_box_text_new();
    g_signal_connect(combo, "realize", G_CALLBACK(on_combo_realized), NULL);
    return combo;
}

const char *combo_text(GtkWidget *combo) {
    return gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo));
}

GtkWidget *add_class(GtkWidget *widget, const char *css_class) {
    if (css_class == NULL) return widget;
    char **names = g_strsplit(css_class, " ", -1);
    for (int i = 0; names[i] != NULL; i++) gtk_style_context_add_class(gtk_widget_get_style_context(widget), names[i]);
    g_strfreev(names);
    return widget;
}

void set_class(GtkWidget *widget, const char *css_class, bool is_on) {
    GtkStyleContext *context = gtk_widget_get_style_context(widget);
    if (is_on) gtk_style_context_add_class(context, css_class);
    else gtk_style_context_remove_class(context, css_class);
}

GtkWidget *text_label(const char *text, const char *css_class) {
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    return add_class(label, css_class);
}

GtkWidget *wrap_label(const char *text, const char *css_class) {
    GtkWidget *label = text_label(text, css_class);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    return label;
}

GdkPixbuf *icon_pixbuf(const char *name, int size, const char *hex_color) {
    char *path = g_strdup_printf("/vn/edu/flightbooking/icons/%s.svg", name);
    GBytes *bytes = g_resources_lookup_data(path, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
    g_free(path);
    if (bytes == NULL) return NULL;
    gsize raw_len = 0;
    const char *raw = g_bytes_get_data(bytes, &raw_len);
    const char *color = hex_color != NULL ? hex_color : "#334155";
    const char *token = strstr(raw, "currentColor");
    GString *svg = g_string_sized_new(raw_len + 16);
    if (token != NULL) {
        g_string_append_len(svg, raw, (gssize)(token - raw));
        g_string_append(svg, color);
        g_string_append(svg, token + strlen("currentColor"));
    }
    else {
        g_string_append_len(svg, raw, (gssize)raw_len);
    }
    g_bytes_unref(bytes);

    GdkPixbufLoader *loader = gdk_pixbuf_loader_new_with_mime_type("image/svg+xml", NULL);
    if (loader == NULL) {
        g_string_free(svg, TRUE);
        return NULL;
    }
    gdk_pixbuf_loader_set_size(loader, size, size);
    gdk_pixbuf_loader_write(loader, (const guchar *)svg->str, svg->len, NULL);
    gdk_pixbuf_loader_close(loader, NULL);
    GdkPixbuf *pixbuf = gdk_pixbuf_loader_get_pixbuf(loader);
    if (pixbuf != NULL) g_object_ref(pixbuf);
    g_object_unref(loader);
    g_string_free(svg, TRUE);
    return pixbuf;
}

GtkWidget *svg_icon(const char *name, int size, const char *hex_color) {
    // Vẽ ở độ phân giải 2x rồi gắn scale=2 để sắc nét trên màn hình HiDPI (Windows/WSLg)
    GdkPixbuf *pixbuf = icon_pixbuf(name, size * 2, hex_color);
    if (pixbuf == NULL) return gtk_image_new();
    cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf(pixbuf, 2, NULL);
    GtkWidget *image = gtk_image_new_from_surface(surface);
    cairo_surface_destroy(surface);
    g_object_unref(pixbuf);
    return image;
}

void svg_icon_set(GtkImage *image, const char *name, int size, const char *hex_color) {
    GdkPixbuf *pixbuf = icon_pixbuf(name, size * 2, hex_color);
    if (pixbuf != NULL) {
        cairo_surface_t *surface = gdk_cairo_surface_create_from_pixbuf(pixbuf, 2, NULL);
        gtk_image_set_from_surface(image, surface);
        cairo_surface_destroy(surface);
        g_object_unref(pixbuf);
    }
}

GtkWidget *icon_label(const char *icon_name, const char *text) {
    GtkWidget *box = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    pack(box, svg_icon(icon_name, 18, "#64748b"));
    pack(box, text_label(text, NULL));
    return box;
}

GtkWidget *back_button(const char *text, const char *css_class, GCallback back) {
    GtkWidget *button = add_class(gtk_button_new(), css_class);
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    GtkWidget *inside = box_new(GTK_ORIENTATION_HORIZONTAL, 6, NULL);
    const char *color = css_class != NULL && strstr(css_class, "hero") != NULL ? "#ffffff" : "#334155";
    pack(inside, svg_icon("arrow-left", 16, color));
    pack(inside, text_label(text, NULL));
    gtk_container_add(GTK_CONTAINER(button), inside);
    g_signal_connect(button, "clicked", back, NULL);
    return button;
}

GtkWidget *page_head(const char *title, const char *back_text, GCallback back) {
    GtkWidget *head = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack(head, back_button(back_text, "back-btn", back));
    pack(head, text_label(title, "h2"));
    return head;
}

GtkWidget *page_hero(const char *title, const char *subtitle, int max_width, GCallback back,
                     GtkWidget *right_action, GtkWidget **subtitle_out) {
    GtkWidget *hero = box_new(GTK_ORIENTATION_VERTICAL, 0, "page-hero");
    GtkWidget *inner = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    GtkWidget *top_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack(top_row, back_button("Quay lại", "hero-btn", back));
    if (right_action != NULL) gtk_box_pack_end(GTK_BOX(top_row), right_action, FALSE, FALSE, 0);
    pack(inner, top_row);
    GtkWidget *titles = box_new(GTK_ORIENTATION_VERTICAL, 4, NULL);
    pack(titles, text_label(title, "page-hero-title"));
    GtkWidget *sub = text_label(subtitle, "page-hero-sub");
    if (subtitle_out != NULL) *subtitle_out = sub;
    pack(titles, sub);
    pack(inner, titles);
    pack(hero, clamp_new(inner, max_width));
    return hero;
}

GtkWidget *action_button(const char *text, const char *css_class, GCallback callback, gpointer data) {
    GtkWidget *button = add_class(gtk_button_new_with_label(text), css_class);
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    g_signal_connect(button, "clicked", callback, data);
    return button;
}

GtkWidget *box_new(GtkOrientation orientation, int spacing, const char *css_class) {
    return add_class(gtk_box_new(orientation, spacing), css_class);
}

void pack(GtkWidget *box, GtkWidget *child) {
    gtk_box_pack_start(GTK_BOX(box), child, FALSE, FALSE, 0);
}

void pack_fill(GtkWidget *box, GtkWidget *child) {
    gtk_box_pack_start(GTK_BOX(box), child, TRUE, TRUE, 0);
}

GtkWidget *field(const char *label, GtkWidget *widget) {
    GtkWidget *box = box_new(GTK_ORIENTATION_VERTICAL, 4, NULL);
    GtkWidget *caption = text_label(label, "caption");
    gtk_label_set_mnemonic_widget(GTK_LABEL(caption), widget);
    pack(box, caption);
    pack(box, widget);
    return box;
}

void clear_children(GtkWidget *container) {
    GList *children = gtk_container_get_children(GTK_CONTAINER(container));
    for (GList *item = children; item != NULL; item = item->next) gtk_widget_destroy(item->data);
    g_list_free(children);
}

GtkWidget *scrolled(GtkWidget *child) {
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroll), add_class(child, "page"));   // nền phủ hết phần cuộn được
    return scroll;
}

// Khung một con: rộng tối đa max_width và nằm giữa, để cửa sổ phóng to không kéo giãn nội dung
typedef struct {
    GtkBin parent;
    int max_width;
} clamp_t;

typedef struct {
    GtkBinClass parent_class;
} clamp_tClass;                    // tên do G_DEFINE_TYPE quy định

static GType clamp_get_type(void);
G_DEFINE_TYPE(clamp_t, clamp, GTK_TYPE_BIN)

static void clamp_size_allocate(GtkWidget *widget, GtkAllocation *allocation) {
    gtk_widget_set_allocation(widget, allocation);
    GtkWidget *child = gtk_bin_get_child(GTK_BIN(widget));
    if (child == NULL || !gtk_widget_get_visible(child)) return;
    GtkAllocation inside = *allocation;
    inside.width = MIN(allocation->width, ((clamp_t *)widget)->max_width);
    inside.x += (allocation->width - inside.width) / 2;
    gtk_widget_size_allocate(child, &inside);
}

static void clamp_height_for_width(GtkWidget *widget, int width, int *minimum, int *natural) {
    // Chữ xuống dòng theo bề rộng thật của con, không theo bề rộng của khung
    GTK_WIDGET_CLASS(clamp_parent_class)->get_preferred_height_for_width(widget, MIN(width, ((clamp_t *)widget)->max_width),
                                                                         minimum, natural);
}

static gboolean clamp_draw(GtkWidget *widget, cairo_t *cairo) {
    // GtkBin không tự vẽ nền; thiếu bước này thì hai bên nội dung bị đen
    gtk_render_background(gtk_widget_get_style_context(widget), cairo, 0, 0, gtk_widget_get_allocated_width(widget),
                          gtk_widget_get_allocated_height(widget));
    return GTK_WIDGET_CLASS(clamp_parent_class)->draw(widget, cairo);
}

static void clamp_class_init(clamp_tClass *class) {
    GTK_WIDGET_CLASS(class)->draw = clamp_draw;
    GTK_WIDGET_CLASS(class)->size_allocate = clamp_size_allocate;
    GTK_WIDGET_CLASS(class)->get_preferred_height_for_width = clamp_height_for_width;
}

static void clamp_init(clamp_t *clamp) {
    clamp->max_width = G_MAXINT;
}

GtkWidget *clamp_new(GtkWidget *child, int max_width) {
    clamp_t *clamp = g_object_new(clamp_get_type(), NULL);
    clamp->max_width = max_width;
    gtk_container_add(GTK_CONTAINER(clamp), child);
    return GTK_WIDGET(clamp);
}

// ---------- Bố cục theo bề rộng cửa sổ ----------

static GList *stacked_boxes, *evenly_boxes, *hidden_widgets;
static bool is_window_narrow;

static void forget_widget(GtkWidget *widget, gpointer data) {
    GList **list = data;
    *list = g_list_remove(*list, widget);
}

static void apply_stacked(GtkWidget *box) {
    gtk_orientable_set_orientation(GTK_ORIENTABLE(box), is_window_narrow ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
}

void stack_when_narrow(GtkWidget *box, bool share_evenly) {
    GList **list = share_evenly ? &evenly_boxes : &stacked_boxes;
    *list = g_list_prepend(*list, box);
    g_signal_connect(box, "destroy", G_CALLBACK(forget_widget), list);   // thẻ chuyến bay bị xóa mỗi lần tìm lại
    apply_stacked(box);
    if (share_evenly) gtk_box_set_homogeneous(GTK_BOX(box), is_window_narrow);
}

void hide_when_narrow(GtkWidget *widget) {
    hidden_widgets = g_list_prepend(hidden_widgets, widget);
    g_signal_connect(widget, "destroy", G_CALLBACK(forget_widget), &hidden_widgets);
}

void set_narrow(bool is_narrow) {
    if (is_narrow == is_window_narrow) return;
    is_window_narrow = is_narrow;
    for (GList *item = stacked_boxes; item != NULL; item = item->next) apply_stacked(item->data);
    for (GList *item = evenly_boxes; item != NULL; item = item->next) {
        apply_stacked(item->data);
        gtk_box_set_homogeneous(GTK_BOX(item->data), is_narrow);
    }
    for (GList *item = hidden_widgets; item != NULL; item = item->next) gtk_widget_set_visible(item->data, !is_narrow);
}

GtkWidget *stepper_new(int current) {
    static const char *const STEPS[] = { "Chọn chuyến bay", "Hành khách và ghế", "Thanh toán" };
    GtkWidget *box = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    for (int i = 0; i < (int)G_N_ELEMENTS(STEPS); i++) {
        int step = i + 1;
        if (i > 0) {
            GtkWidget *line = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "step-line");
            gtk_widget_set_valign(line, GTK_ALIGN_CENTER);
            pack(box, line);
        }
        char number[8];
        snprintf(number, sizeof(number), "%d", step);
        GtkWidget *circle = add_class(gtk_label_new(step < current ? "✓" : number), "step-number");
        if (step <= current) add_class(circle, step < current ? "passed" : "active");
        pack(box, circle);
        GtkWidget *name = text_label(STEPS[i], step == current ? "strong" : "muted");
        if (step != current) hide_when_narrow(name);
        pack(box, name);
    }
    return box;
}

GtkWidget *empty_state(const char *icon_name, const char *title, const char *hint) {
    GtkWidget *box = box_new(GTK_ORIENTATION_VERTICAL, 8, "card");
    GtkWidget *image = svg_icon(icon_name, 48, "#64748b");
    gtk_widget_set_margin_top(image, 24);
    pack(box, image);
    pack(box, add_class(gtk_label_new(title), "h2"));
    GtkWidget *text = add_class(gtk_label_new(hint), "muted");
    gtk_label_set_line_wrap(GTK_LABEL(text), TRUE);
    gtk_label_set_justify(GTK_LABEL(text), GTK_JUSTIFY_CENTER);
    gtk_widget_set_margin_bottom(text, 24);
    pack(box, text);
    return box;
}

// ---------- Danh mục ----------

// Giao thức chưa có lệnh lấy danh mục sân bay; bảng này khớp với airports trong db/seed.sql, thêm sân bay thì sửa cả hai nơi
static const struct { const char *code, *city; } AIRPORTS[] = {
    { "HAN", "Hà Nội" }, { "SGN", "TP. Hồ Chí Minh" }, { "DAD", "Đà Nẵng" }, { "CXR", "Nha Trang" }, { "PQC", "Phú Quốc" },
    { "HPH", "Hải Phòng" }, { "VII", "Vinh" }, { "HUI", "Huế" }, { "DLI", "Đà Lạt" }, { "VCA", "Cần Thơ" },
};

const char *city_name(const char *airport_code) {
    for (size_t i = 0; i < G_N_ELEMENTS(AIRPORTS); i++) {
        if (strcmp(AIRPORTS[i].code, airport_code) == 0) return AIRPORTS[i].city;
    }
    return airport_code;
}

GtkWidget *airport_combo_new(const char *active_code) {
    GtkWidget *combo = combo_new();
    for (size_t i = 0; i < G_N_ELEMENTS(AIRPORTS); i++) {
        char *text = g_strdup_printf("%s (%s)", AIRPORTS[i].city, AIRPORTS[i].code);
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), AIRPORTS[i].code, text);
        g_free(text);
    }
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), active_code);
    return combo;
}

const char *seat_class_name(const char *seat_class) {
    return strcmp(seat_class, "BUSINESS") == 0 ? "Thương gia" : "Phổ thông";
}

GtkWidget *class_combo_new(void) {
    GtkWidget *combo = combo_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), "ECONOMY", "Phổ thông");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), "BUSINESS", "Thương gia");
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
    return combo;
}

// ---------- Giờ và tiền ----------

void format_money(gint64 amount, char *out, size_t out_size) {
    char text[32];
    snprintf(text, sizeof(text), "%lld", (long long)amount);
    cc_format_money(text, out, out_size);
}

void format_clock(gint64 unix_time, const char *format, char *out, size_t out_size) {
    // Cộng độ lệch rồi đọc như UTC: đúng giờ Việt Nam dù máy đặt múi giờ nào
    GDateTime *time_value = g_date_time_new_from_unix_utc(unix_time + VIETNAM_UTC_OFFSET_SECONDS);
    char *text = time_value == NULL ? NULL : g_date_time_format(time_value, format);
    snprintf(out, out_size, "%s", text == NULL ? "" : text);
    g_free(text);
    if (time_value != NULL) g_date_time_unref(time_value);
}

void format_day(gint64 unix_time, char *out, size_t out_size) {
    static const char *const WEEKDAYS[] = { "", "T2", "T3", "T4", "T5", "T6", "T7", "CN" };
    GDate date = vietnam_date(unix_time);
    snprintf(out, out_size, "%s, %02d/%02d/%04d", WEEKDAYS[g_date_get_weekday(&date)], g_date_get_day(&date),
             g_date_get_month(&date), g_date_get_year(&date));
}

void format_duration(int minutes, char *out, size_t out_size) {
    if (minutes % 60 == 0) snprintf(out, out_size, "%d giờ", minutes / 60);
    else if (minutes < 60) snprintf(out, out_size, "%d phút", minutes);
    else snprintf(out, out_size, "%d giờ %d phút", minutes / 60, minutes % 60);
}

gint64 server_now(void) {
    return (gint64)time(NULL) + (app.client == NULL ? 0 : cc_clock_offset(app.client));
}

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

// ---------- Yêu cầu bất đồng bộ ----------

typedef struct {
    char *command;
    char **args;
    size_t count;
    done_fn done;
    gpointer data;
    cc_response_t response;
    int result;
} job_t;

static gboolean job_finished(gpointer pointer) {
    job_t *job = pointer;
    app.running_requests--;
    if (job->result != 0) {
        memset(&job->response, 0, sizeof(job->response));   // code 0: không có phản hồi
        // -2 khi vẫn còn kết nối là yêu cầu quá dài; mọi trường hợp khác là rớt mạng hoặc server im lặng quá hạn
        if (job->result == -2 && cc_is_connected(app.client) && !app.is_reconnecting) {
            show_toast("Thông tin nhập quá dài, hãy rút gọn rồi thử lại", true);
        }
        else {
            connection_lost();
        }
    }
    if (job->done != NULL) job->done(&job->response, job->data);
    cc_response_free(&job->response);
    g_free(job->command);
    g_strfreev(job->args);
    g_free(job);
    return G_SOURCE_REMOVE;
}

static gpointer job_thread(gpointer pointer) {
    job_t *job = pointer;
    job->result = cc_request(app.client, job->command, (const char *const *)job->args, job->count, &job->response,
                             CC_REQUEST_TIMEOUT_SECONDS);
    g_idle_add(job_finished, job);
    return NULL;
}

void request_start(done_fn done, gpointer data, const char *command, const char *const args[], size_t count) {
    job_t *job = g_new0(job_t, 1);
    job->command = g_strdup(command);
    job->done = done;
    job->data = data;
    job->count = count;
    job->args = g_new0(char *, count + 1);
    for (size_t i = 0; i < count; i++) job->args[i] = g_strdup(args[i]);
    app.running_requests++;
    g_thread_unref(g_thread_new("request", job_thread, job));
}

void request_async(done_fn done, gpointer data, const char *command, ...) {
    GPtrArray *args = g_ptr_array_new();
    va_list list;
    va_start(list, command);
    for (const char *arg = va_arg(list, const char *); arg != NULL; arg = va_arg(list, const char *)) {
        g_ptr_array_add(args, (gpointer)arg);
    }
    va_end(list);
    request_start(done, data, command, (const char *const *)args->pdata, args->len);
    g_ptr_array_free(args, TRUE);
}

// ---------- Kết nối tới server ----------

typedef struct {
    char *host;
    int port;
    connected_fn done;
    gpointer data;
    bool is_connected;
} connect_job_t;

static gboolean connect_finished(gpointer pointer) {
    connect_job_t *job = pointer;
    app.running_requests--;
    job->done(job->is_connected, job->data);
    g_free(job->host);
    g_free(job);
    return G_SOURCE_REMOVE;
}

static gpointer connect_thread(gpointer pointer) {
    connect_job_t *job = pointer;
    job->is_connected = cc_connect(app.client, job->host, job->port, CLIENT_NAME) == 0;
    g_idle_add(connect_finished, job);
    return NULL;
}

void connect_async(const char *host, int port, connected_fn done, gpointer data) {
    connect_job_t *job = g_new0(connect_job_t, 1);
    job->host = g_strdup(host);
    job->port = port;
    job->done = done;
    job->data = data;
    app.running_requests++;
    g_thread_unref(g_thread_new("connect", connect_thread, job));
}

// ---------- Phản hồi lỗi ----------

bool report_error(const cc_response_t *response) {
    if (response->code == 0) return true;   // mất kết nối: connection_lost đã báo
    if (response->code < 200) return false;
    char *text = g_strdup_printf("%s (mã %d)", cc_text(response), response->code);
    show_toast(text, true);
    g_free(text);
    return true;
}
