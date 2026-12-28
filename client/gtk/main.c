#include "app.h"
#include <string.h>

app_t app;

static GtkWidget *nav_bar, *nav_buttons[4], *nav_icons[4], *user_label, *badge_label;
static GtkWidget *banner, *banner_label, *banner_actions, *banner_spinner, *content;
static const char *const NAV_PAGES[] = { "search", "orders", "notify", "flight_operations" };
static const char *const NAV_ICONS[] = { "magnifying-glass", "ticket", "bell", "sliders-horizontal" };

// ---------- Điều hướng ----------

// Các trang đã đi qua, để nút quay lại về đúng trang trước. "search" là trang gốc nên về đó thì xóa hết.
#define HISTORY_SIZE 8
static char history[HISTORY_SIZE][16];
static size_t history_count;

static void remember_page(const char *next) {
    const char *current = gtk_stack_get_visible_child_name(GTK_STACK(app.pages));
    // Đã mua xong: kết quả tìm kiếm cũ (số ghế, chuyến vừa mua) hết giá trị, lần sau về trang tìm là về trang chủ
    if (strcmp(current, "payment") == 0 && has_finished_purchase()) reset_search();
    if (strcmp(next, "search") == 0) {
        history_count = 0;
        return;
    }
    // Trang đặt chỗ và thanh toán có nút về riêng nên không cần nhớ trang trước chúng
    if (strcmp(next, "booking") == 0 || strcmp(next, "payment") == 0) return;
    if (strcmp(current, next) == 0) return;
    // Đơn chưa trả xong thì ghé Thông báo hay hồ sơ rồi vẫn quay lại trả tiếp được. Đơn đã xong thì không về lại trang
    // thanh toán; từ Đơn của tôi cũng không, vì nút về của trang thanh toán dẫn chính tới đó.
    if (strcmp(current, "payment") == 0 && (!is_payment_open() || strcmp(next, "orders") == 0)) return;
    for (size_t i = 0; i < history_count; i++) {
        if (strcmp(history[i], next) == 0) {     // đã đi qua: cắt vòng lặp Đơn của tôi - Thông báo - Đơn của tôi
            history_count = i;
            return;
        }
    }
    if (history_count < HISTORY_SIZE) g_strlcpy(history[history_count++], current, sizeof(history[0]));
}

static void open_page(const char *name) {
    const char *current = gtk_stack_get_visible_child_name(GTK_STACK(app.pages));
    if (strcmp(current, "profile") == 0 && strcmp(name, "profile") != 0 && has_unsaved_profile()) {
        show_toast("Hồ sơ có thay đổi chưa lưu. Nội dung đã gõ vẫn được giữ, mở lại hồ sơ để lưu.", false);
    }
    gtk_stack_set_visible_child_name(GTK_STACK(app.pages), name);
    // Trang đặt chỗ và thanh toán là các bước tiếp theo của "Tìm chuyến bay"
    const char *section = strcmp(name, "booking") == 0 || strcmp(name, "payment") == 0 ? "search" : name;
    for (size_t i = 0; i < G_N_ELEMENTS(NAV_PAGES); i++) {
        bool is_active = strcmp(NAV_PAGES[i], section) == 0;
        set_class(nav_buttons[i], "active", is_active);
        svg_icon_set(GTK_IMAGE(nav_icons[i]), NAV_ICONS[i], 18, is_active ? "#2563eb" : "#64748b");
    }
}

void show_page(const char *name) {
    remember_page(name);
    open_page(name);
}

void on_page_back(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    const char *previous = "search";
    while (history_count > 0) {
        previous = history[--history_count];
        if (strcmp(previous, "payment") != 0 || is_payment_open()) break;
        previous = "search";                     // đơn đã trả xong, hết hạn hoặc bị hủy trong lúc xem trang khác
    }
    open_page(previous);
}

void show_home(void) {
    reset_search();
    show_page("search");
}

static void on_home_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    show_home();
}

static void on_nav_clicked(GtkButton *button, gpointer data) {
    (void)button;
    const char *name = data;
    // Từ trang khác thì trở lại kết quả đang xem; đang ở chính trang này mà bấm lần nữa thì về trang chủ
    bool is_search_again = strcmp(name, "search") == 0
                        && strcmp(gtk_stack_get_visible_child_name(GTK_STACK(app.pages)), "search") == 0;
    if (is_search_again) reset_search();
    show_page(name);
    if (strcmp(name, "orders") == 0) refresh_bookings();
    else if (strcmp(name, "notify") == 0) refresh_notifications();
    else if (strcmp(name, "flight_operations") == 0) refresh_flight_operations();
}

