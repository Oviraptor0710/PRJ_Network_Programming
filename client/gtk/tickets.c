#include "app.h"
#include "tickets_internal.h"
#include <string.h>

// ---------- Đơn của tôi: danh sách đặt chỗ, bộ lọc trạng thái, chi tiết đơn đang chọn ----------
// Khung vé ở ticket_card.c, hủy và đổi vé ở ticket_change.c.

#define MAX_BOOKING_ROWS 200

typedef enum {
    BOOKING_FILTER_ALL = 0,
    BOOKING_FILTER_PAID,
    BOOKING_FILTER_PENDING,
    BOOKING_FILTER_CANCELLED,
    BOOKING_FILTER_CLOSED,
    BOOKING_FILTER_COUNT
} booking_filter_t;

static GtkWidget *hero_subtitle, *booking_list, *ticket_list, *tickets_section_title;
static GtkWidget *detail_banner, *detail_cover, *detail_route_label, *detail_date_label, *detail_code_label, *detail_pill_box;
static GtkWidget *detail_meta_row, *hold_strip;
static GtkWidget *filter_buttons[BOOKING_FILTER_COUNT], *filter_counts[BOOKING_FILTER_COUNT];

static booking_row_t bookings[MAX_BOOKING_ROWS];
static size_t booking_count;
static booking_filter_t active_filter = BOOKING_FILTER_ALL;
static char selected_code[16];     // mã đặt chỗ đang xem
static int bookings_serial, tickets_serial;

static void load_tickets(void);
static void render_booking_list(void);

static void on_new_flight_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    show_home();
}

static bool is_pending_booking(const booking_row_t *booking) {
    return booking->payable_order[0] != '\0'
        || strcmp(booking->status, "VERIFYING") == 0
        || strcmp(booking->status, "PENDING_PAYMENT") == 0;
}

// Mọi vé đều đã hủy. Hủy một phần thì đặt chỗ vẫn còn vé để bay nên vẫn tính là đã thanh toán.
static bool is_cancelled_booking(const booking_row_t *booking) {
    if (is_pending_booking(booking)) return false;
    if (booking->ticket_count == 0) return strcmp(booking->status, "CANCELLED") == 0;     // khách tự hủy lúc còn giữ ghế
    return booking->cancelled_ticket_count == booking->ticket_count;
}

static bool is_paid_booking(const booking_row_t *booking) {
    return !is_pending_booking(booking) && !is_cancelled_booking(booking)
        && (strcmp(booking->status, "PAID") == 0 || booking->ticket_count > 0);   // đơn đổi vé hết hạn thì vé cũ vẫn còn
}

static bool booking_matches_filter(const booking_row_t *booking, booking_filter_t filter) {
    if (filter == BOOKING_FILTER_ALL) return true;
    if (filter == BOOKING_FILTER_PAID) return is_paid_booking(booking);
    if (filter == BOOKING_FILTER_PENDING) return is_pending_booking(booking);
    if (filter == BOOKING_FILTER_CANCELLED) return is_cancelled_booking(booking);
    return !is_paid_booking(booking) && !is_pending_booking(booking) && !is_cancelled_booking(booking);
}

static const booking_row_t *find_booking(const char *code) {
    if (code[0] == '\0') return NULL;
    for (size_t i = 0; i < booking_count; i++) {
        if (strcmp(bookings[i].code, code) == 0) return &bookings[i];
    }
    return NULL;
}

