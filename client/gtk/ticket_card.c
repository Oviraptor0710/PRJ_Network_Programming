#include "app.h"
#include "tickets_internal.h"
#include <string.h>

// Vé điện tử: khung vé, hộp thoại chi tiết để lưu và in, thẻ vé có các nút trong "Đơn của tôi"

// ---------- Chi tiết vé ----------

static void save_ticket(const cc_response_t *response, const char *number) {
    GtkWidget *chooser = gtk_file_chooser_dialog_new("Lưu vé", GTK_WINDOW(app.window), GTK_FILE_CHOOSER_ACTION_SAVE,
                                                     "Hủy", GTK_RESPONSE_CANCEL, "Lưu", GTK_RESPONSE_ACCEPT, NULL);
    char *name = g_strdup_printf("ve-%s.html", number);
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
    ticket_detail_t ticket;
    ticket_detail_from_reply(response, &ticket);
    char depart[48], arrive[48], price[48];
    format_clock(ticket.depart_at, "%d/%m/%Y %H:%M", depart, sizeof(depart));
    format_clock(ticket.arrive_at, "%d/%m/%Y %H:%M", arrive, sizeof(arrive));
    cc_format_money(ticket.price, price, sizeof(price));
    char *flight = g_strdup_printf("%s, %s", ticket.flight_number, ticket.airline_name);
    char *seat = g_strdup_printf("%s, %s", ticket.seat, seat_class_name(ticket.seat_class));
    const char *const facts[][2] = {
        { "Hành khách", ticket.passenger }, { "Số giấy tờ", ticket.identity_number }, { "Khởi hành", depart },
        { "Đến nơi", arrive }, { "Ghế", seat }, { "Mã đặt chỗ", ticket.booking_code },
    };
    GtkWidget *dialog = dialog_new("Chi tiết vé");
    dialog_button(dialog, "Đóng", GTK_RESPONSE_CLOSE, "plain");
    dialog_button(dialog, "Lưu để in", GTK_RESPONSE_ACCEPT, "primary");
    GtkWidget *foot;
    GtkWidget *view = ticket_view(ticket.number, flight, ticket.status, ticket.from, ticket.to, ticket.depart_at, facts,
                                  G_N_ELEMENTS(facts), 2, &foot);
    pack_fill(foot, text_label("Giá vé", "muted"));
    pack(foot, text_label(price, "price"));
    gtk_widget_set_size_request(view, 560, -1);
    pack(gtk_dialog_get_content_area(GTK_DIALOG(dialog)), view);
    gtk_widget_show_all(dialog);
    int answer = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    if (answer == GTK_RESPONSE_ACCEPT) save_ticket(response, ticket.number);
    g_free(flight);
    g_free(seat);
}

// ---------- Thẻ vé trong danh sách ----------

static void on_detail_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    const ticket_row_t *ticket = g_object_get_data(G_OBJECT(button), "ticket");
    request_async(ticket_detail_done, NULL, "TICKET_DETAIL", ticket->number, NULL);
}

static void on_cancel_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    const ticket_row_t *ticket = g_object_get_data(G_OBJECT(button), "ticket");
    cancel_ticket(ticket->number);
}

static void on_change_clicked(GtkWidget *button, gpointer data) {
    (void)data;
    ticket_row_t ticket = *(const ticket_row_t *)g_object_get_data(G_OBJECT(button), "ticket");   // nút có thể bị vẽ lại khi hộp thoại mở
    change_ticket(&ticket);
}

static void add_ticket_action(GtkWidget *box, const char *text, const char *style, GCallback callback, const ticket_row_t *ticket) {
    GtkWidget *button = action_button(text, style, callback, NULL);
    ticket_row_t *copy = g_new(ticket_row_t, 1);
    *copy = *ticket;
    g_object_set_data_full(G_OBJECT(button), "ticket", copy, g_free);
    pack(box, button);
}

GtkWidget *ticket_card(const ticket_row_t *ticket) {
    char price[48], clock_text[16];
    cc_format_money(ticket->price, price, sizeof(price));
    format_clock(ticket->depart_at, "%H:%M", clock_text, sizeof(clock_text));
    const char *const facts[][2] = {
        { "Hành khách", ticket->passenger }, { "Khởi hành", clock_text }, { "Ghế", ticket->seat },
        { "Hạng", seat_class_name(ticket->seat_class) }, { "Giá vé", price },
    };
    bool is_issued = strcmp(ticket->status, "ISSUED") == 0;
    GtkWidget *foot;
    GtkWidget *view = ticket_view(ticket->number, ticket->flight_number, ticket->status, ticket->from, ticket->to, ticket->depart_at,
                                  facts, G_N_ELEMENTS(facts), G_N_ELEMENTS(facts), &foot);
    add_ticket_action(foot, "Xem và in vé", "plain", G_CALLBACK(on_detail_clicked), ticket);
    if (is_issued) {
        add_ticket_action(foot, "Đổi chuyến", "plain", G_CALLBACK(on_change_clicked), ticket);
        if (ticket->can_cancel) {
            add_ticket_action(foot, "Hủy vé", "danger", G_CALLBACK(on_cancel_clicked), ticket);
        }
        else {
            GtkWidget *late = text_label("Đã quá hạn hủy vé", "small muted");
            gtk_widget_set_valign(late, GTK_ALIGN_CENTER);
            gtk_widget_set_tooltip_text(late, "Vé phổ thông hủy được đến 24 giờ trước giờ bay, vé thương gia đến 3 giờ.");
            pack(foot, late);
        }
    }
    return view;
}
