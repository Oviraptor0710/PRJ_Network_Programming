#include "app.h"
#include <ctype.h>
#include <string.h>

// ---------- Thông báo: bộ lọc theo nhóm, gom theo ngày, đánh dấu tất cả đã đọc và mở nhanh đơn ----------

#define MAX_NOTIFICATION_ROWS 200

typedef enum {
    NOTIFY_FILTER_ALL = 0,
    NOTIFY_FILTER_UNREAD,
    NOTIFY_FILTER_BOOKING,
    NOTIFY_FILTER_FLIGHT,
    NOTIFY_FILTER_REFUND,
    NOTIFY_FILTER_COUNT
} notify_filter_t;

typedef struct {
    char id[24];
    char kind[24];
    gint64 created_at;
    bool is_unread;
    char message[512];
} notification_row_t;

static GtkWidget *hero_subtitle, *mark_all_button, *notification_list;
static GtkWidget *filter_buttons[NOTIFY_FILTER_COUNT], *filter_counts[NOTIFY_FILTER_COUNT];

static notification_row_t notifications[MAX_NOTIFICATION_ROWS];
static size_t notification_count;
static notify_filter_t active_filter = NOTIFY_FILTER_ALL;
static int notifications_serial;
static int mark_all_pending;       // số lệnh NOTIFY_READ còn đang chạy khi bấm "Đánh dấu tất cả đã đọc"

static void render_notifications(void);

static const char *kind_name(const char *kind) {
    if (strcmp(kind, "ORDER") == 0) return "Đơn hàng";
    if (strcmp(kind, "TICKET") == 0) return "Vé điện tử";
    if (strcmp(kind, "FLIGHT") == 0) return "Thay đổi chuyến bay";
    if (strcmp(kind, "REFUND") == 0) return "Hoàn tiền";
    if (strcmp(kind, "ACCOUNT") == 0) return "Tài khoản";
    return kind;
}

static const char *kind_icon(const char *kind) {
    if (strcmp(kind, "TICKET") == 0) return "ticket-duotone";
    if (strcmp(kind, "ORDER") == 0) return "receipt-duotone";
    if (strcmp(kind, "FLIGHT") == 0) return "airplane-tilt-duotone";
    if (strcmp(kind, "REFUND") == 0) return "wallet-duotone";
    return "user-circle-duotone";
}

static const char *kind_color(const char *kind) {
    if (strcmp(kind, "TICKET") == 0) return "#059669";
    if (strcmp(kind, "ORDER") == 0) return "#2563eb";
    if (strcmp(kind, "FLIGHT") == 0) return "#d97706";
    if (strcmp(kind, "REFUND") == 0) return "#6d28d9";
    return "#475569";
}

// Tìm mã đặt chỗ 6 ký tự (ví dụ "A8VLCP") sau cụm "mã đặt chỗ " để mở nhanh trang Đơn của tôi
static bool extract_booking_code(const char *message, char *out, size_t out_size) {
    static const char PREFIX[] = "mã đặt chỗ ";
    const char *found = strstr(message, PREFIX);
    if (found == NULL || out_size < 7) return false;
    found += strlen(PREFIX);
    for (size_t i = 0; i < 6; i++) {
        unsigned char c = (unsigned char)found[i];
        if (!isupper(c) && !isdigit(c)) return false;
        out[i] = (char)c;
    }
    out[6] = '\0';
    return true;
}

static bool notification_matches_filter(const notification_row_t *item, notify_filter_t filter) {
    if (filter == NOTIFY_FILTER_ALL) return true;
    if (filter == NOTIFY_FILTER_UNREAD) return item->is_unread;
    if (filter == NOTIFY_FILTER_BOOKING) return strcmp(item->kind, "TICKET") == 0 || strcmp(item->kind, "ORDER") == 0;
    if (filter == NOTIFY_FILTER_FLIGHT) return strcmp(item->kind, "FLIGHT") == 0;
    return strcmp(item->kind, "REFUND") == 0;
}

