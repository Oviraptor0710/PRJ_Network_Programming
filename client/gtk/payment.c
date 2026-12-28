#include "app.h"
#include <string.h>

// ---------- Thanh toán một đơn (đặt mới hoặc đổi vé), trên trang VNPAY mở bằng trình duyệt ----------

#define POLL_SECONDS 5             // khách trả tiền trong trình duyệt nên app phải tự hỏi server xem đơn đã đổi trạng thái chưa

static GtkWidget *title_label, *code_label, *amount_label, *countdown_label, *hint_label, *pay_button, *cancel_button, *view_button, *search_button;
static GtkWidget *state_badge, *state_icon, *waiting_spinner, *method_box, *order_pill;
static GtkWidget *stepper, *done_stepper;                    // đang ở bước 3; đã xong cả ba bước
static GtkWidget *cover, *route_label, *trip_label, *path_box, *ticket_box;

static char order_id[24];          // đơn đang mở; rỗng khi chưa mở đơn nào
static char booking_code[16];
static gint64 hold_expires_at;     // giờ server
static bool is_open;               // đơn chưa có kết quả cuối: còn trả tiền được hoặc đang chờ VNPAY xác nhận
static bool is_change;             // đơn trả phí đổi vé, không đi qua các bước đặt vé
static bool is_paid;
static bool has_link;              // đã lấy link VNPAY: khách có thể đã trả tiền
static bool has_trip;              // đã hiện hành trình của đơn đang mở
static guint countdown_timer;

static void stop_countdown(void) {
    if (countdown_timer != 0) g_source_remove(countdown_timer);
    countdown_timer = 0;
}

// ---------- Khung bên phải: hành trình, vé ----------

static GtkWidget *place_column(const char *code) {
    GtkWidget *box = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
    pack(box, add_class(gtk_label_new(code), "airport"));
    pack(box, add_class(gtk_label_new(city_name(code)), "small muted"));
    return box;
}

static void show_trip(const char *from, const char *to, bool is_round_trip, const char *path_text, const char *trip_text) {
    char *route = g_strdup_printf("%s %s %s", city_name(from), is_round_trip ? "⇄" : "→", city_name(to));
    gtk_label_set_text(GTK_LABEL(route_label), route);
    g_free(route);
    gtk_label_set_text(GTK_LABEL(trip_label), trip_text);
    // Ảnh thành phố đến; sân bay chưa có ảnh riêng thì dùng ảnh bìa chung
    set_city_cover_class(cover, to);
    clear_children(path_box);
    pack(path_box, place_column(from));
    pack_fill(path_box, flight_path(NULL, path_text, "small muted"));
    pack(path_box, place_column(to));
    gtk_widget_show_all(path_box);
    has_trip = true;
}

// Phản hồi ORDER và BOOKINGS không cho biết chuyến mới của đơn đổi vé, nên nhớ lại lúc người dùng chọn. Khóa là order id.
static GHashTable *change_flights;

void remember_change_flight(const char *id, const flight_t *flight) {
    if (change_flights == NULL) change_flights = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    flight_t *copy = g_new(flight_t, 1);
    *copy = *flight;
    g_hash_table_replace(change_flights, g_strdup(id), copy);
}

static bool show_change_flight(void) {
    const flight_t *flight = change_flights == NULL ? NULL : g_hash_table_lookup(change_flights, order_id);
    if (flight == NULL) return false;
    char depart[80];
    format_clock(flight->depart_at, "Chuyến mới khởi hành %H:%M, %d/%m/%Y", depart, sizeof(depart));
    show_trip(flight->from, flight->to, false, flight->number, depart);
    return true;
}

static void trip_done(const cc_response_t *response, gpointer data) {
    char *asked_code = data;
    bool is_current = strcmp(asked_code, booking_code) == 0;
    g_free(asked_code);
    if (!is_current || report_error(response)) return;
    for (size_t i = 0; i < response->row_count; i++) {
        booking_row_t booking;
        booking_from_row(response, i, &booking);
        if (strcmp(booking.code, booking_code) != 0) continue;
        char depart[64];
        format_clock(booking.depart_at, "Khởi hành %H:%M, %d/%m/%Y", depart, sizeof(depart));
        // Đơn đổi vé mở lại sau khi khởi động ứng dụng: chỉ có giờ của chuyến cũ, hiện ra thì gây nhầm
        show_trip(booking.origin, booking.destination, booking.is_round_trip, booking.is_round_trip ? "Khứ hồi" : "Một chiều",
                  is_change ? "Phí đổi vé" : depart);
    }
}

