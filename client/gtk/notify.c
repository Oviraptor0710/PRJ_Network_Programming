#include "app.h"
#include <string.h>

// ---------- Thông báo: bộ lọc theo nhóm, gom theo ngày, đánh dấu tất cả đã đọc và mở nhanh đơn ----------

#define MAX_NOTIFICATION_ROWS 200

typedef enum {
    NOTIFY_FILTER_ALL = 0,
    NOTIFY_FILTER_BOOKING,
    NOTIFY_FILTER_FLIGHT,
    NOTIFY_FILTER_REFUND,
    NOTIFY_FILTER_COUNT
} notify_filter_t;

static GtkWidget *mark_all_button, *notification_list;
static GtkWidget *filter_buttons[NOTIFY_FILTER_COUNT], *filter_counts[NOTIFY_FILTER_COUNT];

static notification_row_t notifications[MAX_NOTIFICATION_ROWS];
static size_t notification_count;
static notify_filter_t active_filter = NOTIFY_FILTER_ALL;
static GtkWidget *unread_toggle;   // "Chưa đọc": kết hợp được với mọi tab loại
static int notifications_serial;
static int mark_all_pending;       // số lệnh MARK_READ còn đang chạy khi bấm "Đánh dấu tất cả đã đọc"
static int mark_all_failed;        // trong đó số lệnh server báo lỗi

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

static bool notification_matches_filter(const notification_row_t *item, notify_filter_t filter) {
    if (filter == NOTIFY_FILTER_ALL) return true;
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
    request_async(mark_read_done, NULL, "MARK_READ", (const char *)g_object_get_data(G_OBJECT(button), "id"), NULL);
}

// Mở đặt chỗ liên quan rồi đánh dấu đã đọc. Hãng đổi chuyến mà người dùng có nhiều đặt chỗ trên chuyến đó thì không có mã:
// mở trang Đơn của tôi để họ tự chọn.
static void open_related_booking(GObject *source) {
    const char *code = g_object_get_data(source, "code");
    const char *unread_id = g_object_get_data(source, "unread_id");
    if (unread_id != NULL) request_async(mark_read_done, NULL, "MARK_READ", unread_id, NULL);
    select_booking(code);
}

static void on_open_booking_clicked(GtkButton *button, gpointer data) {
    (void)data;
    open_related_booking(G_OBJECT(button));
}

static gboolean on_card_released(GtkWidget *card, GdkEventButton *event, gpointer data) {
    (void)data;
    if (gtk_get_event_widget((GdkEvent *)event) != card) return GDK_EVENT_PROPAGATE;   // bấm nút bên trong: nút tự xử lý
    bool is_inside = event->x >= 0 && event->y >= 0 && event->x < gtk_widget_get_allocated_width(card)
                  && event->y < gtk_widget_get_allocated_height(card);
    if (event->button != GDK_BUTTON_PRIMARY || !is_inside) return GDK_EVENT_PROPAGATE;
    open_related_booking(G_OBJECT(card));
    return GDK_EVENT_STOP;
}

static gboolean on_card_crossed(GtkWidget *card, GdkEventCrossing *event, gpointer data) {
    // INFERIOR: con trỏ chỉ sang nút bên trong thẻ, vẫn còn trong thẻ
    if (event->detail != GDK_NOTIFY_INFERIOR) set_class(data, "hover", event->type == GDK_ENTER_NOTIFY);
    (void)card;
    return GDK_EVENT_PROPAGATE;
}

static void mark_all_item_done(const cc_response_t *response, gpointer data) {
    (void)data;
    // Mất kết nối (code 0) thì request.c đã báo rồi
    if (response->code >= 200) mark_all_failed++;
    if (--mark_all_pending > 0) return;
    mark_all_pending = 0;
    gtk_widget_set_sensitive(mark_all_button, TRUE);
    if (mark_all_failed > 0) {
        char *text = g_strdup_printf("Chưa đánh dấu được %d thông báo, hãy thử lại", mark_all_failed);
        show_toast(text, true);
        g_free(text);
    }
    refresh_notifications();
}

static void on_mark_all_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    int queued = 0;
    mark_all_failed = 0;
    for (size_t i = 0; i < notification_count; i++) {
        if (!notifications[i].is_unread) continue;
        queued++;
        mark_all_pending++;
        request_async(mark_all_item_done, NULL, "MARK_READ", notifications[i].id, NULL);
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

// Bỏ mọi bộ lọc
static void show_all_notifications(void) {
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(unread_toggle), FALSE);
    on_filter_clicked(NULL, GINT_TO_POINTER(NOTIFY_FILTER_ALL));
}

static void on_show_all_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    show_all_notifications();
}

static void on_search_flights_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    show_page("search");
}

