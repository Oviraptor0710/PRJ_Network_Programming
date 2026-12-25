#include "app.h"
#include <stdlib.h>
#include <string.h>

GDate vietnam_date(gint64 unix_time) {
    GDate date;
    g_date_clear(&date, 1);
    // Ngày Julian 719163 là 01/01/1970
    g_date_set_julian(&date, (guint32)(719163 + (unix_time + VIETNAM_UTC_OFFSET_SECONDS) / 86400));
    return date;
}

gint64 vietnam_midnight(const GDate *date) {
    return ((gint64)g_date_get_julian(date) - 719163) * 86400 - VIETNAM_UTC_OFFSET_SECONDS;
}

void format_iso_date(const GDate *date, char *out, size_t out_size) {
    snprintf(out, out_size, "%04d-%02d-%02d", g_date_get_year(date), g_date_get_month(date), g_date_get_day(date));
}

// ---------- Lịch một tháng, dùng chung cho nút chọn ngày bay và ô ngày sinh ----------

// Tự xếp bằng nút thay cho GtkCalendar: GtkCalendar tô ngày đang chọn lệch so với chữ số và lấy tên thứ theo ngôn ngữ của máy.
#define DAYS_PER_WEEK 7
#define MONTHS_PER_YEAR 12
#define YEAR_COLUMN_COUNT 4
#define DAY_CELL_COUNT 42          // 6 tuần: tháng nào cũng đủ chỗ, chiều cao lịch không đổi khi sang tháng

typedef void (*day_chosen_fn)(const GDate *date, gpointer data);

typedef struct {
    GtkWidget *box;
    GtkWidget *previous, *next;
    GtkWidget *month_button, *year_button;     // bấm vào thì thay lưới ngày bằng lưới tháng hoặc lưới năm
    GtkWidget *views;                          // GtkStack: "days", "months", "years"
    GtkWidget *days[DAY_CELL_COUNT];
    GtkWidget *months[MONTHS_PER_YEAR];
    GtkWidget *year_scroll, *year_grid;
    GDate first;                               // ngày 1 của tháng đang hiện
    GDate min, max;                            // ngoài khoảng này thì không bấm được
    GDate selected;                            // không hợp lệ (g_date_valid) nghĩa là chưa chọn
    day_chosen_fn on_chosen;
    gpointer data;
} calendar_t;

static GDate first_of_month(const GDate *date) {
    GDate first = *date;
    g_date_set_day(&first, 1);
    return first;
}

static void show_month(calendar_t *calendar, const GDate *date) {
    calendar->first = first_of_month(date);
    GDate today = vietnam_date(server_now());
    int month = g_date_get_month(&calendar->first), year = g_date_get_year(&calendar->first);
    int offset = g_date_get_weekday(&calendar->first) - G_DATE_MONDAY;   // số ô trống trước ngày 1
    int day_count = g_date_get_days_in_month((GDateMonth)month, (GDateYear)year);
    for (int i = 0; i < DAY_CELL_COUNT; i++) {
        GtkWidget *button = calendar->days[i];
        int day = i - offset + 1;
        bool is_in_month = day >= 1 && day <= day_count;
        char text[8] = "";
        bool is_allowed = false, is_selected = false, is_today = false;
        if (is_in_month) {
            GDate cell = calendar->first;
            g_date_add_days(&cell, (guint)(day - 1));
            snprintf(text, sizeof(text), "%d", day);
            is_allowed = g_date_compare(&cell, &calendar->min) >= 0 && g_date_compare(&cell, &calendar->max) <= 0;
            is_selected = g_date_valid(&calendar->selected) && g_date_compare(&cell, &calendar->selected) == 0;
            is_today = g_date_compare(&cell, &today) == 0;
        }
        gtk_button_set_label(GTK_BUTTON(button), text);
        gtk_widget_set_sensitive(button, is_allowed);
        set_class(button, "chosen", is_selected);
        set_class(button, "today", is_today);
    }

    char month_text[32], year_text[16];
    snprintf(month_text, sizeof(month_text), "Tháng %d ▾", month);
    snprintf(year_text, sizeof(year_text), "%d ▾", year);
    gtk_button_set_label(GTK_BUTTON(calendar->month_button), month_text);
    gtk_button_set_label(GTK_BUTTON(calendar->year_button), year_text);
    GDate first_min = first_of_month(&calendar->min), first_max = first_of_month(&calendar->max);
    gtk_widget_set_sensitive(calendar->previous, g_date_compare(&calendar->first, &first_min) > 0);
    gtk_widget_set_sensitive(calendar->next, g_date_compare(&calendar->first, &first_max) < 0);
    gtk_stack_set_visible_child_name(GTK_STACK(calendar->views), "days");
}

