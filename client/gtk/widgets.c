#include <string.h>
#include "app.h"

// Widget dùng chung của mọi màn hình: hộp thoại, báo ngắn, nút, ô nhập, khung và bố cục theo bề rộng cửa sổ.

#define TOAST_SECONDS 6

// ---------- Báo cho người dùng ----------

static GtkWidget *toast_revealer, *toast_box, *toast_label, *toast_view;
static void (*toast_view_action)(void);
static guint toast_timer;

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

static void on_toast_view(GtkButton *button, gpointer data) {
    on_toast_closed(button, data);
    if (toast_view_action != NULL) toast_view_action();
}

void show_toast(const char *text, bool is_error) {
    show_toast_with_view(text, is_error, NULL);
}

void show_toast_with_view(const char *text, bool is_error, void (*view)(void)) {
    toast_view_action = view;
    gtk_widget_set_visible(toast_view, view != NULL);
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
    toast_view = action_button("Xem", "toast-view", G_CALLBACK(on_toast_view), NULL);
    gtk_widget_set_no_show_all(toast_view, TRUE);
    pack(toast_box, toast_view);
    GtkWidget *close = gtk_button_new();
    gtk_container_add(GTK_CONTAINER(close), svg_icon("x", 16, "#ffffff"));
    gtk_widget_set_tooltip_text(close, "Đóng");
    g_signal_connect(close, "clicked", G_CALLBACK(on_toast_closed), NULL);
    pack(toast_box, close);
    gtk_container_add(GTK_CONTAINER(toast_revealer), toast_box);
    return toast_revealer;
}

// ---------- Hộp thoại ----------

static void on_dialog_closed(GtkButton *button, gpointer dialog) {
    (void)button;
    gtk_dialog_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
}

static void on_window_pressed(GtkGestureMultiPress *gesture, int press_count, double x, double y, gpointer window) {
    (void)gesture; (void)press_count; (void)x; (void)y;
    gtk_window_set_focus_visible(GTK_WINDOW(window), FALSE);
}

static gboolean on_window_key(GtkWidget *window, GdkEventKey *event, gpointer data) {
    (void)event; (void)data;
    gtk_window_set_focus_visible(GTK_WINDOW(window), TRUE);
    return GDK_EVENT_PROPAGATE;
}

void show_focus_for_keyboard_only(GtkWidget *window) {
    // CAPTURE: cửa sổ biết cú bấm trước nút bên trong, kể cả khi nút nhận luôn cú bấm đó
    GtkGesture *press = gtk_gesture_multi_press_new(window);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(press), GTK_PHASE_CAPTURE);
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(press), 0);     // mọi nút chuột
    g_signal_connect(press, "pressed", G_CALLBACK(on_window_pressed), window);
    g_object_set_data_full(G_OBJECT(window), "focus-press", press, g_object_unref);
    g_signal_connect(window, "key-press-event", G_CALLBACK(on_window_key), NULL);
    gtk_window_set_focus_visible(GTK_WINDOW(window), FALSE);
}

GtkWidget *dialog_new(const char *title) {
    GtkWidget *dialog = add_class(gtk_dialog_new(), "app-dialog");
    show_focus_for_keyboard_only(dialog);
    gtk_window_set_title(GTK_WINDOW(dialog), title);
    gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(app.window));
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(dialog), FALSE);
    gtk_container_set_border_width(GTK_CONTAINER(dialog), 0);      // lề do CSS quyết định

    // Thanh tiêu đề tự vẽ: cùng nền trắng với phần thân, thay cho thanh xám của hệ thống
    GtkWidget *head = box_new(GTK_ORIENTATION_HORIZONTAL, 16, "dialog-head");
    pack_fill(head, text_label(title, "h2"));
    GtkWidget *close = add_class(gtk_button_new(), "dialog-close");
    gtk_container_add(GTK_CONTAINER(close), svg_icon("x", 16, "#64748b"));
    gtk_widget_set_valign(close, GTK_ALIGN_CENTER);
    gtk_widget_set_can_focus(close, FALSE);
    gtk_widget_set_tooltip_text(close, "Đóng");
    g_signal_connect(close, "clicked", G_CALLBACK(on_dialog_closed), dialog);
    pack(head, close);
    gtk_widget_show_all(head);
    gtk_window_set_titlebar(GTK_WINDOW(dialog), head);

    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    add_class(area, "dialog-body");
    gtk_box_set_spacing(GTK_BOX(area), 14);
    return dialog;
}

GtkWidget *dialog_button(GtkWidget *dialog, const char *text, int answer, const char *css_class) {
    return add_class(gtk_dialog_add_button(GTK_DIALOG(dialog), text, answer), css_class);
}

