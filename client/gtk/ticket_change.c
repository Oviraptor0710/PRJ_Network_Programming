#include "app.h"
#include "tickets_internal.h"
#include <string.h>

// Hủy vé và đổi vé: hỏi server số tiền, cho người dùng xác nhận rồi mới gửi lệnh thật

// ---------- Hủy vé ----------

static void cancel_done(const cc_response_t *response, gpointer data) {
    (void)data;
    if (report_error(response)) return;
    cancel_result_t result;
    cancel_result_from_reply(response, &result);
    char refund[48];
    cc_format_money(result.refund, refund, sizeof(refund));
    char *text = g_strdup_printf(result.is_refund_pending ? "Đã hủy vé, đang gửi yêu cầu hoàn %s sang VNPAY" : "Đã hủy vé, hoàn %s", refund);
    show_toast(text, false);
    g_free(text);
    refresh_bookings();
}

static void cancel_quote_done(const cc_response_t *response, gpointer data) {
    char *ticket = data;
    if (!report_error(response)) {
        cancel_quote_t quote;
        cancel_quote_from_reply(response, &quote);
        char fee[48], refund[48];
        cc_format_money(quote.fee, fee, sizeof(fee));
        cc_format_money(quote.refund, refund, sizeof(refund));
        char *text = g_strdup_printf("Hủy vé %s?\n\nPhí hủy: %s\nSố tiền được hoàn: %s", ticket, fee, refund);
        if (confirm(text, "Hủy vé")) request_async(cancel_done, NULL, "CANCEL", ticket, NULL);
        g_free(text);
    }
    g_free(ticket);
}

void cancel_ticket(const char *number) {
    request_async(cancel_quote_done, g_strdup(number), "CANCEL_QUOTE", number, NULL);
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
    const char *order_id = change_order_id(response);
    if (order_id != NULL) open_payment(order_id);
    else show_toast("Đã đổi vé, vé mới đã được cấp", false);
}

static void change_quote_done(const cc_response_t *response, gpointer data) {
    change_request_t *request = data;
    if (!report_error(response)) {
        change_quote_t quote;
        change_quote_from_reply(response, &quote);
        char fee[48], difference[48], total[48], depart[48];
        cc_format_money(quote.fee, fee, sizeof(fee));
        cc_format_money(quote.fare_difference, difference, sizeof(difference));
        cc_format_money(quote.total, total, sizeof(total));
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

void change_ticket(const ticket_row_t *ticket) {
    g_strlcpy(change.ticket, ticket->number, sizeof(change.ticket));
    g_strlcpy(change.from, ticket->from, sizeof(change.from));
    g_strlcpy(change.to, ticket->to, sizeof(change.to));
    change.dialog = gtk_dialog_new_with_buttons("Đổi vé", GTK_WINDOW(app.window), GTK_DIALOG_MODAL, "Đóng", GTK_RESPONSE_CLOSE, NULL);
    gtk_window_set_default_size(GTK_WINDOW(change.dialog), 1020, 620);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(change.dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 14);
    gtk_box_set_spacing(GTK_BOX(area), 12);

    char *title = g_strdup_printf("%s → %s, vé %s", city_name(ticket->from), city_name(ticket->to), ticket->number);
    pack(area, text_label(title, "h2"));
    g_free(title);
    GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    change.picker = date_picker_new(on_change_date, NULL);
    GDate date = vietnam_date(ticket->depart_at);
    date_picker_set(change.picker, &date);
    pack(row, field("Ngày bay mới", change.picker));
    change.seat_class = class_combo_new();
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(change.seat_class), ticket->seat_class);
    gtk_widget_set_sensitive(change.seat_class, strcmp(ticket->seat_class, "ECONOMY") == 0);   // không được đổi xuống hạng thấp hơn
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
