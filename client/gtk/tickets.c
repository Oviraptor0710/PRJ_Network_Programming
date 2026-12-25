#include "app.h"
#include <string.h>

// ---------- Đơn của tôi: danh sách đặt chỗ, bộ lọc trạng thái, chi tiết hành trình và vé điện tử ----------

#define MAX_BOOKING_ROWS 200

typedef enum {
    BOOKING_FILTER_ALL = 0,
    BOOKING_FILTER_PAID,
    BOOKING_FILTER_PENDING,
    BOOKING_FILTER_CLOSED,
    BOOKING_FILTER_COUNT
} booking_filter_t;

typedef struct {
    char code[16];
    bool is_round_trip;
    gint64 created_at;
    char origin[8], destination[8];
    gint64 depart_at;
    char status[24];
    char payable_order[24];
    char payable_amount[32];
    gint64 payable_expires_at;
    char contact_email[EMAIL_SIZE];
    char contact_phone[PHONE_NUMBER_SIZE];
} booking_row_t;

static GtkWidget *hero_subtitle, *booking_list, *ticket_list, *tickets_section_title;
static GtkWidget *detail_banner, *detail_cover, *detail_route_label, *detail_date_label, *detail_code_label, *detail_pill_box;
static GtkWidget *detail_meta_row;
static GtkWidget *filter_buttons[BOOKING_FILTER_COUNT], *filter_counts[BOOKING_FILTER_COUNT];

static booking_row_t bookings[MAX_BOOKING_ROWS];
static size_t booking_count;
static booking_filter_t active_filter = BOOKING_FILTER_ALL;
static char selected_code[16];     // mã đặt chỗ đang xem
static int bookings_serial, tickets_serial;

static void load_tickets(void);
static void render_booking_list(void);

static GtkWidget *pill(const char *text, const char *kind) {
    GtkWidget *label = add_class(gtk_label_new(text), "pill");
    gtk_widget_set_valign(label, GTK_ALIGN_CENTER);
    return add_class(label, kind);
}

static void on_new_flight_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    show_page("search");
}

static bool is_pending_booking(const booking_row_t *booking) {
    return booking->payable_order[0] != '\0'
        || strcmp(booking->status, "VERIFYING") == 0
        || strcmp(booking->status, "PENDING_PAYMENT") == 0;
}

static bool is_paid_booking(const booking_row_t *booking) {
    return booking->payable_order[0] == '\0' && strcmp(booking->status, "PAID") == 0;
}

static bool booking_matches_filter(const booking_row_t *booking, booking_filter_t filter) {
    if (filter == BOOKING_FILTER_ALL) return true;
    if (filter == BOOKING_FILTER_PAID) return is_paid_booking(booking);
    if (filter == BOOKING_FILTER_PENDING) return is_pending_booking(booking);
    return !is_paid_booking(booking) && !is_pending_booking(booking);
}

static const booking_row_t *find_booking(const char *code) {
    if (code[0] == '\0') return NULL;
    for (size_t i = 0; i < booking_count; i++) {
        if (strcmp(bookings[i].code, code) == 0) return &bookings[i];
    }
    return NULL;
}

// ---------- Danh sách đặt chỗ và bộ lọc ----------

static void on_booking_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    const char *code = g_object_get_data(G_OBJECT(button), "code");
    if (code == NULL) return;
    g_strlcpy(selected_code, code, sizeof(selected_code));
    render_booking_list();
    load_tickets();
}

static void on_pay_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    open_payment(g_object_get_data(G_OBJECT(button), "order"));
}

static void on_filter_clicked(GtkWidget *button, gpointer data) {
    (void)button;
    active_filter = (booking_filter_t)GPOINTER_TO_INT(data);
    for (int i = 0; i < BOOKING_FILTER_COUNT; i++) {
        set_class(filter_buttons[i], "active", i == (int)active_filter);
    }
    // Nếu đơn đang chọn không nằm trong bộ lọc mới thì tự chọn đơn đầu tiên khớp bộ lọc
    const booking_row_t *current = find_booking(selected_code);
    if (current == NULL || !booking_matches_filter(current, active_filter)) {
        selected_code[0] = '\0';
        for (size_t i = 0; i < booking_count; i++) {
            if (booking_matches_filter(&bookings[i], active_filter)) {
                g_strlcpy(selected_code, bookings[i].code, sizeof(selected_code));
                break;
            }
        }
    }
    render_booking_list();
    load_tickets();
}

static GtkWidget *order_pill(const char *status, bool is_payable) {
    if (is_payable) return pill("Chờ thanh toán", "wait");
    if (strcmp(status, "PAID") == 0) return pill("Đã thanh toán", "ok");
    // PENDING_PAYMENT mà không còn trả được: vừa quá hạn, server sắp chuyển sang VERIFYING
    if (strcmp(status, "VERIFYING") == 0 || strcmp(status, "PENDING_PAYMENT") == 0) return pill("Chờ VNPAY xác nhận", "wait");
    if (strcmp(status, "FAILED") == 0) return pill("Thanh toán thất bại", "bad");
    // HOLD mà không còn đơn trả được: vừa quá hạn, luồng nền của server chưa kịp chuyển sang EXPIRED
    return pill("Hết hạn giữ ghế", "bad");
}