static void tickets_done(const cc_response_t *response, gpointer data) {
    char *asked_code = data;
    bool is_current = strcmp(asked_code, booking_code) == 0;
    g_free(asked_code);
    if (!is_current || report_error(response)) return;
    clear_children(ticket_box);
    for (size_t i = 0; i < response->row_count; i++) {
        ticket_row_t ticket;
        ticket_from_row(response, i, &ticket);
        if (strcmp(ticket.status, "ISSUED") != 0) continue;   // vé đã hủy hoặc đã đổi
        GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, "facts");
        GtkWidget *texts = box_new(GTK_ORIENTATION_VERTICAL, 2, NULL);
        pack(texts, text_label(ticket.passenger, "strong"));
        char *detail = g_strdup_printf("%s · Vé %s", ticket.flight_number, ticket.number);
        pack(texts, text_label(detail, "small muted"));
        g_free(detail);
        pack_fill(row, texts);
        char *seat = g_strdup_printf("Ghế %s", ticket.seat);
        GtkWidget *seat_pill = add_class(gtk_label_new(seat), "pill");
        g_free(seat);
        gtk_widget_set_valign(seat_pill, GTK_ALIGN_CENTER);
        pack(row, seat_pill);
        pack(ticket_box, row);
    }
    gtk_widget_show_all(ticket_box);
}

// ---------- Khung bên trái: trạng thái đơn ----------

typedef enum { STATE_WAITING, STATE_OK, STATE_BAD } state_t;

static void show_state(state_t state, const char *icon, const char *title, const char *hint, const char *pill_text) {
    static const char *const BADGES[] = { "info", "ok", "bad" };
    static const char *const PILLS[] = { "wait", "ok", "bad" };
    static const char *const ICON_COLORS[] = { "#2563eb", "#059669", "#dc2626" };
    for (int i = STATE_WAITING; i <= STATE_BAD; i++) {
        set_class(state_badge, BADGES[i], i == (int)state);
        set_class(order_pill, PILLS[i], i == (int)state);
    }
    gtk_widget_set_visible(waiting_spinner, icon == NULL);   // icon NULL: vòng xoay chờ
    gtk_widget_set_visible(state_icon, icon != NULL);
    if (icon != NULL) svg_icon_set(GTK_IMAGE(state_icon), icon, 40, ICON_COLORS[(int)state]);
    gtk_label_set_text(GTK_LABEL(title_label), title);
    gtk_label_set_text(GTK_LABEL(hint_label), hint);
    gtk_label_set_text(GTK_LABEL(order_pill), pill_text);
    gtk_widget_set_visible(order_pill, pill_text[0] != '\0');
}

// Đơn không còn chờ trả tiền (đã trả hoặc hết hạn): ẩn đếm ngược và nút thanh toán
static void show_closed(state_t state, const char *icon, const char *title, const char *hint, const char *pill_text) {
    stop_countdown();
    is_open = false;
    show_state(state, icon, title, hint, pill_text);
    gtk_widget_set_visible(stepper, !is_change && state == STATE_WAITING);
    gtk_widget_set_visible(done_stepper, !is_change && state == STATE_OK);
    gtk_widget_hide(countdown_label);
    gtk_widget_hide(method_box);
    gtk_widget_hide(pay_button);
    gtk_widget_hide(cancel_button);
    // Đổi vé không thành thì vé cũ vẫn dùng được: dẫn về vé đó, không mời mua vé khác
    gtk_button_set_label(GTK_BUTTON(view_button), state == STATE_OK ? "Xem và in vé" : "Xem vé hiện tại");
    gtk_widget_set_visible(view_button, state == STATE_OK || (state == STATE_BAD && is_change));
    gtk_widget_set_visible(search_button, state == STATE_BAD && !is_change);
}

// Đơn không thành: thanh toán thất bại hoặc hết hạn giữ ghế
static void show_unpaid(const char *title, const char *pill_text) {
    show_closed(STATE_BAD, "warning-circle-duotone", title,
                is_change ? "Vé cũ vẫn giữ nguyên và còn hiệu lực. Bạn có thể đổi chuyến lại trong Đơn của tôi."
                          : "Ghế đã được nhả. Hãy tìm chuyến và đặt lại.", pill_text);
}

static gboolean poll_tick(gpointer unused) {
    (void)unused;
    refresh_payment();
    return G_SOURCE_CONTINUE;
}