// Nhóm thời gian theo ngày Việt Nam: 0 = Hôm nay, 1 = Hôm qua, 2 = Trước đó
static int time_group(gint64 created_at, const GDate *today) {
    GDate item_day = vietnam_date(created_at);
    int diff = g_date_days_between(&item_day, today);
    if (diff <= 0) return 0;
    if (diff == 1) return 1;
    return 2;
}

static void mark_read_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (!report_error(response)) refresh_notifications();
}

static void on_mark_read_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    gtk_widget_set_sensitive(button, FALSE);
    request_async(mark_read_done, NULL, "NOTIFY_READ", (const char *)g_object_get_data(G_OBJECT(button), "id"), NULL);
}

static void on_open_booking_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    const char *code = g_object_get_data(G_OBJECT(button), "code");
    const char *unread_id = g_object_get_data(G_OBJECT(button), "unread_id");
    if (unread_id != NULL && unread_id[0] != '\0') {
        request_async(mark_read_done, NULL, "NOTIFY_READ", unread_id, NULL);
    }
    if (code != NULL) select_booking(code);
}

static void mark_all_item_done(const cc_response_t *response, gpointer data) {
    (void)response; (void)data;
    mark_all_pending--;
    if (mark_all_pending <= 0) {
        mark_all_pending = 0;
        gtk_widget_set_sensitive(mark_all_button, TRUE);
        refresh_notifications();
    }
}

static void on_mark_all_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    int queued = 0;
    for (size_t i = 0; i < notification_count; i++) {
        if (!notifications[i].is_unread) continue;
        queued++;
        mark_all_pending++;
        request_async(mark_all_item_done, NULL, "NOTIFY_READ", notifications[i].id, NULL);
    }
    if (queued > 0) gtk_widget_set_sensitive(mark_all_button, FALSE);
}

static void on_filter_clicked(GtkWidget *button, gpointer data) {
    (void)button;
    active_filter = (notify_filter_t)GPOINTER_TO_INT(data);
    for (int i = 0; i < NOTIFY_FILTER_COUNT; i++) {
        set_class(filter_buttons[i], "active", i == (int)active_filter);
    }
    render_notifications();
}

static void on_show_all_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    on_filter_clicked(NULL, GINT_TO_POINTER(NOTIFY_FILTER_ALL));
}

static void on_search_flights_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    show_page("search");
}

static void add_notification_card(const notification_row_t *item) {
    GtkWidget *card = box_new(GTK_ORIENTATION_HORIZONTAL, 14, item->is_unread ? "notif-card unread" : "notif-card");

    GtkWidget *icon_box = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "notif-icon");
    gtk_widget_set_valign(icon_box, GTK_ALIGN_START);
    GtkWidget *icon = svg_icon(kind_icon(item->kind), 28, kind_color(item->kind));
    gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    pack_fill(icon_box, icon);
    pack(card, icon_box);

    GtkWidget *body = box_new(GTK_ORIENTATION_VERTICAL, 6, NULL);

    // Hàng tiêu đề: loại thông báo + chấm xanh chưa đọc + thời gian bên phải
    GtkWidget *head = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    pack(head, text_label(kind_name(item->kind), item->is_unread ? "strong" : "caption"));
    if (item->is_unread) {
        GtkWidget *dot = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "unread-dot");
        gtk_widget_set_valign(dot, GTK_ALIGN_CENTER);
        pack(head, dot);
    }
    char created[32];
    format_clock(item->created_at, "%H:%M · %d/%m/%Y", created, sizeof(created));
    GtkWidget *time_label = text_label(created, "small muted");
    gtk_label_set_xalign(GTK_LABEL(time_label), 1);
    pack_fill(head, time_label);
    pack(body, head);

    // Nội dung thông báo
    pack(body, wrap_label(item->message, item->is_unread ? "strong" : NULL));

    // Hành động nhanh: mở đơn đặt chỗ tương ứng và/hoặc đánh dấu đã đọc
    char booking_code[16] = "";
    bool has_code = extract_booking_code(item->message, booking_code, sizeof(booking_code));
    if (has_code || item->is_unread) {
        GtkWidget *actions = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
        gtk_widget_set_margin_top(actions, 4);
        if (has_code) {
            char *label = g_strdup_printf("Xem đơn %s", booking_code);
            GtkWidget *open = action_button(label, "plain", G_CALLBACK(on_open_booking_clicked), NULL);
            g_free(label);
            g_object_set_data_full(G_OBJECT(open), "code", g_strdup(booking_code), g_free);
            if (item->is_unread) g_object_set_data_full(G_OBJECT(open), "unread_id", g_strdup(item->id), g_free);
            pack(actions, open);
        }
        if (item->is_unread) {
            GtkWidget *read_btn = action_button("Đánh dấu đã đọc", "link", G_CALLBACK(on_mark_read_clicked), NULL);
            g_object_set_data_full(G_OBJECT(read_btn), "id", g_strdup(item->id), g_free);
            pack(actions, read_btn);
        }
        pack(body, actions);
    }

    pack_fill(card, body);
    pack(notification_list, card);
}