static void add_booking_card(const booking_row_t *booking) {
    GtkWidget *wrapper = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
    bool is_selected = strcmp(booking->code, selected_code) == 0;

    GtkWidget *button = add_class(gtk_button_new(), is_selected ? "booking-item selected" : "booking-item");
    g_object_set_data_full(G_OBJECT(button), "code", g_strdup(booking->code), g_free);
    g_signal_connect(button, "clicked", G_CALLBACK(on_booking_clicked), NULL);

    GtkWidget *content = box_new(GTK_ORIENTATION_VERTICAL, 8, NULL);

    // Hàng trên: tuyến sân bay IATA + nhãn trạng thái
    GtkWidget *head = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    char *iata_route = g_strdup_printf("%s %s %s", booking->origin, booking->is_round_trip ? "⇄" : "→", booking->destination);
    pack_fill(head, text_label(iata_route, "route-code"));
    g_free(iata_route);
    pack(head, order_pill(booking->status, booking->payable_order[0] != '\0'));
    pack(content, head);

    // Hàng giữa: tên thành phố
    char *cities = g_strdup_printf("%s %s %s", city_name(booking->origin), booking->is_round_trip ? "⇄" : "→",
                                   city_name(booking->destination));
    pack(content, text_label(cities, "strong"));
    g_free(cities);

    // Hàng dưới: mã đặt chỗ + giờ khởi hành
    GtkWidget *meta = box_new(GTK_ORIENTATION_HORIZONTAL, 10, NULL);
    pack(meta, text_label(booking->code, "pnr-chip"));
    char depart[48];
    format_clock(booking->depart_at, "%H:%M · %d/%m/%Y", depart, sizeof(depart));
    GtkWidget *depart_label = text_label(depart, "small muted");
    gtk_widget_set_valign(depart_label, GTK_ALIGN_CENTER);
    pack_fill(meta, depart_label);
    pack(content, meta);

    gtk_container_add(GTK_CONTAINER(button), content);
    pack(wrapper, button);

    // Nếu đơn còn thanh toán được: thanh nhắc hạn giữ ghế + nút trả tiền ngay bên dưới thẻ
    if (booking->payable_order[0] != '\0') {
        GtkWidget *pay_bar = box_new(GTK_ORIENTATION_HORIZONTAL, 10, "booking-pay-bar");
        char until[48], amount[48];
        cc_format_money(booking->payable_amount, amount, sizeof(amount));
        format_clock(booking->payable_expires_at, "Giữ ghế đến %H:%M", until, sizeof(until));
        GtkWidget *until_label = text_label(until, "small error-text strong");
        gtk_widget_set_valign(until_label, GTK_ALIGN_CENTER);
        pack_fill(pay_bar, until_label);
        char *text = g_strdup_printf("Thanh toán %s", amount);
        GtkWidget *pay = action_button(text, "primary", G_CALLBACK(on_pay_clicked), NULL);
        g_free(text);
        g_object_set_data_full(G_OBJECT(pay), "order", g_strdup(booking->payable_order), g_free);
        pack(pay_bar, pay);
        pack(wrapper, pay_bar);
    }

    pack(booking_list, wrapper);
}

static void update_filter_counts(void) {
    int counts[BOOKING_FILTER_COUNT] = { 0 };
    for (size_t i = 0; i < booking_count; i++) {
        counts[BOOKING_FILTER_ALL]++;
        if (is_paid_booking(&bookings[i])) counts[BOOKING_FILTER_PAID]++;
        else if (is_pending_booking(&bookings[i])) counts[BOOKING_FILTER_PENDING]++;
        else counts[BOOKING_FILTER_CLOSED]++;
    }
    for (int i = 0; i < BOOKING_FILTER_COUNT; i++) {
        char text[16];
        snprintf(text, sizeof(text), "%d", counts[i]);
        gtk_label_set_text(GTK_LABEL(filter_counts[i]), text);
    }
    char *summary = booking_count == 0
        ? g_strdup("Quản lý mã đặt chỗ, vé điện tử và trạng thái thanh toán của bạn")
        : g_strdup_printf("%zu mã đặt chỗ · %d đã thanh toán · %d chờ thanh toán",
                          booking_count, counts[BOOKING_FILTER_PAID], counts[BOOKING_FILTER_PENDING]);
    gtk_label_set_text(GTK_LABEL(hero_subtitle), summary);
    g_free(summary);
}