int pending_booking_count(void) {
    int count = 0;
    for (size_t i = 0; i < booking_count; i++) {
        if (is_pending_booking(&bookings[i])) count++;
    }
    return count;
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

static void on_cancel_order_clicked(GtkWidget *button, gpointer data) {
    // Đơn đổi vé thì đặt chỗ đã có vé từ trước
    cancel_order(g_object_get_data(G_OBJECT(button), "order"), selected_code, GPOINTER_TO_INT(data));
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

static GtkWidget *order_pill(const booking_row_t *booking) {
    const char *status = booking->status;
    if (booking->payable_order[0] != '\0') return pill("Chờ thanh toán", "wait");
    if (is_cancelled_booking(booking)) return pill(booking->ticket_count > 0 ? "Đã hủy" : "Đã hủy giữ ghế", NULL);
    if (is_paid_booking(booking)) {
        if (booking->cancelled_ticket_count == 0) return pill("Đã thanh toán", "ok");
        char text[48];
        snprintf(text, sizeof(text), "Đã hủy %d/%d vé", (int)booking->cancelled_ticket_count, (int)booking->ticket_count);
        return pill(text, "wait");
    }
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
    pack(head, order_pill(booking));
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

    // Đơn còn thanh toán được: nhắc hạn giữ ghế ngay dưới thẻ. Nút trả tiền chỉ có một, ở phần chi tiết bên phải.
    if (booking->payable_order[0] != '\0') {
        GtkWidget *hold_bar = box_new(GTK_ORIENTATION_HORIZONTAL, 10, "booking-pay-bar");
        char until[48];
        format_clock(booking->payable_expires_at, "Giữ ghế đến %H:%M", until, sizeof(until));
        pack(hold_bar, text_label(until, "small error-text strong"));
        pack(wrapper, hold_bar);
    }

    pack(booking_list, wrapper);
}

static void update_filter_counts(void) {
    int counts[BOOKING_FILTER_COUNT] = { 0 };
    for (size_t i = 0; i < booking_count; i++) {
        counts[BOOKING_FILTER_ALL]++;
        if (is_paid_booking(&bookings[i])) counts[BOOKING_FILTER_PAID]++;
        else if (is_pending_booking(&bookings[i])) counts[BOOKING_FILTER_PENDING]++;
        else if (is_cancelled_booking(&bookings[i])) counts[BOOKING_FILTER_CANCELLED]++;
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
        booking_from_row(response, i, &bookings[booking_count++]);
    }

    update_filter_counts();
    show_pending_limit();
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

void open_pending_bookings(void) {
    show_page("orders");
    on_filter_clicked(NULL, GINT_TO_POINTER(BOOKING_FILTER_PENDING));
    refresh_bookings();
}

// ---------- Đơn đang chọn: liên hệ, hành trình và các vé ----------

// Hộp thoại mở cho tới khi server nhận: thông tin sai thì báo ngay dưới ô nhập, người dùng không phải gõ lại từ đầu
typedef struct {
    char code[16];
    GtkWidget *dialog, *email, *phone, *error, *save;      // dialog NULL khi đang đóng
    int serial;
} contact_form_t;

static contact_form_t contact_form;

static void contact_update_done(const cc_response_t *response, gpointer data) {
    bool is_open = contact_form.dialog != NULL && GPOINTER_TO_INT(data) == contact_form.serial;
    if (response->code == 0 || response->code >= 200) {
        if (!is_open) {
            report_error(response);
            return;
        }
        gtk_widget_set_sensitive(contact_form.save, TRUE);
        const char *text = response->code == 0 ? "Mất kết nối tới server, hãy thử lại"
                         : response->code == 200 ? "Email hoặc số điện thoại không đúng" : cc_text(response);
        gtk_label_set_text(GTK_LABEL(contact_form.error), text);
        gtk_widget_show(contact_form.error);
        return;
    }
    if (is_open) gtk_widget_destroy(contact_form.dialog);
    show_toast("Đã cập nhật thông tin liên hệ của đặt chỗ", false);
    refresh_bookings();
}

static void on_contact_response(GtkDialog *dialog, int answer, gpointer data) {
    (void)data;
    if (answer != GTK_RESPONSE_ACCEPT) {
        gtk_widget_destroy(GTK_WIDGET(dialog));
        return;
    }
    if (!gtk_widget_get_sensitive(contact_form.save)) return;      // đang gửi
    char phone[64];
    size_t length = 0;
    for (const char *p = entry_text(contact_form.phone); *p != '\0' && length + 1 < sizeof(phone); p++) {
        if (strchr(" .-", *p) == NULL) phone[length++] = *p;
    }
    phone[length] = '\0';
    gtk_widget_hide(contact_form.error);
    gtk_widget_set_sensitive(contact_form.save, FALSE);
    request_async(contact_update_done, GINT_TO_POINTER(contact_form.serial), "UPDATE_CONTACT", contact_form.code,
                  entry_text(contact_form.email), phone, NULL);
}

static void on_edit_contact_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    const booking_row_t *booking = find_booking(selected_code);
    if (booking == NULL || contact_form.dialog != NULL) return;
    g_strlcpy(contact_form.code, booking->code, sizeof(contact_form.code));
    contact_form.serial++;

    contact_form.dialog = dialog_new("Sửa thông tin liên hệ");
    g_signal_connect(contact_form.dialog, "destroy", G_CALLBACK(gtk_widget_destroyed), &contact_form.dialog);
    g_signal_connect(contact_form.dialog, "response", G_CALLBACK(on_contact_response), NULL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(contact_form.dialog));
    gtk_widget_set_size_request(area, 420, -1);

    char *hint_text = g_strdup_printf("Vé và thông báo về sau của đặt chỗ %s sẽ gửi tới đây. Email đăng nhập không đổi.", booking->code);
    GtkWidget *hint = wrap_label(hint_text, "muted");
    g_free(hint_text);
    gtk_label_set_max_width_chars(GTK_LABEL(hint), 52);
    pack(area, hint);
    contact_form.email = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(contact_form.email), booking->contact_email);
    gtk_entry_set_input_purpose(GTK_ENTRY(contact_form.email), GTK_INPUT_PURPOSE_EMAIL);
    gtk_entry_set_activates_default(GTK_ENTRY(contact_form.email), TRUE);
    pack(area, field("Email liên hệ", contact_form.email));
    contact_form.phone = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(contact_form.phone), booking->contact_phone);
    gtk_entry_set_input_purpose(GTK_ENTRY(contact_form.phone), GTK_INPUT_PURPOSE_PHONE);
    gtk_entry_set_activates_default(GTK_ENTRY(contact_form.phone), TRUE);
    pack(area, field("Số điện thoại liên hệ", contact_form.phone));
    contact_form.error = wrap_label("", "small error-text");
    gtk_widget_set_no_show_all(contact_form.error, TRUE);
    pack(area, contact_form.error);

    dialog_button(contact_form.dialog, "Hủy", GTK_RESPONSE_CANCEL, "plain");
    contact_form.save = dialog_button(contact_form.dialog, "Lưu", GTK_RESPONSE_ACCEPT, "primary");
    gtk_dialog_set_default_response(GTK_DIALOG(contact_form.dialog), GTK_RESPONSE_ACCEPT);
    gtk_widget_show_all(contact_form.dialog);
    gtk_editable_set_position(GTK_EDITABLE(contact_form.email), -1);      // không bôi đen sẵn địa chỉ đang có
}