static void on_day_clicked(GtkButton *button, gpointer data) {
    calendar_t *calendar = data;
    GDate chosen = calendar->first;
    g_date_set_day(&chosen, (GDateDay)atoi(gtk_button_get_label(button)));
    calendar->selected = chosen;
    show_month(calendar, &chosen);
    calendar->on_chosen(&chosen, calendar->data);
}

static void on_previous_month(GtkButton *button, gpointer data) {
    (void)button;
    calendar_t *calendar = data;
    GDate month = calendar->first;
    g_date_subtract_months(&month, 1);
    show_month(calendar, &month);
}

static void on_next_month(GtkButton *button, gpointer data) {
    (void)button;
    calendar_t *calendar = data;
    GDate month = calendar->first;
    g_date_add_months(&month, 1);
    show_month(calendar, &month);
}

// Sang tháng hoặc năm khác; ra ngoài khoảng cho phép (ví dụ tháng 12 của năm nay) thì về tháng gần nhất còn chọn được
static void jump_to_month(calendar_t *calendar, int month, int year) {
    GDate first, first_min = first_of_month(&calendar->min), first_max = first_of_month(&calendar->max);
    g_date_clear(&first, 1);
    g_date_set_dmy(&first, 1, (GDateMonth)month, (GDateYear)year);
    g_date_clamp(&first, &first_min, &first_max);
    show_month(calendar, &first);
}

static void on_month_chosen(GtkButton *button, gpointer data) {
    calendar_t *calendar = data;
    for (int i = 0; i < MONTHS_PER_YEAR; i++) {
        if (calendar->months[i] == GTK_WIDGET(button)) jump_to_month(calendar, i + 1, g_date_get_year(&calendar->first));
    }
}

static void on_year_chosen(GtkButton *button, gpointer data) {
    calendar_t *calendar = data;
    jump_to_month(calendar, g_date_get_month(&calendar->first), atoi(gtk_button_get_label(button)));
}

// Bấm lần nữa vào nút đang mở thì quay lại lưới ngày
static bool toggle_view(calendar_t *calendar, const char *name) {
    bool is_open = strcmp(gtk_stack_get_visible_child_name(GTK_STACK(calendar->views)), name) == 0;
    gtk_stack_set_visible_child_name(GTK_STACK(calendar->views), is_open ? "days" : name);
    return !is_open;
}

static void on_month_button_clicked(GtkButton *button, gpointer data) {
    (void)button;
    calendar_t *calendar = data;
    if (!toggle_view(calendar, "months")) return;
    for (int i = 0; i < MONTHS_PER_YEAR; i++) {
        GDate first = calendar->first, first_min = first_of_month(&calendar->min), first_max = first_of_month(&calendar->max);
        g_date_set_month(&first, (GDateMonth)(i + 1));
        gtk_widget_set_sensitive(calendar->months[i], g_date_compare(&first, &first_min) >= 0 && g_date_compare(&first, &first_max) <= 0);
        set_class(calendar->months[i], "chosen", i + 1 == (int)g_date_get_month(&calendar->first));
    }
}

// Năm mới nhất ở trên cùng; cuộn sao cho năm đang chọn nằm giữa khung
static void center_current_year(calendar_t *calendar) {
    GtkAdjustment *scroll = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(calendar->year_scroll));
    int newest = g_date_get_year(&calendar->max);
    int row_count = (newest - g_date_get_year(&calendar->min)) / YEAR_COLUMN_COUNT + 1;
    double row_height = gtk_adjustment_get_upper(scroll) / row_count;
    double row_top = (newest - g_date_get_year(&calendar->first)) / YEAR_COLUMN_COUNT * row_height;
    gtk_adjustment_set_value(scroll, row_top - (gtk_adjustment_get_page_size(scroll) - row_height) / 2);
}

// Lần mở đầu tiên lưới năm chưa được xếp chỗ nên chưa cuộn được; tín hiệu này đến khi GTK đã biết chiều cao của nó
static void on_year_size_known(GtkAdjustment *scroll, gpointer data) {
    (void)scroll;
    center_current_year(data);
}