// Đơn đang chờ VNPAY xác nhận: không trả lại được, hỏi server đều đặn cho đến khi có kết quả (tin PUSH cũng làm mới)
static void show_verifying(void) {
    show_closed(STATE_WAITING, NULL, "Đang chờ VNPAY xác nhận",
                "Ghế vẫn được giữ, bạn không cần thanh toán lại. Trang này tự chuyển sang vé ngay khi có kết quả.",
                "Chờ xác nhận");
    is_open = true;
    countdown_timer = g_timeout_add_seconds(POLL_SECONDS, poll_tick, NULL);
}

static gboolean countdown_tick(gpointer unused) {
    (void)unused;
    gint64 remaining = hold_expires_at - server_now();
    if (remaining <= 0) {
        countdown_timer = 0;       // trả G_SOURCE_REMOVE thì GLib tự gỡ, show_closed không được gỡ lần nữa
        if (has_link) {
            show_verifying();
            return G_SOURCE_REMOVE;
        }
        show_unpaid(is_change ? "Đã hết hạn trả phí đổi vé" : "Đơn đã hết hạn giữ ghế", "Hết hạn");
        refresh_bookings();
        return G_SOURCE_REMOVE;
    }
    if (has_link && remaining % POLL_SECONDS == 0) refresh_payment();
    char *text = g_strdup_printf("Ghế được giữ thêm %02d:%02d", (int)(remaining / 60), (int)(remaining % 60));
    gtk_label_set_text(GTK_LABEL(countdown_label), text);
    g_free(text);
    return G_SOURCE_CONTINUE;
}

static void show_paid(void) {
    is_paid = true;
    show_closed(STATE_OK, "check-circle-duotone", "Thanh toán thành công",
                "Vé đã được cấp và đang được gửi tới email liên hệ.", "Đã thanh toán");
    request_async(tickets_done, g_strdup(booking_code), "LIST_TICKETS", booking_code, NULL);
}

// Khách đang ở trình duyệt: đưa cửa sổ ứng dụng lên khi đơn vừa đổi trạng thái
static void call_back_from_browser(void) {
    if (has_link && countdown_timer != 0) gtk_window_present(GTK_WINDOW(app.window));
}

static void order_done(const cc_response_t *response, gpointer data) {
    char *asked_id = data;
    bool is_current = strcmp(asked_id, order_id) == 0;
    g_free(asked_id);
    if (!is_current || report_error(response)) return;
    order_t order;
    order_from_reply(response, &order);
    const char *status = order.status;
    char amount[48];
    cc_format_money(order.amount, amount, sizeof(amount));
    gtk_label_set_text(GTK_LABEL(amount_label), amount);
    g_strlcpy(booking_code, order.booking_code, sizeof(booking_code));
    gtk_label_set_text(GTK_LABEL(code_label), booking_code);
    hold_expires_at = order.hold_expires_at;
    is_change = order.is_change;
    if (!has_trip && !(is_change && show_change_flight())) request_async(trip_done, g_strdup(booking_code), "BOOKINGS", NULL);

    if (strcmp(status, "PAID") == 0) {
        call_back_from_browser();
        show_paid();
        return;
    }
    if (strcmp(status, "FAILED") == 0) {
        show_unpaid("Thanh toán không thành công", "Không thành công");
        return;
    }
    if (strcmp(status, "VERIFYING") == 0) {
        if (gtk_widget_get_visible(pay_button)) call_back_from_browser();
        show_verifying();
        return;
    }
    stop_countdown();
    is_open = true;
    has_link = strcmp(status, "PENDING_PAYMENT") == 0;
    show_state(STATE_WAITING, "clock-duotone", is_change ? "Thanh toán phí đổi vé" : "Thanh toán để nhận vé",
               is_change ? "Chưa thanh toán thì vé cũ vẫn giữ nguyên."
                         : "Bạn có thể trả sau trong Đơn của tôi, trước khi hết hạn giữ ghế.", "Chờ thanh toán");
    char *label = g_strdup_printf("Thanh toán %s qua VNPAY", amount);
    gtk_button_set_label(GTK_BUTTON(pay_button), label);
    g_free(label);
    gtk_widget_set_visible(stepper, !is_change);
    gtk_widget_hide(done_stepper);
    gtk_widget_show(method_box);
    gtk_widget_show(countdown_label);
    gtk_widget_show(pay_button);
    gtk_widget_set_sensitive(pay_button, TRUE);
    gtk_button_set_label(GTK_BUTTON(cancel_button), is_change ? "Hủy yêu cầu đổi vé" : "Hủy giữ ghế");
    gtk_widget_show(cancel_button);
    gtk_widget_hide(view_button);
    gtk_widget_hide(search_button);
    countdown_timer = g_timeout_add_seconds(1, countdown_tick, NULL);
    if (hold_expires_at <= server_now() || strcmp(status, "EXPIRED") == 0) {
        stop_countdown();
        hold_expires_at = 0;
        countdown_tick(NULL);
    }
    else {
        countdown_tick(NULL);
    }
}