static void set_open_target(GtkWidget *widget, const notification_row_t *item) {
    g_object_set_data_full(G_OBJECT(widget), "code", g_strdup(item->booking_code), g_free);
    if (item->is_unread) g_object_set_data_full(G_OBJECT(widget), "unread_id", g_strdup(item->id), g_free);
}

// group: nhóm thời gian; tin của hôm nay và hôm qua chỉ cần giờ vì tên nhóm đã nói ngày
static void add_notification_card(const notification_row_t *item, int group) {
    GtkWidget *card = box_new(GTK_ORIENTATION_HORIZONTAL, 14, item->is_unread ? "notif-card unread" : "notif-card");

    GtkWidget *icon_box = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "notif-icon");
    gtk_widget_set_valign(icon_box, GTK_ALIGN_START);
    GtkWidget *icon = svg_icon(kind_icon(item->kind), 24, kind_color(item->kind));
    gtk_widget_set_halign(icon, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(icon, GTK_ALIGN_CENTER);
    pack_fill(icon_box, icon);
    pack(card, icon_box);

    // Bên trái: loại thông báo + chấm xanh chưa đọc, dưới là nội dung
    GtkWidget *body = box_new(GTK_ORIENTATION_VERTICAL, 4, NULL);
    gtk_widget_set_valign(body, GTK_ALIGN_CENTER);
    GtkWidget *head = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    pack(head, text_label(kind_name(item->kind), item->is_unread ? "notif-title" : "notif-title read"));
    if (item->is_unread) {
        GtkWidget *dot = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "unread-dot");
        gtk_widget_set_valign(dot, GTK_ALIGN_CENTER);
        pack(head, dot);
    }
    pack(body, head);
    pack(body, wrap_label(item->message, "notif-message"));
    pack_fill(card, body);

    // Bên phải: thời gian, dưới là nút phụ. Các nút cũng là đường đi cho người dùng bàn phím.
    GtkWidget *side = box_new(GTK_ORIENTATION_VERTICAL, 4, NULL);
    gtk_widget_set_valign(side, GTK_ALIGN_CENTER);
    char created[32];
    format_clock(item->created_at, group < 2 ? "%H:%M" : "%H:%M · %d/%m/%Y", created, sizeof(created));
    GtkWidget *time_label = text_label(created, "small muted");
    gtk_label_set_xalign(GTK_LABEL(time_label), 1);
    gtk_widget_set_margin_end(time_label, 8);       // thẳng mép phải với chữ của nút bên dưới
    pack(side, time_label);

    bool has_code = item->booking_code[0] != '\0';
    bool can_open = has_code || strcmp(item->kind, "FLIGHT") == 0 || strcmp(item->kind, "REFUND") == 0;
    GtkWidget *actions = box_new(GTK_ORIENTATION_HORIZONTAL, 4, NULL);
    gtk_widget_set_halign(actions, GTK_ALIGN_END);
    if (item->is_unread) {
        GtkWidget *read_btn = action_button("Đánh dấu đã đọc", "link notif-action quiet", G_CALLBACK(on_mark_read_clicked), NULL);
        g_object_set_data_full(G_OBJECT(read_btn), "id", g_strdup(item->id), g_free);
        pack(actions, read_btn);
    }
    if (can_open) {
        char *label = has_code ? g_strdup_printf("Xem đơn %s", item->booking_code) : g_strdup("Mở Đơn của tôi");
        GtkWidget *open = action_button(label, "link notif-action", G_CALLBACK(on_open_booking_clicked), NULL);
        g_free(label);
        set_open_target(open, item);
        pack(actions, open);
    }
    pack(side, actions);
    pack(card, side);

    if (!can_open) {
        pack(notification_list, card);
        return;
    }
    GtkWidget *clickable = gtk_event_box_new();
    gtk_event_box_set_visible_window(GTK_EVENT_BOX(clickable), FALSE);   // giữ bóng đổ của thẻ
    gtk_widget_add_events(clickable, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK);
    gtk_container_add(GTK_CONTAINER(clickable), card);
    set_open_target(clickable, item);
    g_signal_connect(clickable, "button-release-event", G_CALLBACK(on_card_released), NULL);
    g_signal_connect(clickable, "enter-notify-event", G_CALLBACK(on_card_crossed), card);
    g_signal_connect(clickable, "leave-notify-event", G_CALLBACK(on_card_crossed), card);
    pack(notification_list, clickable);
}

static bool is_unread_only(void) {
    return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(unread_toggle));
}