static void update_summary_and_counts(void) {
    int counts[NOTIFY_FILTER_COUNT] = { 0 };
    for (size_t i = 0; i < notification_count; i++) {
        counts[NOTIFY_FILTER_ALL]++;
        if (notifications[i].is_unread) counts[NOTIFY_FILTER_UNREAD]++;
        if (strcmp(notifications[i].kind, "TICKET") == 0 || strcmp(notifications[i].kind, "ORDER") == 0) {
            counts[NOTIFY_FILTER_BOOKING]++;
        }
        else if (strcmp(notifications[i].kind, "FLIGHT") == 0) {
            counts[NOTIFY_FILTER_FLIGHT]++;
        }
        else if (strcmp(notifications[i].kind, "REFUND") == 0) {
            counts[NOTIFY_FILTER_REFUND]++;
        }
    }
    for (int i = 0; i < NOTIFY_FILTER_COUNT; i++) {
        char text[16];
        snprintf(text, sizeof(text), "%d", counts[i]);
        gtk_label_set_text(GTK_LABEL(filter_counts[i]), text);
    }
    set_unread_count(counts[NOTIFY_FILTER_UNREAD]);
    gtk_widget_set_visible(mark_all_button, counts[NOTIFY_FILTER_UNREAD] > 0);
    char *summary = counts[NOTIFY_FILTER_UNREAD] > 0
        ? g_strdup_printf("%d thông báo chưa đọc · Cập nhật vé, thanh toán và lịch bay của bạn", counts[NOTIFY_FILTER_UNREAD])
        : g_strdup("Bạn đã xem hết mọi thông báo · Thay đổi chuyến bay và hoàn tiền sẽ hiện ở đây");
    gtk_label_set_text(GTK_LABEL(hero_subtitle), summary);
    g_free(summary);
}