static void on_year_button_clicked(GtkButton *button, gpointer data) {
    (void)button;
    calendar_t *calendar = data;
    if (!toggle_view(calendar, "years")) return;
    int current = g_date_get_year(&calendar->first);
    GList *children = gtk_container_get_children(GTK_CONTAINER(calendar->year_grid));
    for (GList *item = children; item != NULL; item = item->next) {
        set_class(item->data, "chosen", atoi(gtk_button_get_label(GTK_BUTTON(item->data))) == current);
    }
    g_list_free(children);
    center_current_year(calendar);
}

static GtkWidget *calendar_header(calendar_t *calendar) {
    GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 4, NULL);
    calendar->previous = action_button("‹", "month-arrow", G_CALLBACK(on_previous_month), calendar);
    calendar->next = action_button("›", "month-arrow", G_CALLBACK(on_next_month), calendar);
    calendar->month_button = action_button("", "month-title", G_CALLBACK(on_month_button_clicked), calendar);
    calendar->year_button = action_button("", "month-title", G_CALLBACK(on_year_button_clicked), calendar);
    gtk_widget_set_tooltip_text(calendar->previous, "Tháng trước");
    gtk_widget_set_tooltip_text(calendar->next, "Tháng sau");
    gtk_widget_set_tooltip_text(calendar->month_button, "Chọn tháng");
    gtk_widget_set_tooltip_text(calendar->year_button, "Chọn năm");
    GtkWidget *titles = box_new(GTK_ORIENTATION_HORIZONTAL, 0, NULL);
    gtk_widget_set_halign(titles, GTK_ALIGN_CENTER);
    pack(titles, calendar->month_button);
    pack(titles, calendar->year_button);
    pack(row, calendar->previous);
    pack_fill(row, titles);
    pack(row, calendar->next);
    return row;
}

static GtkWidget *cell_grid_new(void) {
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 2);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    return grid;
}

static GtkWidget *day_view(calendar_t *calendar) {
    static const char *const WEEKDAYS[DAYS_PER_WEEK] = { "T2", "T3", "T4", "T5", "T6", "T7", "CN" };
    GtkWidget *grid = cell_grid_new();
    for (int i = 0; i < DAYS_PER_WEEK; i++) {
        gtk_grid_attach(GTK_GRID(grid), add_class(gtk_label_new(WEEKDAYS[i]), "weekday"), i, 0, 1, 1);
    }
    for (int i = 0; i < DAY_CELL_COUNT; i++) {
        calendar->days[i] = action_button("", "day", G_CALLBACK(on_day_clicked), calendar);
        gtk_grid_attach(GTK_GRID(grid), calendar->days[i], i % DAYS_PER_WEEK, i / DAYS_PER_WEEK + 1, 1, 1);
    }
    return grid;
}

static GtkWidget *month_view(calendar_t *calendar) {
    GtkWidget *grid = cell_grid_new();
    gtk_grid_set_row_homogeneous(GTK_GRID(grid), TRUE);
    for (int i = 0; i < MONTHS_PER_YEAR; i++) {
        char text[32];
        snprintf(text, sizeof(text), "Tháng %d", i + 1);
        calendar->months[i] = action_button(text, "day", G_CALLBACK(on_month_chosen), calendar);
        gtk_grid_attach(GTK_GRID(grid), calendar->months[i], i % 3, i / 3, 1, 1);
    }
    return grid;
}

// Danh sách năm cuộn trong khung lịch: danh sách của ô chọn GTK là cửa sổ riêng, dài tới hết màn hình
static GtkWidget *year_view(calendar_t *calendar) {
    calendar->year_grid = cell_grid_new();
    int newest = g_date_get_year(&calendar->max);
    for (int year = newest; year >= g_date_get_year(&calendar->min); year--) {
        char text[16];
        snprintf(text, sizeof(text), "%d", year);
        int index = newest - year;
        gtk_grid_attach(GTK_GRID(calendar->year_grid), action_button(text, "day", G_CALLBACK(on_year_chosen), calendar),
                        index % YEAR_COLUMN_COUNT, index / YEAR_COLUMN_COUNT, 1, 1);
    }
    calendar->year_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(calendar->year_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_overlay_scrolling(GTK_SCROLLED_WINDOW(calendar->year_scroll), FALSE);   // luôn thấy thanh cuộn
    gtk_container_add(GTK_CONTAINER(calendar->year_scroll), calendar->year_grid);
    g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(calendar->year_scroll)), "changed",
                     G_CALLBACK(on_year_size_known), calendar);
    return calendar->year_scroll;
}