// Dải vàng dưới ảnh bìa của đơn còn trả tiền được: hạn giữ ghế và nút thanh toán
static void update_hold_strip(const booking_row_t *booking) {
    clear_children(hold_strip);
    bool is_payable = booking != NULL && booking->payable_order[0] != '\0';
    gtk_widget_set_visible(hold_strip, is_payable);
    if (!is_payable) return;
    char until[128], amount[48];
    format_clock(booking->payable_expires_at, booking->ticket_count > 0
                 ? "Giữ ghế của chuyến mới đến %H:%M. Trả phí đổi vé trước giờ này."
                 : "Giữ ghế đến %H:%M. Thanh toán trước giờ này để nhận vé.", until, sizeof(until));
    pack_fill(hold_strip, wrap_label(until, "strong"));
    bool is_change = booking->ticket_count > 0;
    GtkWidget *cancel = action_button(is_change ? "Hủy yêu cầu đổi" : "Hủy giữ ghế", "link", G_CALLBACK(on_cancel_order_clicked),
                                      GINT_TO_POINTER(is_change));
    g_object_set_data_full(G_OBJECT(cancel), "order", g_strdup(booking->payable_order), g_free);
    gtk_widget_set_valign(cancel, GTK_ALIGN_CENTER);
    pack(hold_strip, cancel);
    cc_format_money(booking->payable_amount, amount, sizeof(amount));
    char *text = g_strdup_printf("Thanh toán %s", amount);
    GtkWidget *pay = action_button(text, "primary", G_CALLBACK(on_pay_clicked), NULL);
    g_free(text);
    g_object_set_data_full(G_OBJECT(pay), "order", g_strdup(booking->payable_order), g_free);
    gtk_widget_set_valign(pay, GTK_ALIGN_CENTER);
    pack(hold_strip, pay);
    GList *children = gtk_container_get_children(GTK_CONTAINER(hold_strip));
    for (GList *item = children; item != NULL; item = item->next) gtk_widget_show_all(item->data);
    g_list_free(children);
}