// Số trên mỗi tab luôn bằng số tin sẽ thấy khi mở tab đó, nên cũng theo nút "Chưa đọc"
static void update_counts(void) {
    int unread = 0;
    int counts[NOTIFY_FILTER_COUNT] = { 0 };
    for (size_t i = 0; i < notification_count; i++) {
        if (notifications[i].is_unread) unread++;
        else if (is_unread_only()) continue;
        for (int filter = 0; filter < NOTIFY_FILTER_COUNT; filter++) {
            if (notification_matches_filter(&notifications[i], (notify_filter_t)filter)) counts[filter]++;
        }
    }
    for (int i = 0; i < NOTIFY_FILTER_COUNT; i++) {
        char text[16];
        snprintf(text, sizeof(text), "%d", counts[i]);
        gtk_label_set_text(GTK_LABEL(filter_counts[i]), text);
        gtk_widget_set_visible(filter_counts[i], counts[i] > 0);
    }
    set_unread_count(unread);
    gtk_widget_set_visible(mark_all_button, unread > 0);
}

static void on_unread_toggled(GtkToggleButton *button, gpointer data) {
    (void)button; (void)data;
    update_counts();
    render_notifications();
}

static void render_notifications(void) {
    static const char *const GROUP_TITLES[] = { "Hôm nay", "Hôm qua", "Trước đó" };
    clear_children(notification_list);

    GDate today = vietnam_date(server_now());
    int last_group = -1;
    size_t shown = 0;
    for (size_t i = 0; i < notification_count; i++) {
        if (is_unread_only() && !notifications[i].is_unread) continue;
        if (!notification_matches_filter(&notifications[i], active_filter)) continue;
        int group = time_group(notifications[i].created_at, &today);
        if (group != last_group) {
            pack(notification_list, text_label(GROUP_TITLES[group], "notif-section-title"));
            last_group = group;
        }
        add_notification_card(&notifications[i], group);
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
        const char *title = !is_unread_only() ? "Không có thông báo ở mục này"
                          : active_filter == NOTIFY_FILTER_ALL ? "Bạn đã đọc hết thông báo" : "Không có thông báo chưa đọc ở mục này";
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
        notification_from_row(response, i, &notifications[notification_count++]);
    }
    update_counts();
    render_notifications();
}

void refresh_notifications(void) {
    notifications_serial++;
    request_async(notifications_done, GINT_TO_POINTER(notifications_serial), "NOTIFICATIONS", "0", NULL);
}

void open_notifications(void) {
    if (app.username[0] == '\0' || app.is_reconnecting) return;   // báo ngắn còn hiện sau khi đã đăng xuất hoặc rớt mạng
    show_all_notifications();
    show_page("notify");
    refresh_notifications();
}

static GtkWidget *build_filter_bar(void) {
    static const char *const LABELS[NOTIFY_FILTER_COUNT] = {
        "Tất cả", "Vé & Đơn hàng", "Chuyến bay", "Hoàn tiền"
    };
    GtkWidget *bar = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "filter-bar");
    for (int i = 0; i < NOTIFY_FILTER_COUNT; i++) {
        GtkWidget *button = add_class(gtk_button_new(), i == (int)active_filter ? "filter-tab active" : "filter-tab");
        GtkWidget *inside = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
        pack(inside, text_label(LABELS[i], NULL));
        filter_counts[i] = add_class(gtk_label_new("0"), "tab-count");
        gtk_widget_set_no_show_all(filter_counts[i], TRUE);      // chỉ hiện khi khác 0
        pack(inside, filter_counts[i]);
        gtk_container_add(GTK_CONTAINER(button), inside);
        g_signal_connect(button, "clicked", G_CALLBACK(on_filter_clicked), GINT_TO_POINTER(i));
        filter_buttons[i] = button;
        pack(bar, button);
    }
    unread_toggle = add_class(gtk_toggle_button_new_with_label("Chưa đọc"), "filter-toggle");
    gtk_widget_set_valign(unread_toggle, GTK_ALIGN_CENTER);
    g_signal_connect(unread_toggle, "toggled", G_CALLBACK(on_unread_toggled), NULL);
    gtk_box_pack_end(GTK_BOX(bar), unread_toggle, FALSE, FALSE, 0);
    return bar;
}

GtkWidget *build_notify_page(void) {
    GtkWidget *page = box_new(GTK_ORIENTATION_VERTICAL, 0, "page");

    mark_all_button = action_button("Đánh dấu tất cả đã đọc", "hero-btn", G_CALLBACK(on_mark_all_clicked), NULL);
    gtk_widget_show_all(mark_all_button);
    gtk_widget_set_no_show_all(mark_all_button, TRUE);
    gtk_widget_hide(mark_all_button);
    pack(page, page_hero("Thông báo", "Cập nhật vé, thanh toán và lịch bay của bạn",
                         960, G_CALLBACK(on_page_back), mark_all_button, NULL));

    GtkWidget *body = box_new(GTK_ORIENTATION_VERTICAL, 16, "padded");
    pack(body, build_filter_bar());
    notification_list = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    pack(body, notification_list);
    pack(page, clamp_new(body, 960));
    return scrolled(page);
}