void set_unread_count(int count) {
    char text[16];
    snprintf(text, sizeof(text), "%d", count);
    gtk_label_set_text(GTK_LABEL(badge_label), text);
    gtk_widget_set_visible(badge_label, count > 0);
}

// ---------- Phiên đăng nhập ----------

static void apply_session(const cc_response_t *response) {
    session_t session;
    session_from_reply(response, &session);
    g_strlcpy(app.username, session.username, sizeof(app.username));
    app.is_admin = session.is_admin;
    g_strlcpy(app.profile.email, session.email, sizeof(app.profile.email));
    g_strlcpy(app.profile.phone, session.phone, sizeof(app.profile.phone));
    gtk_label_set_text(GTK_LABEL(user_label), app.username);
    gtk_widget_set_visible(nav_buttons[3], app.is_admin);   // mục "Điều hành bay"
}

void enter_session(const cc_response_t *login) {
    apply_session(login);
    // Người vừa đăng nhập có thể khác người trước: không để lại nội dung của phiên cũ
    reset_search();
    reset_booking();
    reset_payment();
    gtk_stack_set_visible_child_name(GTK_STACK(app.stack), "main");
    show_page("search");
    refresh_profile();
    refresh_bookings();
    refresh_notifications();
}

static void leave_session(void) {
    app.username[0] = '\0';
    memset(&app.profile, 0, sizeof(app.profile));
    reset_profile();
    app.is_admin = false;
    gtk_revealer_set_reveal_child(GTK_REVEALER(banner), FALSE);
    gtk_widget_set_sensitive(content, TRUE);
    gtk_stack_set_visible_child_name(GTK_STACK(app.stack), "login");
}

static void on_profile_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    show_page("profile");
    refresh_profile();
}

static void on_logout_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    confirm_t question = {
        .title = "Đăng xuất khi chưa lưu hồ sơ?",
        .hint = "Các thay đổi trong hồ sơ sẽ mất.",
        .accept_label = "Đăng xuất",
        .is_danger = true,
    };
    if (has_unsaved_profile() && !confirm(&question)) return;
    request_async(NULL, NULL, "LOGOUT", NULL);
    leave_session();
}

// ---------- Tự kết nối lại (docs/decisions.md ADR-005) ----------

typedef struct {
    cc_reconnect_t result;
    cc_response_t session;
} reconnect_t;

static void show_banner(const char *text, bool is_waiting) {
    gtk_label_set_text(GTK_LABEL(banner_label), text);
    gtk_widget_set_visible(banner_actions, !is_waiting);
    gtk_widget_set_visible(banner_spinner, is_waiting);
    gtk_revealer_set_reveal_child(GTK_REVEALER(banner), TRUE);
}

static gboolean reconnect_finished(gpointer pointer) {
    reconnect_t *reconnect = pointer;
    app.is_reconnecting = false;
    if (reconnect->result == CC_RECONNECT_OK) {
        apply_session(&reconnect->session);
        gtk_revealer_set_reveal_child(GTK_REVEALER(banner), FALSE);
        gtk_widget_set_sensitive(content, TRUE);
        show_toast("Đã kết nối lại, bạn tiếp tục được ngay", false);
        // Lúc rớt mạng có thể đã lỡ tin PUSH hoặc phản hồi: hỏi lại dữ liệu mới nhất
        refresh_bookings();
        refresh_notifications();
        refresh_payment();
        if (!cc_is_connected(app.client)) connection_lost();   // rớt tiếp trong lúc chờ đến lượt luồng giao diện
    }
    else if (reconnect->result == CC_RECONNECT_LOGIN_REQUIRED) {
        leave_session();
        show_toast("Đã nối lại được server nhưng phiên cũ không còn hiệu lực. Hãy đăng nhập lại.", true);
    }
    else {
        show_banner("Chưa kết nối lại được tới server. Nội dung đang nhập vẫn được giữ.", false);
    }
    cc_response_free(&reconnect->session);
    g_free(reconnect);
    return G_SOURCE_REMOVE;
}

static gpointer reconnect_thread(gpointer unused) {
    (void)unused;
    reconnect_t *reconnect = g_new0(reconnect_t, 1);
    reconnect->result = cc_reconnect(app.client, &reconnect->session);
    g_idle_add(reconnect_finished, reconnect);
    return NULL;
}