// ---------- Hủy đơn chưa trả tiền ----------

typedef struct {
    char order[24], booking[16];
    bool is_change;
} cancel_request_t;

static void cancel_order_done(const cc_response_t *response, gpointer data) {
    cancel_request_t request = *(cancel_request_t *)data;
    g_free(data);
    bool is_current = strcmp(request.order, order_id) == 0;
    if (is_current) gtk_widget_set_sensitive(cancel_button, TRUE);
    bool is_error = report_error(response);
    refresh_bookings();
    if (is_error) {
        if (is_current) refresh_payment();        // đã trả, đang xác nhận hoặc vừa hết hạn: hiện đúng trạng thái
        return;
    }
    show_toast(request.is_change ? "Đã hủy yêu cầu đổi, vé cũ vẫn giữ nguyên" : "Đã hủy giữ ghế", false);
    const char *page = gtk_stack_get_visible_child_name(GTK_STACK(app.pages));
    bool is_on_payment = is_current && strcmp(page, "payment") == 0;
    if (is_current) reset_payment();
    if (strcmp(page, "orders") == 0 || (is_on_payment && request.is_change)) {
        select_booking(request.booking);          // bỏ lọc "Chờ thanh toán", nếu không đơn vừa hủy sẽ biến khỏi danh sách
        return;
    }
    if (!is_on_payment) return;
    reload_search();                              // ghế vừa nhả phải hiện lại trong danh sách chuyến
    show_page("search");
}

void cancel_order(const char *id, const char *booking, bool is_change_order) {
    cancel_request_t *request = g_new0(cancel_request_t, 1);
    g_strlcpy(request->order, id, sizeof(request->order));
    g_strlcpy(request->booking, booking, sizeof(request->booking));
    request->is_change = is_change_order;
    confirm_t question = {
        .title = is_change_order ? "Hủy yêu cầu đổi vé?" : "Hủy giữ ghế?",
        .hint = is_change_order
              ? "Ghế của chuyến mới được nhả ngay, vé cũ vẫn giữ nguyên. Nếu đã trả tiền trên trang VNPAY thì đừng hủy: vé sẽ không được đổi, tiền được hoàn lại."
              : "Ghế được nhả ngay cho người khác. Nếu đã trả tiền trên trang VNPAY thì đừng hủy: vé sẽ không được cấp, tiền được hoàn lại.",
        .accept_label = is_change_order ? "Hủy yêu cầu đổi" : "Hủy giữ ghế",
        .is_danger = true,
    };
    if (!confirm(&question)) {
        g_free(request);
        return;
    }
    if (strcmp(request->order, order_id) == 0) gtk_widget_set_sensitive(cancel_button, FALSE);
    request_async(cancel_order_done, request, "CANCEL_ORDER", request->order, NULL);
}

static void on_cancel_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    cancel_order(order_id, booking_code, is_change);
}

void refresh_payment(void) {
    if (order_id[0] != '\0' && is_open) request_async(order_done, g_strdup(order_id), "ORDER", order_id, NULL);
}

bool is_payment_open(void) {
    return order_id[0] != '\0' && is_open;
}

bool has_finished_purchase(void) {
    return order_id[0] != '\0' && is_paid && !is_change;
}

void reset_payment(void) {
    stop_countdown();
    order_id[0] = '\0';
    is_open = is_paid = false;
}