bool confirm(const confirm_t *question) {
    GtkWidget *dialog = dialog_new(question->title);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_widget_set_size_request(area, 420, -1);
    if (question->hint != NULL) {
        GtkWidget *hint = wrap_label(question->hint, "muted");
        gtk_label_set_max_width_chars(GTK_LABEL(hint), 52);
        pack(area, hint);
    }
    if (question->fact_count > 0) {
        GtkWidget *facts = box_new(GTK_ORIENTATION_VERTICAL, 10, "facts");
        for (size_t i = 0; i < question->fact_count; i++) {
            bool is_total = i + 1 == question->fact_count;     // dòng cuối là con số người dùng cần nhìn nhất
            if (is_total && i > 0) pack(facts, gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
            GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 16, NULL);
            pack_fill(row, text_label(question->facts[i].name, is_total ? "strong" : "muted"));
            pack(row, text_label(question->facts[i].value, is_total ? "h2" : "strong"));
            pack(facts, row);
        }
        pack(area, facts);
    }
    dialog_button(dialog, "Quay lại", GTK_RESPONSE_CANCEL, "plain");
    dialog_button(dialog, question->accept_label, GTK_RESPONSE_ACCEPT, question->is_danger ? "danger-fill" : "primary");
    // Việc không hoàn tác được thì phím Enter không được làm thay người dùng
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), question->is_danger ? GTK_RESPONSE_CANCEL : GTK_RESPONSE_ACCEPT);
    gtk_widget_show_all(dialog);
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

void show_password(GtkWidget *entry, bool is_shown) {
    gtk_entry_set_visibility(GTK_ENTRY(entry), is_shown);
    GdkPixbuf *eye = icon_pixbuf(is_shown ? "eye-slash" : "eye", 18, "#64748b");
    if (eye != NULL) {
        gtk_entry_set_icon_from_pixbuf(GTK_ENTRY(entry), GTK_ENTRY_ICON_SECONDARY, eye);
        g_object_unref(eye);
    }
    gtk_entry_set_icon_tooltip_text(GTK_ENTRY(entry), GTK_ENTRY_ICON_SECONDARY, is_shown ? "Giấu mật khẩu" : "Hiện mật khẩu");
}

static void on_eye_clicked(GtkEntry *entry, GtkEntryIconPosition position, GdkEvent *event, gpointer data) {
    (void)position; (void)event; (void)data;
    show_password(GTK_WIDGET(entry), !gtk_entry_get_visibility(entry));
}

GtkWidget *password_entry_new(void) {
    GtkWidget *entry = gtk_entry_new();
    show_password(entry, false);   // mặc định không hiện mật khẩu (protocol.md mục 11.1)
    g_signal_connect(entry, "icon-press", G_CALLBACK(on_eye_clicked), NULL);
    gtk_entry_set_input_purpose(GTK_ENTRY(entry), GTK_INPUT_PURPOSE_PASSWORD);
    return entry;
}

GtkWidget *code_entry_new(void) {
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(entry), EMAIL_CODE_SIZE - 1);
    gtk_entry_set_input_purpose(GTK_ENTRY(entry), GTK_INPUT_PURPOSE_DIGITS);
    return entry;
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

GtkWidget *pill(const char *text, const char *kind) {
    GtkWidget *label = add_class(gtk_label_new(text), "pill");
    gtk_widget_set_valign(label, GTK_ALIGN_CENTER);
    return add_class(label, kind);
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
    gtk_widget_set_halign(button, GTK_ALIGN_START);
    GtkWidget *inside = box_new(GTK_ORIENTATION_HORIZONTAL, 6, NULL);
    const char *color = css_class != NULL && strstr(css_class, "hero") != NULL ? "#ffffff" : "#334155";
    pack(inside, svg_icon("arrow-left", 16, color));
    pack(inside, text_label(text, NULL));
    gtk_container_add(GTK_CONTAINER(button), inside);
    g_signal_connect(button, "clicked", back, NULL);
    return button;
}

GtkWidget *page_back(const char *text, GCallback back) {
    GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "page-back");
    pack(row, back_button(text, "back-btn", back));
    return row;
}

GtkWidget *page_hero(const char *title, const char *subtitle, int max_width, GCallback back,
                     GtkWidget *right_action, GtkWidget **subtitle_out) {
    GtkWidget *hero = box_new(GTK_ORIENTATION_VERTICAL, 10, "page-hero");
    GtkWidget *back_row = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "hero-back");
    pack(back_row, back_button("Quay lại", "hero-btn", back));
    pack(hero, back_row);
    GtkWidget *inner = box_new(GTK_ORIENTATION_HORIZONTAL, 12, "page-hero-titles");
    GtkWidget *titles = box_new(GTK_ORIENTATION_VERTICAL, 4, NULL);
    pack(titles, text_label(title, "page-hero-title"));
    GtkWidget *sub = text_label(subtitle, "page-hero-sub");
    if (subtitle_out != NULL) *subtitle_out = sub;
    pack(titles, sub);
    pack_fill(inner, titles);
    if (right_action != NULL) pack(inner, right_action);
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