static void render_booking_list(void) {
    clear_children(booking_list);
    size_t shown = 0;
    for (size_t i = 0; i < booking_count; i++) {
        if (booking_matches_filter(&bookings[i], active_filter)) {
            add_booking_card(&bookings[i]);
            shown++;
        }
    }
    if (booking_count == 0) {
        GtkWidget *empty = empty_state("ticket-duotone", "Chưa có đơn đặt chỗ nào",
                                       "Các chuyến bay bạn đặt sẽ hiển thị gọn gàng tại đây.");
        GtkWidget *cta = action_button("Tìm chuyến bay ngay", "primary", G_CALLBACK(on_new_flight_clicked), NULL);
        gtk_widget_set_halign(cta, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_bottom(cta, 20);
        pack(empty, cta);
        pack(booking_list, empty);
    }
    else if (shown == 0) {
        pack(booking_list, empty_state("ticket-duotone", "Không có đơn ở mục này",
                                       "Chọn mục Tất cả để xem toàn bộ đặt chỗ của bạn."));
    }
    gtk_widget_show_all(booking_list);
}

static void bookings_done(const cc_response_t *response, gpointer data) {
    if (GPOINTER_TO_INT(data) != bookings_serial || report_error(response)) return;
    booking_count = 0;
    for (size_t i = 0; i < response->row_count && booking_count < MAX_BOOKING_ROWS; i++) {
        booking_row_t *row = &bookings[booking_count++];
        memset(row, 0, sizeof(*row));
        g_strlcpy(row->code, cc_row_field(response, i, 0), sizeof(row->code));
        row->is_round_trip = strcmp(cc_row_field(response, i, 1), "ROUND_TRIP") == 0;
        row->created_at = g_ascii_strtoll(cc_row_field(response, i, 2), NULL, 10);
        g_strlcpy(row->origin, cc_row_field(response, i, 3), sizeof(row->origin));
        g_strlcpy(row->destination, cc_row_field(response, i, 4), sizeof(row->destination));
        row->depart_at = g_ascii_strtoll(cc_row_field(response, i, 5), NULL, 10);
        g_strlcpy(row->status, cc_row_field(response, i, 6), sizeof(row->status));
        g_strlcpy(row->payable_order, cc_row_field(response, i, 7), sizeof(row->payable_order));
        g_strlcpy(row->payable_amount, cc_row_field(response, i, 8), sizeof(row->payable_amount));
        row->payable_expires_at = g_ascii_strtoll(cc_row_field(response, i, 9), NULL, 10);
        g_strlcpy(row->contact_email, cc_row_field(response, i, 10), sizeof(row->contact_email));
        g_strlcpy(row->contact_phone, cc_row_field(response, i, 11), sizeof(row->contact_phone));
    }

    update_filter_counts();
    const booking_row_t *selected = find_booking(selected_code);
    if (selected == NULL || !booking_matches_filter(selected, active_filter)) {
        selected_code[0] = '\0';
        for (size_t i = 0; i < booking_count; i++) {
            if (booking_matches_filter(&bookings[i], active_filter)) {
                g_strlcpy(selected_code, bookings[i].code, sizeof(selected_code));
                break;
            }
        }
    }
    render_booking_list();
    load_tickets();
}

void refresh_bookings(void) {
    // Tin PUSH và phản hồi thường tới sát nhau; chỉ lần hỏi cuối cùng được vẽ
    bookings_serial++;
    request_async(bookings_done, GINT_TO_POINTER(bookings_serial), "BOOKINGS", NULL);
}

void select_booking(const char *code) {
    if (code[0] != '\0') {
        g_strlcpy(selected_code, code, sizeof(selected_code));
        active_filter = BOOKING_FILTER_ALL;
        for (int i = 0; i < BOOKING_FILTER_COUNT; i++) {
            set_class(filter_buttons[i], "active", i == (int)active_filter);
        }
    }
    show_page("orders");
    refresh_bookings();
}

// ---------- Chi tiết vé ----------

static void save_ticket(const cc_response_t *response) {
    GtkWidget *chooser = gtk_file_chooser_dialog_new("Lưu vé", GTK_WINDOW(app.window), GTK_FILE_CHOOSER_ACTION_SAVE,
                                                     "Hủy", GTK_RESPONSE_CANCEL, "Lưu", GTK_RESPONSE_ACCEPT, NULL);
    char *name = g_strdup_printf("ve-%s.html", cc_field(response, 0));
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(chooser), name);
    g_free(name);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(chooser), TRUE);
    if (gtk_dialog_run(GTK_DIALOG(chooser)) == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(chooser));
        if (cc_export_ticket(response, path) == 0) show_toast("Đã lưu vé. Mở bằng trình duyệt rồi nhấn Ctrl+P để in.", false);
        else show_toast("Không ghi được file, hãy chọn thư mục khác", true);
        g_free(path);
    }
    gtk_widget_destroy(chooser);
}

static const char *ticket_status_name(const char *status) {
    if (strcmp(status, "ISSUED") == 0) return "Còn hiệu lực";
    if (strcmp(status, "CANCEL_REQUESTED") == 0) return "Đã hủy, chờ hoàn tiền";
    if (strcmp(status, "REFUNDING") == 0) return "Đã hủy, đang hoàn tiền";
    if (strcmp(status, "REFUNDED") == 0) return "Đã hủy, đã hoàn tiền";
    if (strcmp(status, "REFUND_REJECTED") == 0) return "Đã hủy, bị từ chối hoàn tiền";
    if (strcmp(status, "EXCHANGED") == 0) return "Đã đổi sang vé khác";
    return status;
}

static GtkWidget *airport_column(const char *code) {
    GtkWidget *box = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
    gtk_widget_set_size_request(box, 130, -1);
    pack(box, add_class(gtk_label_new(code), "airport"));
    pack(box, add_class(gtk_label_new(city_name(code)), "muted"));
    return box;
}