void open_payment(const char *id) {
    stop_countdown();
    g_strlcpy(order_id, id, sizeof(order_id));
    gtk_widget_set_sensitive(cancel_button, TRUE);
    is_open = true;             // cho refresh_payment hỏi trạng thái; order_done đặt lại theo đơn thật
    is_change = is_paid = has_link = has_trip = false;
    show_state(STATE_WAITING, NULL, "Đang tải đơn...", "", "");
    gtk_label_set_text(GTK_LABEL(code_label), "");
    gtk_label_set_text(GTK_LABEL(amount_label), "");
    gtk_label_set_text(GTK_LABEL(route_label), "");
    gtk_label_set_text(GTK_LABEL(trip_label), "");
    clear_children(path_box);
    clear_children(ticket_box);
    gtk_widget_hide(countdown_label);
    gtk_widget_hide(method_box);
    gtk_widget_hide(pay_button);
    gtk_widget_hide(cancel_button);
    gtk_widget_hide(view_button);
    gtk_widget_hide(search_button);
    gtk_widget_hide(done_stepper);
    booking_code[0] = '\0';
    show_page("payment");
    refresh_payment();
}

// Mở địa chỉ web bằng trình duyệt mặc định. Trong WSL thì dùng trình duyệt của Windows.
static bool open_link(const char *link) {
    if (!g_str_has_prefix(link, "https://") && !g_str_has_prefix(link, "http://")) return false;
    if (g_getenv("WSL_DISTRO_NAME") != NULL) {
        char *argv[] = { "/mnt/c/Windows/System32/rundll32.exe", "url.dll,FileProtocolHandler", (char *)link, NULL };
        if (g_spawn_async(NULL, argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL)) return true;
    }
    return gtk_show_uri_on_window(GTK_WINDOW(app.window), link, GDK_CURRENT_TIME, NULL);
}

static void pay_done(const cc_response_t *response, gpointer data) {
    char *asked_id = data;
    bool is_current = strcmp(asked_id, order_id) == 0;
    g_free(asked_id);
    if (is_current) gtk_widget_set_sensitive(pay_button, TRUE);
    if (report_error(response)) {
        refresh_payment();         // hết hạn hoặc đã trả từ nơi khác: hiện đúng trạng thái
        return;
    }
    // Kết quả đến sau bằng PUSH|ORDER và PUSH|TICKET.
    if (is_current) has_link = true;
    const char *link = payment_link(response);
    if (open_link(link)) {
        show_toast("Đã mở trang VNPAY trong trình duyệt. Trả xong, ứng dụng sẽ tự cập nhật.", false);
    }
    else {
        gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), link, -1);
        show_toast("Không mở được trình duyệt. Đã chép link thanh toán, hãy dán vào trình duyệt.", true);
    }
    refresh_bookings();
}

static void on_pay_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    gtk_widget_set_sensitive(pay_button, FALSE);
    request_async(pay_done, g_strdup(order_id), "PAY", order_id, NULL);
}

static void on_orders_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    select_booking(booking_code);
}

static void on_search_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    reload_search();
    show_page("search");
}

static GtkWidget *centered(GtkWidget *label) {
    gtk_label_set_xalign(GTK_LABEL(label), 0.5f);
    gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
    return label;
}

static GtkWidget *large_button(const char *text, const char *css_class, GCallback callback) {
    GtkWidget *button = add_class(gtk_button_new_with_label(text), css_class);
    g_signal_connect(button, "clicked", callback, NULL);
    return button;
}

static GtkWidget *build_method_box(void) {
    GtkWidget *box = box_new(GTK_ORIENTATION_HORIZONTAL, 14, "method");
    GtkWidget *mark = add_class(gtk_label_new("VNPAY"), "method-mark");
    gtk_widget_set_valign(mark, GTK_ALIGN_CENTER);
    pack(box, mark);
    GtkWidget *texts = box_new(GTK_ORIENTATION_VERTICAL, 2, NULL);
    pack(texts, text_label("Cổng thanh toán VNPAY", "strong"));
    pack(texts, wrap_label("Mở trong trình duyệt. Ứng dụng không nhận và không lưu thông tin thẻ của bạn.", "small muted"));
    pack_fill(box, texts);
    return box;
}