static void update_detail_banner(const booking_row_t *booking) {
    update_hold_strip(booking);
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
    pack(detail_pill_box, order_pill(booking));
    gtk_widget_show_all(detail_pill_box);

    clear_children(detail_meta_row);
    char created[48];
    format_clock(booking->created_at, "Đặt lúc %H:%M, %d/%m/%Y", created, sizeof(created));
    char *meta_text = booking->contact_email[0] != '\0'
        ? g_strdup_printf("%s · Liên hệ: %s%s%s", created, booking->contact_email,
                          booking->contact_phone[0] != '\0' ? " · " : "", booking->contact_phone)
        : g_strdup(created);
    GtkWidget *created_label = wrap_label(meta_text, "small muted");
    g_free(meta_text);
    gtk_widget_set_valign(created_label, GTK_ALIGN_CENTER);
    pack_fill(detail_meta_row, created_label);
    pack(detail_meta_row, action_button("Sửa liên hệ", "plain", G_CALLBACK(on_edit_contact_clicked), NULL));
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
            // Nút trả tiền đã nằm ở dải giữ ghế ngay phía trên
            pack(ticket_list, wrap_label("Vé sẽ hiện ở đây ngay khi thanh toán xong.", "muted"));
        }
        else if (booking != NULL && is_pending_booking(booking)) {
            pack(ticket_list, empty_state("clock-duotone", "Đang chờ VNPAY xác nhận",
                                          "Vé điện tử sẽ xuất hiện ngay khi giao dịch được xác nhận."));
        }
        else {
            GtkWidget *empty = empty_state("airplane-tilt-duotone", "Đơn này chưa được cấp vé",
                                           booking != NULL && is_cancelled_booking(booking)
                                           ? "Bạn đã hủy giữ ghế trước khi thanh toán. Bạn có thể đặt lại chuyến mới."
                                           : "Đơn đã hết hạn giữ ghế hoặc thanh toán không thành công. Bạn có thể đặt lại chuyến mới.");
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
        for (size_t i = 0; i < response->row_count; i++) {
            ticket_row_t ticket;
            ticket_from_row(response, i, &ticket);
            pack(ticket_list, ticket_card(&ticket));
        }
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
    request_async(tickets_done, GINT_TO_POINTER(tickets_serial), "LIST_TICKETS", selected_code, NULL);
}

static GtkWidget *build_filter_bar(void) {
    static const char *const LABELS[BOOKING_FILTER_COUNT] = {
        "Tất cả", "Đã thanh toán", "Chờ thanh toán", "Đã hủy", "Hết hạn / Lỗi"
    };
    GtkWidget *bar = box_new(GTK_ORIENTATION_HORIZONTAL, 4, "filter-bar");
    for (int i = 0; i < BOOKING_FILTER_COUNT; i++) {
        GtkWidget *button = add_class(gtk_button_new(), i == (int)active_filter ? "filter-tab active" : "filter-tab");
        GtkWidget *inside = box_new(GTK_ORIENTATION_HORIZONTAL, 8, NULL);
        pack(inside, text_label(LABELS[i], NULL));
        filter_counts[i] = add_class(gtk_label_new("0"), "tab-count");
        gtk_widget_set_valign(filter_counts[i], GTK_ALIGN_CENTER);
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
    hold_strip = box_new(GTK_ORIENTATION_HORIZONTAL, 12, "strip warn hold");
    gtk_widget_set_no_show_all(hold_strip, TRUE);
    pack(right, hold_strip);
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