// Người gọi đặt min và max trước.
static void calendar_init(calendar_t *calendar, day_chosen_fn on_chosen, gpointer data) {
    calendar->on_chosen = on_chosen;
    calendar->data = data;
    calendar->box = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    pack(calendar->box, calendar_header(calendar));
    // Stack mặc định giữ mọi trang cùng cỡ, nên khung lịch không đổi kích thước khi chuyển lưới
    calendar->views = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(calendar->views), day_view(calendar), "days");
    gtk_stack_add_named(GTK_STACK(calendar->views), month_view(calendar), "months");
    gtk_stack_add_named(GTK_STACK(calendar->views), year_view(calendar), "years");
    pack(calendar->box, calendar->views);
}

static GtkWidget *calendar_popover(GtkWidget *relative_to, calendar_t *calendar) {
    GtkWidget *popover = gtk_popover_new(relative_to);
    gtk_container_add(GTK_CONTAINER(popover), calendar->box);
    gtk_widget_show_all(calendar->box);
    return popover;
}

// ---------- Nút chọn ngày: hiện ngày đang chọn, bấm vào thì mở lịch ----------

#define MAX_DAYS_AHEAD 730         // lịch chọn ngày bay cho xem tới hai năm

typedef struct {
    GtkWidget *button, *label, *popover;
    calendar_t calendar;           // calendar.selected là ngày của nút, luôn hợp lệ
    date_changed_fn on_changed;
    gpointer data;
} picker_t;

static picker_t *picker_of(GtkWidget *widget) {
    return g_object_get_data(G_OBJECT(widget), "picker");
}

static void show_date(picker_t *picker) {
    char text[48];
    format_day(vietnam_midnight(&picker->calendar.selected), text, sizeof(text));
    gtk_label_set_text(GTK_LABEL(picker->label), text);
    show_month(&picker->calendar, &picker->calendar.selected);
}

static void on_date_chosen(const GDate *date, gpointer data) {
    (void)date;
    picker_t *picker = data;
    show_date(picker);
    gtk_popover_popdown(GTK_POPOVER(picker->popover));
    if (picker->on_changed != NULL) picker->on_changed(picker->button, picker->data);
}

// Mở lại thì về tháng của ngày đang chọn, dù lần trước đã lật sang tháng khác
static void on_date_popover_shown(GtkWidget *popover, gpointer data) {
    (void)popover;
    show_date(data);
}

GtkWidget *date_picker_new(date_changed_fn on_changed, gpointer data) {
    picker_t *picker = g_new0(picker_t, 1);
    picker->button = add_class(gtk_menu_button_new(), "date");
    g_object_set_data_full(G_OBJECT(picker->button), "picker", picker, g_free);
    picker->on_changed = on_changed;
    picker->data = data;
    picker->calendar.min = vietnam_date(server_now());
    picker->calendar.max = picker->calendar.min;
    g_date_add_days(&picker->calendar.max, MAX_DAYS_AHEAD);
    picker->calendar.selected = picker->calendar.min;
    g_date_add_days(&picker->calendar.selected, 1);

    GtkWidget *content = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    pack(content, svg_icon("calendar-blank", 18, "#64748b"));
    picker->label = text_label("", NULL);
    pack(content, picker->label);
    gtk_container_add(GTK_CONTAINER(picker->button), content);

    calendar_init(&picker->calendar, on_date_chosen, picker);
    picker->popover = calendar_popover(picker->button, &picker->calendar);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(picker->button), picker->popover);
    g_signal_connect(picker->popover, "show", G_CALLBACK(on_date_popover_shown), picker);
    show_date(picker);
    return picker->button;
}

void date_picker_set(GtkWidget *widget, const GDate *date) {
    picker_t *picker = picker_of(widget);
    picker->calendar.selected = g_date_compare(date, &picker->calendar.min) < 0 ? picker->calendar.min : *date;
    show_date(picker);
}

GDate date_picker_get(GtkWidget *widget) {
    return picker_of(widget)->calendar.selected;
}

void date_picker_set_min(GtkWidget *widget, const GDate *date) {
    picker_t *picker = picker_of(widget);
    picker->calendar.min = *date;
    date_picker_set(widget, &picker->calendar.selected);   // ngày đang chọn sớm hơn mốc mới thì bị kéo về
}

// ---------- Ô ngày sinh: gõ tay, hoặc bấm biểu tượng lịch rồi chọn tháng, năm và ngày ----------

#define MIN_BIRTH_YEAR 1900
#define DEFAULT_BIRTH_AGE 25       // ô còn trống thì lịch mở ở năm này, gần với đa số khách hơn là năm nay