static GtkWidget *build_state_card(void) {
    GtkWidget *card = box_new(GTK_ORIENTATION_VERTICAL, 16, "card payment-state");
    gtk_widget_set_valign(card, GTK_ALIGN_START);
    state_badge = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "state-badge");
    gtk_widget_set_halign(state_badge, GTK_ALIGN_CENTER);
    state_icon = svg_icon("clock-duotone", 40, "#2563eb");
    waiting_spinner = gtk_spinner_new();
    gtk_widget_set_size_request(waiting_spinner, 36, 36);
    gtk_spinner_start(GTK_SPINNER(waiting_spinner));
    pack(state_badge, state_icon);
    pack(state_badge, waiting_spinner);
    pack(card, state_badge);
    title_label = centered(wrap_label("", "h1"));
    pack(card, title_label);
    hint_label = centered(wrap_label("", "muted"));
    gtk_label_set_max_width_chars(GTK_LABEL(hint_label), 54);
    pack(card, hint_label);
    countdown_label = centered(text_label("", "countdown"));
    gtk_widget_set_halign(countdown_label, GTK_ALIGN_CENTER);
    pack(card, countdown_label);
    method_box = build_method_box();
    pack(card, method_box);
    pay_button = large_button("Thanh toán", "primary large", G_CALLBACK(on_pay_clicked));
    view_button = large_button("Xem và in vé", "primary large", G_CALLBACK(on_orders_clicked));
    search_button = large_button("Tìm chuyến khác", "primary large", G_CALLBACK(on_search_clicked));
    cancel_button = large_button("Hủy giữ ghế", "link", G_CALLBACK(on_cancel_clicked));
    gtk_widget_set_halign(cancel_button, GTK_ALIGN_CENTER);
    pack(card, pay_button);
    pack(card, cancel_button);
    pack(card, view_button);
    pack(card, search_button);
    return card;
}

static GtkWidget *build_summary_card(void) {
    GtkWidget *card = box_new(GTK_ORIENTATION_VERTICAL, 0, "ticket");
    gtk_widget_set_size_request(card, 400, -1);
    gtk_widget_set_valign(card, GTK_ALIGN_START);
    cover = box_new(GTK_ORIENTATION_VERTICAL, 2, "city-cover");
    gtk_widget_set_size_request(cover, -1, 150);
    order_pill = add_class(gtk_label_new(""), "pill");
    gtk_widget_set_halign(order_pill, GTK_ALIGN_END);
    pack(cover, order_pill);
    trip_label = text_label("", "small");
    route_label = text_label("", "h2");
    gtk_box_pack_end(GTK_BOX(cover), trip_label, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(cover), route_label, FALSE, FALSE, 0);
    pack(card, cover);

    GtkWidget *body = box_new(GTK_ORIENTATION_VERTICAL, 16, "ticket-body");
    path_box = box_new(GTK_ORIENTATION_HORIZONTAL, 14, NULL);
    pack(body, path_box);
    ticket_box = box_new(GTK_ORIENTATION_VERTICAL, 8, NULL);
    pack(body, ticket_box);
    GtkWidget *code_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack_fill(code_row, text_label("Mã đặt chỗ", "muted"));
    code_label = text_label("", "h2");
    gtk_label_set_selectable(GTK_LABEL(code_label), TRUE);
    gtk_widget_set_can_focus(code_label, FALSE);
    pack(code_row, code_label);
    pack(body, code_row);
    pack(card, body);

    GtkWidget *tear_row = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    GtkWidget *tear = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "tear");
    gtk_widget_set_valign(tear, GTK_ALIGN_CENTER);
    pack(tear_row, box_new(GTK_ORIENTATION_HORIZONTAL, 0, "notch left"));
    pack_fill(tear_row, tear);
    pack(tear_row, box_new(GTK_ORIENTATION_HORIZONTAL, 0, "notch right"));
    pack(card, tear_row);
    GtkWidget *foot = box_new(GTK_ORIENTATION_HORIZONTAL, 12, "ticket-body");
    pack_fill(foot, text_label("Tổng tiền", "strong"));
    amount_label = text_label("", "total");
    pack(foot, amount_label);
    pack(card, foot);
    return card;
}

GtkWidget *build_payment_page(void) {
    GtkWidget *page = box_new(GTK_ORIENTATION_VERTICAL, 20, "page");
    add_class(page, "page-body");
    // Đơn đã tạo và đang giữ ghế nên không quay lại form được; nút về dẫn tới danh sách đơn, nơi trả tiền tiếp được
    GtkWidget *whole = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
    pack(whole, page_back("Đơn của tôi", G_CALLBACK(on_orders_clicked)));
    pack(page, text_label("Thanh toán", "h2"));
    stepper = stepper_new(3);
    done_stepper = stepper_new(4);
    pack(page, stepper);
    pack(page, done_stepper);
    GtkWidget *columns = box_new(GTK_ORIENTATION_HORIZONTAL, 20, NULL);
    pack_fill(columns, build_state_card());
    pack(columns, build_summary_card());
    stack_when_narrow(columns, false);
    pack(page, columns);
    pack(whole, clamp_new(page, 1048));
    return scrolled(whole);
}