// Vé điện tử: phần đầu màu, hành trình, ô thông tin, đường xé và phần cuối. facts là các cặp nhãn và giá trị, xếp
// columns cặp một hàng. foot nhận hộp ngang dưới đường xé để nơi gọi đặt nút.
static GtkWidget *ticket_view(const char *number, const char *flight, const char *status, const char *from, const char *to,
                              gint64 depart_at, const char *const facts[][2], size_t fact_count, size_t columns, GtkWidget **foot) {
    bool is_issued = strcmp(status, "ISSUED") == 0;
    GtkWidget *ticket = box_new(GTK_ORIENTATION_VERTICAL, 0, "ticket");
    GtkWidget *head = box_new(GTK_ORIENTATION_HORIZONTAL, 14, is_issued ? "ticket-head" : "ticket-head off");
    GtkWidget *names = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
    pack(names, text_label("Vé điện tử", "caption"));
    pack(names, text_label(number, "h2"));
    pack_fill(head, names);
    pack(head, pill(ticket_status_name(status), is_issued ? "ok" : NULL));
    pack(ticket, head);

    GtkWidget *body = box_new(GTK_ORIENTATION_VERTICAL, 16, "ticket-body");
    GtkWidget *route = box_new(GTK_ORIENTATION_HORIZONTAL, 14, NULL);
    pack(route, airport_column(from));
    char day[48];
    format_day(depart_at, day, sizeof(day));
    pack_fill(route, flight_path(flight, day, "strong small"));
    pack(route, airport_column(to));
    pack(body, route);
    GtkWidget *grid = add_class(gtk_grid_new(), "facts");
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), columns < fact_count);   // một hàng thì để cột co theo chữ
    gtk_grid_set_column_spacing(GTK_GRID(grid), 18);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 14);
    for (size_t i = 0; i < fact_count; i++) {
        GtkWidget *fact = box_new(GTK_ORIENTATION_VERTICAL, 2, NULL);
        gtk_widget_set_hexpand(fact, TRUE);
        pack(fact, text_label(facts[i][0], "caption"));
        pack(fact, text_label(facts[i][1], "strong"));
        gtk_grid_attach(GTK_GRID(grid), fact, (int)(i % columns), (int)(i / columns), 1, 1);
    }
    pack(body, grid);
    pack(ticket, body);

    GtkWidget *tear_row = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    GtkWidget *tear = box_new(GTK_ORIENTATION_HORIZONTAL, 0, "tear");
    gtk_widget_set_valign(tear, GTK_ALIGN_CENTER);
    pack(tear_row, box_new(GTK_ORIENTATION_HORIZONTAL, 0, "notch left"));
    pack_fill(tear_row, tear);
    pack(tear_row, box_new(GTK_ORIENTATION_HORIZONTAL, 0, "notch right"));
    pack(ticket, tear_row);
    *foot = box_new(GTK_ORIENTATION_HORIZONTAL, 10, "ticket-body");
    pack(ticket, *foot);
    return ticket;
}

static void ticket_detail_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    char depart[48], arrive[48], price[48];
    cc_format_time(cc_field(response, 8), depart, sizeof(depart));
    cc_format_time(cc_field(response, 9), arrive, sizeof(arrive));
    cc_format_money(cc_field(response, 12), price, sizeof(price));
    char *flight = g_strdup_printf("%s, %s", cc_field(response, 5), cc_field(response, 4));
    char *seat = g_strdup_printf("%s, %s", cc_field(response, 10), seat_class_name(cc_field(response, 11)));
    const char *const facts[][2] = {
        { "Hành khách", cc_field(response, 2) }, { "Số giấy tờ", cc_field(response, 3) }, { "Khởi hành", depart },
        { "Đến nơi", arrive }, { "Ghế", seat }, { "Mã đặt chỗ", cc_field(response, 1) },
    };
    GtkWidget *dialog = gtk_dialog_new_with_buttons("Vé điện tử", GTK_WINDOW(app.window), GTK_DIALOG_MODAL,
                                                    "Lưu để in", GTK_RESPONSE_ACCEPT, "Đóng", GTK_RESPONSE_CLOSE, NULL);
    GtkWidget *foot;
    GtkWidget *view = ticket_view(cc_field(response, 0), flight, cc_field(response, 13), cc_field(response, 6), cc_field(response, 7),
                                  g_ascii_strtoll(cc_field(response, 8), NULL, 10), facts, G_N_ELEMENTS(facts), 2, &foot);
    pack_fill(foot, text_label("Giá vé", "muted"));
    pack(foot, text_label(price, "price"));
    gtk_widget_set_size_request(view, 560, -1);
    gtk_container_set_border_width(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), 18);
    pack(gtk_dialog_get_content_area(GTK_DIALOG(dialog)), view);
    gtk_widget_show_all(dialog);
    int answer = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (answer == GTK_RESPONSE_ACCEPT) save_ticket(response);
    g_free(flight);
    g_free(seat);
}

// ---------- Hủy vé ----------

static void cancel_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    char refund[48];
    cc_format_money(cc_field(response, 1), refund, sizeof(refund));
    bool is_waiting = strcmp(cc_field(response, 0), "CANCEL_REQUESTED") == 0;
    char *text = g_strdup_printf(is_waiting ? "Đã hủy vé, đang gửi yêu cầu hoàn %s sang VNPAY" : "Đã hủy vé, hoàn %s", refund);
    show_toast(text, false);
    g_free(text);
    refresh_bookings();
}