void connection_lost(void) {
    if (app.is_reconnecting) return;
    if (app.username[0] == '\0') return;   // chưa đăng nhập: không có phiên nào để nối lại
    if (!cc_has_session(app.client)) {
        leave_session();
        return;
    }
    app.is_reconnecting = true;
    gtk_widget_set_sensitive(content, FALSE);   // giữ nguyên nội dung đang nhập, chỉ khóa thao tác
    show_banner("Mất kết nối tới server. Đang tự kết nối lại...", true);
    g_thread_unref(g_thread_new("reconnect", reconnect_thread, NULL));
}

static gboolean connection_closed(gpointer unused) {
    (void)unused;
    // Đang nối lại hoặc đã nối lại xong: đây là tin về kết nối cũ
    if (!cc_is_connected(app.client)) connection_lost();
    return G_SOURCE_REMOVE;
}

static void on_closed(void *user) {
    (void)user;
    g_idle_add(connection_closed, NULL);
}

static void on_retry_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    connection_lost();
}

static void on_login_again_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    leave_session();
}

// ---------- Tin PUSH ----------

static const char *flight_change_text(const char *kind) {
    if (strcmp(kind, "DELAY") == 0) return "bị trễ";
    if (strcmp(kind, "CANCEL") == 0) return "đã bị hủy";
    return "đổi lịch bay";
}

static gboolean push_arrived(gpointer pointer) {
    char **fields = pointer;
    guint count = g_strv_length(fields);
    const char *kind = fields[1];
    char *text = NULL;
    bool is_error = false;
    if (strcmp(kind, "ORDER") == 0 && count >= 6) {
        refresh_payment();
        // Đơn PAID đã được tin TICKET báo rồi
        if (strcmp(fields[3], "PAID") != 0) {
            text = g_strdup(fields[5]);
            is_error = true;
        }
    }
    else if (strcmp(kind, "TICKET") == 0 && count >= 5) {
        text = g_strdup_printf("Đã cấp %s vé cho mã đặt chỗ %s", fields[4], fields[2]);
    }
    else if (strcmp(kind, "FLIGHT") == 0 && count >= 9) {
        char when[80] = "";
        if (fields[6][0] != '\0') {
            format_clock(g_ascii_strtoll(fields[6], NULL, 10), ", giờ đi mới %H:%M ngày %d/%m/%Y", when, sizeof(when));
        }
        text = g_strdup_printf("Chuyến %s %s%s. Lý do: %s", fields[3], flight_change_text(fields[4]), when, fields[8]);
        is_error = strcmp(fields[4], "CANCEL") == 0;
    }
    else if (strcmp(kind, "REFUND") == 0 && count >= 5) {
        char amount[48];
        cc_format_money(fields[4], amount, sizeof(amount));
        is_error = strcmp(fields[3], "REFUNDED") != 0;
        text = g_strdup_printf(is_error ? "VNPAY từ chối hoàn tiền vé %s (%s)" : "Vé %s đã được hoàn %s", fields[2], amount);
    }
    else if (strcmp(kind, "SESSION") == 0) {
        text = g_strdup("Phiên này đã bị ngắt vì tài khoản vừa đăng nhập ở nơi khác hoặc vừa đặt lại mật khẩu");
        is_error = true;
    }
    // Loại tin không biết: bỏ qua (protocol.md mục 8)
    // Tin SESSION không có trong trang Thông báo nên không có gì để xem
    if (text != NULL) show_toast_with_view(text, is_error, strcmp(kind, "SESSION") != 0 ? open_notifications : NULL);
    if (strcmp(kind, "SESSION") != 0 && app.username[0] != '\0') {
        refresh_notifications();
        refresh_bookings();
    }
    g_free(text);
    g_strfreev(fields);
    return G_SOURCE_REMOVE;
}

static void on_push(const char *const fields[], size_t count, void *user) {
    (void)user;
    char **copy = g_new0(char *, count + 1);
    for (size_t i = 0; i < count; i++) copy[i] = g_strdup(fields[i]);
    g_idle_add(push_arrived, copy);
}

// ---------- Cửa sổ chính ----------

// Bề rộng (điểm ảnh) mà dưới mức này các trang chuyển sang bố cục hẹp
#define NARROW_WIDTH 1120

static int window_width;

static gboolean apply_window_width(gpointer unused) {
    (void)unused;
    set_narrow(window_width < NARROW_WIDTH);
    return G_SOURCE_REMOVE;
}