typedef struct {
    GtkWidget *entry, *popover;
    calendar_t calendar;
} birth_picker_t;

static bool parse_birth_date(const char *text, GDate *date) {
    int day, month, year, end = 0;
    if (sscanf(text, "%2d/%2d/%4d%n", &day, &month, &year, &end) != 3 || text[end] != '\0') return false;
    if (day < 1 || month < 1 || year < MIN_BIRTH_YEAR || !g_date_valid_dmy((GDateDay)day, (GDateMonth)month, (GDateYear)year)) return false;
    GDate today = vietnam_date(server_now());
    g_date_clear(date, 1);
    g_date_set_dmy(date, (GDateDay)day, (GDateMonth)month, (GDateYear)year);
    return g_date_compare(date, &today) <= 0;
}

static void on_birth_chosen(const GDate *date, gpointer data) {
    birth_picker_t *picker = data;
    char text[48];
    snprintf(text, sizeof(text), "%02d/%02d/%04d", g_date_get_day(date), g_date_get_month(date), g_date_get_year(date));
    gtk_entry_set_text(GTK_ENTRY(picker->entry), text);
    gtk_popover_popdown(GTK_POPOVER(picker->popover));
}

static void open_birth_calendar(GtkEntry *entry, GtkEntryIconPosition position, GdkEvent *event, gpointer data) {
    (void)event;
    birth_picker_t *picker = data;
    GDate date;
    if (parse_birth_date(gtk_entry_get_text(entry), &date)) {
        picker->calendar.selected = date;
    }
    else {
        g_date_clear(&picker->calendar.selected, 1);
        date = vietnam_date(server_now());
        g_date_set_dmy(&date, 1, G_DATE_JANUARY, (GDateYear)(g_date_get_year(&date) - DEFAULT_BIRTH_AGE));
    }
    show_month(&picker->calendar, &date);
    GdkRectangle icon;
    gtk_entry_get_icon_area(entry, position, &icon);
    gtk_popover_set_pointing_to(GTK_POPOVER(picker->popover), &icon);
    gtk_popover_popup(GTK_POPOVER(picker->popover));
}

GtkWidget *birth_picker_new(void) {
    birth_picker_t *picker = g_new0(birth_picker_t, 1);
    picker->entry = gtk_entry_new();
    g_object_set_data_full(G_OBJECT(picker->entry), "picker", picker, g_free);
    gtk_entry_set_placeholder_text(GTK_ENTRY(picker->entry), "ngày/tháng/năm");
    gtk_entry_set_max_length(GTK_ENTRY(picker->entry), 10);
    GdkPixbuf *cal = icon_pixbuf("calendar-blank", 18, "#64748b");
    if (cal != NULL) {
        gtk_entry_set_icon_from_pixbuf(GTK_ENTRY(picker->entry), GTK_ENTRY_ICON_SECONDARY, cal);
        g_object_unref(cal);
    }
    gtk_entry_set_icon_tooltip_text(GTK_ENTRY(picker->entry), GTK_ENTRY_ICON_SECONDARY, "Mở lịch");
    g_date_clear(&picker->calendar.selected, 1);
    g_date_clear(&picker->calendar.min, 1);
    g_date_set_dmy(&picker->calendar.min, 1, G_DATE_JANUARY, MIN_BIRTH_YEAR);
    picker->calendar.max = vietnam_date(server_now());
    calendar_init(&picker->calendar, on_birth_chosen, picker);
    picker->popover = calendar_popover(picker->entry, &picker->calendar);
    g_signal_connect(picker->entry, "icon-press", G_CALLBACK(open_birth_calendar), picker);
    return picker->entry;
}

bool birth_picker_get_iso(GtkWidget *entry, char *out, size_t out_size) {
    GDate date;
    if (!parse_birth_date(entry_text(entry), &date)) return false;
    format_iso_date(&date, out, out_size);
    return true;
}

void birth_picker_set_iso(GtkWidget *entry, const char *iso) {
    if (iso == NULL || iso[0] == '\0') {
        gtk_entry_set_text(GTK_ENTRY(entry), "");
        return;
    }
    int year, month, day;
    if (sscanf(iso, "%4d-%2d-%2d", &year, &month, &day) == 3) {
        char text[32];
        snprintf(text, sizeof(text), "%02d/%02d/%04d", day, month, year);
        gtk_entry_set_text(GTK_ENTRY(entry), text);
    }
    else {
        gtk_entry_set_text(GTK_ENTRY(entry), "");
    }
}