static void cancel_quote_done(const cc_response_t *response, gpointer data) {
    char *ticket = data;
    if (!report_error(response)) {
        char fee[48], refund[48];
        cc_format_money(cc_field(response, 0), fee, sizeof(fee));
        cc_format_money(cc_field(response, 1), refund, sizeof(refund));
        char *text = g_strdup_printf("Hủy vé %s?\n\nPhí hủy: %s\nSố tiền được hoàn: %s", ticket, fee, refund);
        if (confirm(text, "Hủy vé")) request_async(cancel_done, NULL, "CANCEL", ticket, NULL);
        g_free(text);
    }
    g_free(ticket);
}

// ---------- Đổi vé: tìm chuyến khác cùng tuyến rồi chọn ----------

typedef struct {
    char ticket[24];
    char from[8], to[8];
    GtkWidget *dialog, *picker, *seat_class, *list;
    int serial;
    flight_t chosen;
} change_t;

static change_t change;            // hộp thoại là modal nên chỉ có một lần đổi vé tại một thời điểm

typedef struct {
    char ticket[24], flight[24], number[16], seat_class[12];
    gint64 depart_at;
} change_request_t;

static void change_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    refresh_bookings();
    if (strcmp(cc_text(response), "PAYMENT_REQUIRED") == 0) {
        open_payment(cc_field(response, 0));
    }
    else {
        show_toast("Đã đổi vé, vé mới đã được cấp", false);
    }
}

static void change_quote_done(const cc_response_t *response, gpointer data) {
    change_request_t *request = data;
    if (!report_error(response)) {
        char fee[48], difference[48], total[48], depart[48];
        cc_format_money(cc_field(response, 0), fee, sizeof(fee));
        cc_format_money(cc_field(response, 1), difference, sizeof(difference));
        cc_format_money(cc_field(response, 2), total, sizeof(total));
        format_clock(request->depart_at, "%H:%M ngày %d/%m/%Y", depart, sizeof(depart));
        char *text = g_strdup_printf("Đổi sang chuyến %s, %s?\n\nPhí đổi: %s\nChênh lệch giá vé: %s\nTổng phải trả: %s",
                                     request->number, depart, fee, difference, total);
        if (confirm(text, "Đổi vé")) {
            request_async(change_done, NULL, "CHANGE", request->ticket, request->flight, request->seat_class, "", NULL);
        }
        g_free(text);
    }
    g_free(request);
}

static void on_change_flight_chosen(GtkWidget *button, gpointer data) {
    (void)data;
    change.chosen = *button_flight(button);
    gtk_dialog_response(GTK_DIALOG(change.dialog), GTK_RESPONSE_ACCEPT);
}

static void change_flights_done(const cc_response_t *response, gpointer data) {
    if (change.dialog == NULL || GPOINTER_TO_INT(data) != change.serial) return;   // hộp thoại đã đóng hoặc đã đổi ngày
    clear_children(change.list);
    if (report_error(response)) return;
    if (response->row_count == 0) {
        pack(change.list, empty_state("airplane-tilt-duotone", "Không có chuyến trong ngày này", "Hãy chọn ngày khác."));
    }
    for (size_t i = 0; i < response->row_count; i++) {
        flight_t flight;
        if (flight_from_row(response, i, &flight)) {
            pack(change.list, flight_card(&flight, "Chọn", G_CALLBACK(on_change_flight_chosen), NULL));
        }
    }
    gtk_widget_show_all(change.list);
}

static void load_change_flights(void) {
    GDate date = date_picker_get(change.picker);
    char date_text[16];
    format_iso_date(&date, date_text, sizeof(date_text));
    change.serial++;
    request_async(change_flights_done, GINT_TO_POINTER(change.serial), "SEARCH", change.from, change.to, date_text, "", "1",
                  combo_text(change.seat_class), "DEPART", "", NULL);
}

static void on_change_date(GtkWidget *picker, gpointer data) {
    (void)picker; (void)data;
    load_change_flights();
}

static void on_change_class(GtkComboBox *combo, gpointer data) {
    (void)combo; (void)data;
    load_change_flights();
}

static void open_change_dialog(const char *ticket, const char *from, const char *to, const char *seat_class, gint64 depart_at) {
    g_strlcpy(change.ticket, ticket, sizeof(change.ticket));
    g_strlcpy(change.from, from, sizeof(change.from));
    g_strlcpy(change.to, to, sizeof(change.to));
    change.dialog = gtk_dialog_new_with_buttons("Đổi vé", GTK_WINDOW(app.window), GTK_DIALOG_MODAL, "Đóng", GTK_RESPONSE_CLOSE, NULL);
    gtk_window_set_default_size(GTK_WINDOW(change.dialog), 1020, 620);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(change.dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 14);
    gtk_box_set_spacing(GTK_BOX(area), 12);

    char *title = g_strdup_printf("%s → %s, vé %s", city_name(from), city_name(to), ticket);
    pack(area, text_label(title, "h2"));
    g_free(title);
    GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    change.picker = date_picker_new(on_change_date, NULL);
    GDate date = vietnam_date(depart_at);
    date_picker_set(change.picker, &date);
    pack(row, field("Ngày bay mới", change.picker));
    change.seat_class = class_combo_new();
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(change.seat_class), seat_class);
    gtk_widget_set_sensitive(change.seat_class, strcmp(seat_class, "ECONOMY") == 0);   // không được đổi xuống hạng thấp hơn
    g_signal_connect(change.seat_class, "changed", G_CALLBACK(on_change_class), NULL);
    pack(row, field("Hạng ghế mới", change.seat_class));
    pack(area, row);
    change.list = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    pack_fill(area, scrolled(change.list));
    gtk_widget_show_all(change.dialog);
    load_change_flights();

    int answer = gtk_dialog_run(GTK_DIALOG(change.dialog));
    change_request_t *request = NULL;
    if (answer == GTK_RESPONSE_ACCEPT) {
        request = g_new0(change_request_t, 1);
        g_strlcpy(request->ticket, change.ticket, sizeof(request->ticket));
        g_strlcpy(request->flight, change.chosen.id, sizeof(request->flight));
        g_strlcpy(request->number, change.chosen.number, sizeof(request->number));
        g_strlcpy(request->seat_class, combo_text(change.seat_class), sizeof(request->seat_class));
        request->depart_at = change.chosen.depart_at;
    }
    gtk_widget_destroy(change.dialog);
    change.dialog = NULL;
    if (request != NULL) {
        request_async(change_quote_done, request, "CHANGE_QUOTE", request->ticket, request->flight, request->seat_class, NULL);
    }
}