static void on_window_resized(GtkWidget *window, GtkAllocation *allocation, gpointer data) {
    (void)allocation; (void)data;
    int width;
    gtk_window_get_size(GTK_WINDOW(window), &width, NULL);
    if (width == window_width) return;
    window_width = width;
    g_idle_add(apply_window_width, NULL);   // không được đổi bố cục ngay trong lúc GTK đang chia chỗ
}

// Vừa màn hình đang dùng. WSL báo cả phần thanh tác vụ của Windows là trống nên chừa thêm chỗ cho nó và thanh tiêu đề.
static void fit_window_to_screen(void) {
    GdkDisplay *display = gdk_display_get_default();
    GdkMonitor *monitor = gdk_display_get_primary_monitor(display);
    if (monitor == NULL) monitor = gdk_display_get_monitor(display, 0);   // Wayland không có khái niệm màn hình chính
    int width = 1240, height = 860;
    if (monitor != NULL) {
        GdkRectangle area;
        gdk_monitor_get_workarea(monitor, &area);
        width = CLAMP(area.width * 9 / 10, 700, width);
        height = CLAMP(area.height - 140, 480, height);
    }
    gtk_window_set_default_size(GTK_WINDOW(app.window), width, height);
    gtk_window_set_position(GTK_WINDOW(app.window), GTK_WIN_POS_CENTER);
}

static GtkWidget *build_nav_bar(void) {
    static const char *const LABELS[] = { "Tìm chuyến bay", "Đơn của tôi", "Thông báo", "Điều hành bay" };
    GtkWidget *bar = box_new(GTK_ORIENTATION_HORIZONTAL, 4, "topbar");
    GtkWidget *logo = add_class(svg_icon("airplane-tilt-fill", 20, "#ffffff"), "logo");
    gtk_widget_set_valign(logo, GTK_ALIGN_CENTER);
    GtkWidget *home_inside = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack(home_inside, logo);
    pack(home_inside, text_label("Đặt vé máy bay", "brand"));
    GtkWidget *home = add_class(gtk_button_new(), "home");
    gtk_container_add(GTK_CONTAINER(home), home_inside);
    gtk_widget_set_margin_end(home, 20);
    gtk_widget_set_tooltip_text(home, "Về trang chủ");
    g_signal_connect(home, "clicked", G_CALLBACK(on_home_clicked), NULL);
    pack(bar, home);
    for (size_t i = 0; i < G_N_ELEMENTS(NAV_PAGES); i++) {
        GtkWidget *button = add_class(gtk_button_new(), "nav");
        GtkWidget *inside = icon_label(NAV_ICONS[i], LABELS[i]);
        GList *parts = gtk_container_get_children(GTK_CONTAINER(inside));
        nav_icons[i] = parts->data;
        hide_when_narrow(parts->next->data);           // cửa sổ hẹp chỉ còn biểu tượng, tên hiện khi rê chuột
        g_list_free(parts);
        gtk_widget_set_tooltip_text(button, LABELS[i]);
        if (strcmp(NAV_PAGES[i], "notify") == 0) {
            badge_label = add_class(gtk_label_new("0"), "badge");
            gtk_widget_set_valign(badge_label, GTK_ALIGN_CENTER);      // không giãn theo chiều cao thanh điều hướng
            gtk_widget_set_no_show_all(badge_label, TRUE);
            pack(inside, badge_label);
        }
        gtk_container_add(GTK_CONTAINER(button), inside);
        g_signal_connect(button, "clicked", G_CALLBACK(on_nav_clicked), (gpointer)NAV_PAGES[i]);
        nav_buttons[i] = button;
        pack(bar, button);
    }
    GtkWidget *logout = add_class(gtk_button_new_with_label("Đăng xuất"), "nav");
    g_signal_connect(logout, "clicked", G_CALLBACK(on_logout_clicked), NULL);
    gtk_box_pack_end(GTK_BOX(bar), logout, FALSE, FALSE, 0);
    GtkWidget *user_btn = add_class(gtk_button_new(), "nav");
    GtkWidget *user = add_class(icon_label("user", ""), "user");
    gtk_widget_set_valign(user, GTK_ALIGN_CENTER);
    GList *children = gtk_container_get_children(GTK_CONTAINER(user));
    user_label = children->next->data;
    g_list_free(children);
    gtk_container_add(GTK_CONTAINER(user_btn), user);
    gtk_widget_set_tooltip_text(user_btn, "Hồ sơ tài khoản và đổi mật khẩu");
    g_signal_connect(user_btn, "clicked", G_CALLBACK(on_profile_clicked), NULL);
    gtk_box_pack_end(GTK_BOX(bar), user_btn, FALSE, FALSE, 2);
    return bar;
}