static void render_notifications(void) {
    static const char *const GROUP_TITLES[] = { "Hôm nay", "Hôm qua", "Trước đó" };
    clear_children(notification_list);

    GDate today = vietnam_date(server_now());
    int last_group = -1;
    size_t shown = 0;
    for (size_t i = 0; i < notification_count; i++) {
        if (!notification_matches_filter(&notifications[i], active_filter)) continue;
        int group = time_group(notifications[i].created_at, &today);
        if (group != last_group) {
            pack(notification_list, text_label(GROUP_TITLES[group], "notif-section-title"));
            last_group = group;
        }
        add_notification_card(&notifications[i]);
        shown++;
    }

    if (notification_count == 0) {
        GtkWidget *empty = empty_state("bell-duotone", "Chưa có thông báo nào",
                                       "Thay đổi giờ bay, vé điện tử và hoàn tiền sẽ được gửi tới đây.");
        GtkWidget *cta = action_button("Tìm chuyến bay", "primary", G_CALLBACK(on_search_flights_clicked), NULL);
        gtk_widget_set_halign(cta, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_bottom(cta, 20);
        pack(empty, cta);
        pack(notification_list, empty);
    }
    else if (shown == 0) {
        const char *title = active_filter == NOTIFY_FILTER_UNREAD ? "Bạn đã đọc hết thông báo" : "Không có thông báo ở mục này";
        GtkWidget *empty = empty_state("check-circle-duotone", title, "Mọi cập nhật mới nhất sẽ xuất hiện ngay tại đây.");
        GtkWidget *cta = action_button("Xem tất cả thông báo", "plain", G_CALLBACK(on_show_all_clicked), NULL);
        gtk_widget_set_halign(cta, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_bottom(cta, 20);
        pack(empty, cta);
        pack(notification_list, empty);
    }
    gtk_widget_show_all(notification_list);
}

static void notifications_done(const cc_response_t *response, gpointer data) {
    if (GPOINTER_TO_INT(data) != notifications_serial || report_error(response)) return;
    notification_count = 0;
    for (size_t i = 0; i < response->row_count && notification_count < MAX_NOTIFICATION_ROWS; i++) {
        notification_row_t *item = &notifications[notification_count++];
        memset(item, 0, sizeof(*item));
        g_strlcpy(item->id, cc_row_field(response, i, 0), sizeof(item->id));
        g_strlcpy(item->kind, cc_row_field(response, i, 1), sizeof(item->kind));
        item->created_at = g_ascii_strtoll(cc_row_field(response, i, 2), NULL, 10);
        item->is_unread = strcmp(cc_row_field(response, i, 3), "1") != 0;
        g_strlcpy(item->message, cc_row_field(response, i, 4), sizeof(item->message));
    }
    update_summary_and_counts();
    render_notifications();
}

void refresh_notifications(void) {
    notifications_serial++;
    request_async(notifications_done, GINT_TO_POINTER(notifications_serial), "NOTIFICATIONS", "0", NULL);
}

static GtkWidget *build_filter_bar(void) {
    static const char *const LABELS[NOTIFY_FILTER_COUNT] = {
        "Tất cả", "Chưa đọc", "Vé & Đơn hàng", "Chuyến bay", "Hoàn tiền"
    };
    GtkWidget *bar = box_new(GTK_ORIENTATION_HORIZONTAL, 4, "filter-bar");
    for (int i = 0; i < NOTIFY_FILTER_COUNT; i++) {
        GtkWidget *button = add_class(gtk_button_new(), i == (int)active_filter ? "filter-tab active" : "filter-tab");
        GtkWidget *inside = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
        pack(inside, text_label(LABELS[i], NULL));
        filter_counts[i] = add_class(gtk_label_new("0"), "tab-count");
        pack(inside, filter_counts[i]);
        gtk_container_add(GTK_CONTAINER(button), inside);
        g_signal_connect(button, "clicked", G_CALLBACK(on_filter_clicked), GINT_TO_POINTER(i));
        filter_buttons[i] = button;
        pack(bar, button);
    }
    return bar;
}

GtkWidget *build_notify_page(void) {
    GtkWidget *page = box_new(GTK_ORIENTATION_VERTICAL, 0, "page");

    mark_all_button = action_button("Đánh dấu tất cả đã đọc", "hero-btn", G_CALLBACK(on_mark_all_clicked), NULL);
    gtk_widget_show_all(mark_all_button);
    gtk_widget_set_no_show_all(mark_all_button, TRUE);
    gtk_widget_hide(mark_all_button);
    pack(page, page_hero("Thông báo", "Cập nhật vé, thanh toán và lịch bay của bạn",
                         960, G_CALLBACK(on_page_back), mark_all_button, &hero_subtitle));

    GtkWidget *body = box_new(GTK_ORIENTATION_VERTICAL, 16, "padded");
    pack(body, build_filter_bar());
    notification_list = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    pack(body, notification_list);
    pack(page, clamp_new(body, 960));
    return scrolled(page);
}