// ---------- Danh sách vé ----------

typedef struct {
    char number[24], from[8], to[8], seat_class[12];
    gint64 depart_at;
} ticket_t;

static void on_detail_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    const ticket_t *ticket = g_object_get_data(G_OBJECT(button), "ticket");
    request_async(ticket_detail_done, NULL, "TICKET", ticket->number, NULL);
}

static void on_cancel_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    const ticket_t *ticket = g_object_get_data(G_OBJECT(button), "ticket");
    request_async(cancel_quote_done, g_strdup(ticket->number), "CANCEL_QUOTE", ticket->number, NULL);
}

static void on_change_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    ticket_t ticket = *(const ticket_t *)g_object_get_data(G_OBJECT(button), "ticket");   // nút có thể bị vẽ lại khi hộp thoại mở
    open_change_dialog(ticket.number, ticket.from, ticket.to, ticket.seat_class, ticket.depart_at);
}

static void add_ticket_action(GtkWidget *box, const char *text, const char *style, GCallback callback, const ticket_t *ticket) {
    GtkWidget *button = action_button(text, style, callback, NULL);
    ticket_t *copy = g_new(ticket_t, 1);
    *copy = *ticket;
    g_object_set_data_full(G_OBJECT(button), "ticket", copy, g_free);
    pack(box, button);
}

// Cột: <số vé>|<họ tên>|<số hiệu>|<from>|<to>|<giờ đi>|<ghế>|<hạng>|<trạng thái>|<giá>
static void add_ticket_card(const cc_response_t *response, size_t row) {
    ticket_t ticket;
    memset(&ticket, 0, sizeof(ticket));
    g_strlcpy(ticket.number, cc_row_field(response, row, 0), sizeof(ticket.number));
    g_strlcpy(ticket.from, cc_row_field(response, row, 3), sizeof(ticket.from));
    g_strlcpy(ticket.to, cc_row_field(response, row, 4), sizeof(ticket.to));
    ticket.depart_at = g_ascii_strtoll(cc_row_field(response, row, 5), NULL, 10);
    g_strlcpy(ticket.seat_class, cc_row_field(response, row, 7), sizeof(ticket.seat_class));

    char price[48], clock_text[16];
    cc_format_money(cc_row_field(response, row, 9), price, sizeof(price));
    format_clock(ticket.depart_at, "%H:%M", clock_text, sizeof(clock_text));
    const char *const facts[][2] = {
        { "Hành khách", cc_row_field(response, row, 1) }, { "Khởi hành", clock_text }, { "Ghế", cc_row_field(response, row, 6) },
        { "Hạng", seat_class_name(ticket.seat_class) }, { "Giá vé", price },
    };
    bool is_issued = strcmp(cc_row_field(response, row, 8), "ISSUED") == 0;
    GtkWidget *foot;
    GtkWidget *view = ticket_view(ticket.number, cc_row_field(response, row, 2), cc_row_field(response, row, 8), ticket.from, ticket.to,
                                  ticket.depart_at, facts, G_N_ELEMENTS(facts), G_N_ELEMENTS(facts), &foot);
    add_ticket_action(foot, "Xem và in vé", "plain", G_CALLBACK(on_detail_clicked), &ticket);
    if (is_issued) {
        add_ticket_action(foot, "Đổi chuyến", "plain", G_CALLBACK(on_change_clicked), &ticket);
        add_ticket_action(foot, "Hủy vé", "danger", G_CALLBACK(on_cancel_clicked), &ticket);
    }
    pack(ticket_list, view);
}

static void contact_update_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    show_toast("Đã cập nhật thông tin liên hệ của đặt chỗ", false);
    refresh_bookings();
}