static GtkWidget *build_banner(void) {
    GtkWidget *box = box_new(GTK_ORIENTATION_HORIZONTAL, 12, "banner");
    banner_spinner = gtk_spinner_new();
    gtk_spinner_start(GTK_SPINNER(banner_spinner));
    pack(box, banner_spinner);
    banner_label = text_label("", "strong");
    pack(box, banner_label);
    banner_actions = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    pack(banner_actions, action_button("Thử lại", "plain", G_CALLBACK(on_retry_clicked), NULL));
    pack(banner_actions, action_button("Đăng nhập lại", "link", G_CALLBACK(on_login_again_clicked), NULL));
    pack(box, banner_actions);
    banner = gtk_revealer_new();
    gtk_container_add(GTK_CONTAINER(banner), box);
    return banner;
}

static GtkWidget *build_main_page(void) {
    GtkWidget *page = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
    pack(page, build_banner());
    content = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
    nav_bar = build_nav_bar();
    pack(content, nav_bar);
    app.pages = gtk_stack_new();
    // Mỗi trang tự quyết định bề rộng, trang này không ép trang kia rộng ra
    gtk_stack_set_homogeneous(GTK_STACK(app.pages), FALSE);
    gtk_stack_add_named(GTK_STACK(app.pages), build_search_page(), "search");
    gtk_stack_add_named(GTK_STACK(app.pages), build_booking_page(), "booking");
    gtk_stack_add_named(GTK_STACK(app.pages), build_payment_page(), "payment");
    gtk_stack_add_named(GTK_STACK(app.pages), build_tickets_page(), "orders");
    gtk_stack_add_named(GTK_STACK(app.pages), build_notify_page(), "notify");
    gtk_stack_add_named(GTK_STACK(app.pages), build_flight_operations_page(), "flight_operations");
    gtk_stack_add_named(GTK_STACK(app.pages), build_profile_page(), "profile");
    pack_fill(content, app.pages);
    pack_fill(page, content);
    return page;
}

static void on_activate(GtkApplication *gtk_app, gpointer data) {
    (void)data;
    load_style();
    start_vietnamese_input();
    app.client = cc_create(on_push, on_closed, NULL);
    app.window = gtk_application_window_new(gtk_app);
    gtk_window_set_title(GTK_WINDOW(app.window), "Đặt vé máy bay");
    show_focus_for_keyboard_only(app.window);
    GdkPixbuf *win_icon = icon_pixbuf("airplane-tilt-fill", 48, "#2563eb");
    if (win_icon != NULL) {
        gtk_window_set_icon(GTK_WINDOW(app.window), win_icon);
        g_object_unref(win_icon);
    }
    fit_window_to_screen();
    g_signal_connect(app.window, "size-allocate", G_CALLBACK(on_window_resized), NULL);

    app.stack = gtk_stack_new();
    gtk_stack_set_homogeneous(GTK_STACK(app.stack), FALSE);   // trang đang ẩn không giữ cửa sổ khỏi thu nhỏ
    gtk_stack_add_named(GTK_STACK(app.stack), build_login_page(), "login");
    gtk_stack_add_named(GTK_STACK(app.stack), build_main_page(), "main");

    GtkWidget *overlay = gtk_overlay_new();
    gtk_container_add(GTK_CONTAINER(overlay), app.stack);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), build_toast());
    gtk_container_add(GTK_CONTAINER(app.window), overlay);
    gtk_widget_show_all(app.window);
    gtk_stack_set_visible_child_name(GTK_STACK(app.stack), "login");
}

int main(int argc, char *argv[]) {
    // NON_UNIQUE: mỗi lần chạy là một client riêng, để thử nhiều người dùng trên cùng một máy
    GtkApplication *gtk_app = gtk_application_new("vn.edu.flightbooking.client", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(gtk_app, "activate", G_CALLBACK(on_activate), NULL);
    int status = g_application_run(G_APPLICATION(gtk_app), argc, argv);
    // Luồng phụ còn đang dùng client thì để hệ điều hành dọn khi tiến trình thoát, không hủy mutex dưới tay nó
    if (app.client != NULL && app.running_requests == 0 && !app.is_reconnecting) cc_destroy(app.client);
    g_object_unref(gtk_app);
    return status;
}