static void on_edit_contact_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    const booking_row_t *booking = find_booking(selected_code);
    if (booking == NULL) return;

    char *title = g_strdup_printf("Liên hệ đặt chỗ %s", booking->code);
    GtkWidget *dialog = gtk_dialog_new_with_buttons(title, GTK_WINDOW(app.window), GTK_DIALOG_MODAL,
                                                    "Hủy", GTK_RESPONSE_CANCEL, "Lưu", GTK_RESPONSE_ACCEPT, NULL);
    g_free(title);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 16);
    gtk_box_set_spacing(GTK_BOX(area), 12);

    GtkWidget *email_in = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(email_in), booking->contact_email);
    gtk_widget_set_size_request(email_in, 320, -1);
    GtkWidget *phone_in = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(phone_in), booking->contact_phone);
    gtk_entry_set_input_purpose(GTK_ENTRY(phone_in), GTK_INPUT_PURPOSE_PHONE);

    pack(area, field("Email liên hệ *", email_in));
    pack(area, field("Số điện thoại liên hệ *", phone_in));
    pack(area, wrap_label("Thay đổi áp dụng cho các email vé và thông báo chuyến bay gửi về sau.", "small muted"));
    gtk_widget_show_all(dialog);

    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char email[EMAIL_SIZE], phone[64];
        g_strlcpy(email, entry_text(email_in), sizeof(email));
        size_t length = 0;
        for (const char *p = entry_text(phone_in); *p != '\0' && length + 1 < sizeof(phone); p++) {
            if (strchr(" .-", *p) == NULL) phone[length++] = *p;
        }
        phone[length] = '\0';
        request_async(contact_update_done, NULL, "BOOKING_CONTACT", booking->code, email, phone, NULL);
    }
    gtk_widget_destroy(dialog);
}

static void update_detail_banner(const booking_row_t *booking) {
    if (booking == NULL) {
        gtk_widget_hide(detail_banner);
        return;
    }
    set_city_cover_class(detail_cover, booking->destination);
    char *route = g_strdup_printf("%s %s %s", city_name(booking->origin), booking->is_round_trip ? "⇄" : "→",
                                  city_name(booking->destination));
    gtk_label_set_text(GTK_LABEL(detail_route_label), route);
    g_free(route);

    char depart[64];
    format_clock(booking->depart_at, "Khởi hành %H:%M, %d/%m/%Y", depart, sizeof(depart));
    char *sub = g_strdup_printf("%s · %s", depart, booking->is_round_trip ? "Khứ hồi" : "Một chiều");
    gtk_label_set_text(GTK_LABEL(detail_date_label), sub);
    g_free(sub);

    gtk_label_set_text(GTK_LABEL(detail_code_label), booking->code);

    clear_children(detail_pill_box);
    pack(detail_pill_box, order_pill(booking->status, booking->payable_order[0] != '\0'));
    gtk_widget_show_all(detail_pill_box);

    clear_children(detail_meta_row);
    char created[48];
    format_clock(booking->created_at, "Đặt lúc %H:%M, %d/%m/%Y", created, sizeof(created));
    char *meta_text = booking->contact_email[0] != '\0'
        ? g_strdup_printf("%s · Liên hệ: %s%s%s", created, booking->contact_email,
                          booking->contact_phone[0] != '\0' ? " · " : "", booking->contact_phone)
        : g_strdup(created);
    GtkWidget *created_label = text_label(meta_text, "small muted");
    g_free(meta_text);
    gtk_widget_set_valign(created_label, GTK_ALIGN_CENTER);
    pack_fill(detail_meta_row, created_label);
    pack(detail_meta_row, action_button("Sửa liên hệ", "plain", G_CALLBACK(on_edit_contact_clicked), NULL));
    if (booking->payable_order[0] != '\0') {
        char amount[48];
        cc_format_money(booking->payable_amount, amount, sizeof(amount));
        char *text = g_strdup_printf("Thanh toán %s", amount);
        GtkWidget *pay = action_button(text, "primary", G_CALLBACK(on_pay_clicked), NULL);
        g_free(text);
        g_object_set_data_full(G_OBJECT(pay), "order", g_strdup(booking->payable_order), g_free);
        pack(detail_meta_row, pay);
    }
    gtk_widget_show_all(detail_meta_row);
    gtk_widget_show(detail_banner);
}

static void tickets_done(const cc_response_t *response, gpointer data) {
    if (GPOINTER_TO_INT(data) != tickets_serial || report_error(response)) return;
    clear_children(ticket_list);
    const booking_row_t *booking = find_booking(selected_code);
    if (response->row_count == 0) {
        gtk_label_set_text(GTK_LABEL(tickets_section_title), "Vé điện tử");
        if (booking != NULL && booking->payable_order[0] != '\0') {
            GtkWidget *empty = empty_state("clock-duotone", "Đơn đang chờ thanh toán",
                                           "Hoàn tất thanh toán qua VNPAY trước khi hết hạn giữ ghế để nhận vé điện tử.");
            char amount[48];
            cc_format_money(booking->payable_amount, amount, sizeof(amount));
            char *text = g_strdup_printf("Thanh toán %s", amount);
            GtkWidget *pay = action_button(text, "primary", G_CALLBACK(on_pay_clicked), NULL);
            g_free(text);
            g_object_set_data_full(G_OBJECT(pay), "order", g_strdup(booking->payable_order), g_free);
            gtk_widget_set_halign(pay, GTK_ALIGN_CENTER);
            gtk_widget_set_margin_bottom(pay, 20);
            pack(empty, pay);
            pack(ticket_list, empty);
        }
        else if (booking != NULL && is_pending_booking(booking)) {
            pack(ticket_list, empty_state("clock-duotone", "Đang chờ VNPAY xác nhận",
                                          "Vé điện tử sẽ xuất hiện ngay khi giao dịch được xác nhận."));
        }
        else {
            GtkWidget *empty = empty_state("airplane-tilt-duotone", "Đơn này chưa được cấp vé",
                                           "Đơn đã hết hạn giữ ghế hoặc thanh toán không thành công. Bạn có thể đặt lại chuyến mới.");
            GtkWidget *cta = action_button("Tìm chuyến bay mới", "primary", G_CALLBACK(on_new_flight_clicked), NULL);
            gtk_widget_set_halign(cta, GTK_ALIGN_CENTER);
            gtk_widget_set_margin_bottom(cta, 20);
            pack(empty, cta);
            pack(ticket_list, empty);
        }
    }
    else {
        char *title = g_strdup_printf("Vé điện tử (%zu)", response->row_count);
        gtk_label_set_text(GTK_LABEL(tickets_section_title), title);
        g_free(title);
        for (size_t i = 0; i < response->row_count; i++) add_ticket_card(response, i);
    }
    gtk_widget_show_all(ticket_list);
}

static void load_tickets(void) {
    tickets_serial++;
    const booking_row_t *booking = find_booking(selected_code);
    update_detail_banner(booking);
    if (selected_code[0] == '\0') {
        clear_children(ticket_list);
        gtk_label_set_text(GTK_LABEL(tickets_section_title), "");
        return;
    }
    gtk_label_set_text(GTK_LABEL(tickets_section_title), "Vé điện tử");
    request_async(tickets_done, GINT_TO_POINTER(tickets_serial), "TICKETS", selected_code, NULL);
}

static GtkWidget *build_filter_bar(void) {
    static const char *const LABELS[BOOKING_FILTER_COUNT] = {
        "Tất cả", "Đã thanh toán", "Chờ thanh toán", "Hết hạn / Lỗi"
    };
    GtkWidget *bar = box_new(GTK_ORIENTATION_HORIZONTAL, 4, "filter-bar");
    for (int i = 0; i < BOOKING_FILTER_COUNT; i++) {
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

static GtkWidget *build_detail_banner(void) {
    detail_banner = box_new(GTK_ORIENTATION_VERTICAL, 0, "detail-banner");

    detail_cover = box_new(GTK_ORIENTATION_VERTICAL, 8, "detail-cover");
    GtkWidget *top = box_new(GTK_ORIENTATION_HORIZONTAL, 10, NULL);
    GtkWidget *code_box = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
    pack(code_box, text_label("Mã đặt chỗ", "detail-cover-sub"));
    detail_code_label = text_label("", "page-hero-stat");
    gtk_label_set_selectable(GTK_LABEL(detail_code_label), TRUE);
    gtk_widget_set_can_focus(detail_code_label, FALSE);
    pack(code_box, detail_code_label);
    pack_fill(top, code_box);
    detail_pill_box = box_new(GTK_ORIENTATION_HORIZONTAL, 0, NULL);
    pack(top, detail_pill_box);
    pack(detail_cover, top);

    detail_route_label = text_label("", "h1");
    detail_date_label = text_label("", "detail-cover-sub");
    pack(detail_cover, detail_route_label);
    pack(detail_cover, detail_date_label);
    pack(detail_banner, detail_cover);

    detail_meta_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, "detail-meta");
    pack(detail_banner, detail_meta_row);

    gtk_widget_show_all(detail_banner);
    gtk_widget_set_no_show_all(detail_banner, TRUE);
    gtk_widget_hide(detail_banner);
    return detail_banner;
}

GtkWidget *build_tickets_page(void) {
    GtkWidget *page = box_new(GTK_ORIENTATION_VERTICAL, 0, "page");

    GtkWidget *new_btn = action_button("+ Đặt chuyến mới", "hero-btn accent", G_CALLBACK(on_new_flight_clicked), NULL);
    pack(page, page_hero("Đơn của tôi", "Quản lý mã đặt chỗ, vé điện tử và trạng thái thanh toán của bạn",
                         1188, G_CALLBACK(on_page_back), new_btn, &hero_subtitle));

    GtkWidget *body = box_new(GTK_ORIENTATION_VERTICAL, 18, "padded");
    pack(body, build_filter_bar());

    GtkWidget *columns = box_new(GTK_ORIENTATION_HORIZONTAL, 24, NULL);

    GtkWidget *left = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    gtk_widget_set_size_request(left, 370, -1);
    pack(left, text_label("Danh sách đặt chỗ", "caption"));
    booking_list = box_new(GTK_ORIENTATION_VERTICAL, 10, NULL);
    pack(left, booking_list);
    pack(columns, left);

    GtkWidget *right = box_new(GTK_ORIENTATION_VERTICAL, 14, NULL);
    pack(right, build_detail_banner());
    tickets_section_title = text_label("", "h2");
    pack(right, tickets_section_title);
    ticket_list = box_new(GTK_ORIENTATION_VERTICAL, 12, NULL);
    pack(right, ticket_list);
    pack_fill(columns, right);

    stack_when_narrow(columns, false);
    pack(body, columns);
    pack(page, clamp_new(body, 1188));
    return scrolled(page);
}
