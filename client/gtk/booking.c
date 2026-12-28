#include "app.h"
#include <stdlib.h>
#include <string.h>
#include "size_limits.h"

// ---------- Đặt vé: thông tin hành khách, chọn ghế cho từng chiều ----------

#define MAX_PASSENGERS_PER_BOOKING 9
#define SEAT_TEXT_SIZE 8
#define MAX_PENDING_ORDERS 2      // docs/business-rules.md mục 3.2; server vẫn là nơi quyết định (mã 222)

static const char *const LEG_NAMES[] = { "Chiều đi", "Chiều về" };

static GtkWidget *trip_box, *passenger_box, *email_entry, *phone_entry, *seat_switcher, *seat_stack, *seat_grids[2], *total_label, *book_button;
static GtkWidget *pending_notice;                                   // hiện khi đã đủ số đơn chờ thanh toán
static GtkWidget *add_passenger_button, *add_passenger_hint;
static GtkWidget *title_combos[MAX_PASSENGERS_PER_BOOKING], *name_entries[MAX_PASSENGERS_PER_BOOKING], *birth_entries[MAX_PASSENGERS_PER_BOOKING],
                 *id_entries[MAX_PASSENGERS_PER_BOOKING], *seat_labels[MAX_PASSENGERS_PER_BOOKING];

static flight_t flights[2];
static int leg_count, passenger_count;
static int free_seats[2];                                           // số ghế còn trống của từng chiều, theo sơ đồ ghế mới nhất
static char seat_class[12];
static char seats[2][MAX_PASSENGERS_PER_BOOKING][SEAT_TEXT_SIZE];   // ghế đã chọn; rỗng: server tự xếp
static int booking_serial;                                          // tăng mỗi lần mở trang; phản hồi cũ thì bỏ

static bool is_sending;                                             // đang chờ server trả lời lệnh BOOK

static void on_remove_passenger_clicked(GtkButton *button, gpointer data);

// ---------- Nút đặt vé ----------

// Báo ngay khi mở trang, để khách không điền xong mới bị từ chối. Đơn chờ vừa trả hoặc hết hạn thì tự cho đặt lại.
void show_pending_limit(void) {
    bool is_full = pending_booking_count() >= MAX_PENDING_ORDERS;
    gtk_widget_set_visible(pending_notice, is_full);
    gtk_widget_set_sensitive(book_button, !is_sending && !is_full);
}

static void set_sending(bool is_on) {
    is_sending = is_on;
    show_pending_limit();
}

// ---------- Số khách và tổng tiền ----------

// Chỉ thêm được khách khi mọi chiều còn ghế và chưa tới giới hạn của một lần đặt
static void show_passenger_limit(void) {
    int seats_left = free_seats[0];
    if (leg_count > 1) seats_left = MIN(seats_left, free_seats[1]);
    char *hint = NULL;
    if (passenger_count >= MAX_PASSENGERS_PER_BOOKING) hint = g_strdup_printf("Mỗi lần đặt tối đa %d khách", MAX_PASSENGERS_PER_BOOKING);
    else if (passenger_count >= seats_left) hint = g_strdup_printf("Chuyến bay chỉ còn %d ghế trống", seats_left);
    gtk_widget_set_sensitive(add_passenger_button, hint == NULL);
    gtk_label_set_text(GTK_LABEL(add_passenger_hint), hint == NULL ? "" : hint);
    g_free(hint);
}

static void show_total(void) {
    gint64 total = 0;
    for (int leg = 0; leg < leg_count; leg++) total += flights[leg].price * passenger_count;
    char amount[48];
    format_money(total, amount, sizeof(amount));
    gtk_label_set_text(GTK_LABEL(total_label), amount);
}

// ---------- Sơ đồ ghế ----------

static void show_chosen_seats(void) {
    for (int i = 0; i < passenger_count; i++) {
        GString *text = g_string_new("Ghế: ");
        for (int leg = 0; leg < leg_count; leg++) {
            if (leg > 0) g_string_append(text, " · ");
            if (leg_count > 1) g_string_append_printf(text, "%s ", leg == 0 ? "đi" : "về");
            g_string_append(text, seats[leg][i][0] == '\0' ? "tự động xếp" : seats[leg][i]);
        }
        gtk_label_set_text(GTK_LABEL(seat_labels[i]), text->str);
        g_string_free(text, TRUE);
    }
    // Tô lại nút của ghế đang chọn
    for (int leg = 0; leg < leg_count; leg++) {
        GList *children = gtk_container_get_children(GTK_CONTAINER(seat_grids[leg]));
        for (GList *item = children; item != NULL; item = item->next) {
            if (!GTK_IS_BUTTON(item->data)) continue;
            const char *seat = gtk_button_get_label(GTK_BUTTON(item->data));
            int owner = -1;
            for (int i = 0; i < passenger_count; i++) {
                if (strcmp(seats[leg][i], seat) == 0) owner = i;
            }
            set_class(item->data, "mine", owner >= 0);
            char *tip = owner >= 0 ? g_strdup_printf("Ghế %s: hành khách %d, bấm để bỏ chọn", seat, owner + 1)
                                   : g_strdup_printf("Ghế %s", seat);
            gtk_widget_set_tooltip_text(item->data, tip);
            g_free(tip);
        }
        g_list_free(children);
    }
}

// Bấm ghế trống: gán cho hành khách đầu tiên chưa có ghế. Bấm ghế đã chọn: bỏ chọn.
static void on_seat_clicked(GtkButton *button, gpointer data) {
    int leg = GPOINTER_TO_INT(data);
    const char *seat = gtk_button_get_label(button);
    int target = -1;
    for (int i = passenger_count - 1; i >= 0; i--) {
        if (strcmp(seats[leg][i], seat) == 0) {
            seats[leg][i][0] = '\0';
            show_chosen_seats();
            return;
        }
        if (seats[leg][i][0] == '\0') target = i;
    }
    if (target == -1 && passenger_count == 1) target = 0;   // một khách: bấm ghế khác là đổi ghế
    if (target == -1) {
        show_toast("Đã chọn đủ ghế cho mọi hành khách. Bấm vào một ghế đang chọn để đổi.", true);
        return;
    }
    g_strlcpy(seats[leg][target], seat, SEAT_TEXT_SIZE);
    show_chosen_seats();
}

static void show_seat_map(int leg, const cc_response_t *response) {
    GtkWidget *grid = seat_grids[leg];
    clear_children(grid);
    free_seats[leg] = 0;
    for (size_t i = 0; i < response->row_count; i++) {
        seat_t info;
        seat_from_row(response, i, &info);
        const char *seat = info.number;
        if (seat[0] == '\0') continue;
        if (info.is_free) free_seats[leg]++;
        // Hàng là số đứng đầu, cột là chữ cái cuối: 12A -> hàng 12, cột A; chừa lối đi sau cột C
        int row = atoi(seat);
        int column = seat[strlen(seat) - 1] - 'A';
        if (column < 0 || column > 25) continue;
        GtkWidget *button = add_class(gtk_button_new_with_label(seat), info.is_free ? "seat" : "seat taken");
        gtk_widget_set_sensitive(button, info.is_free);
        g_signal_connect(button, "clicked", G_CALLBACK(on_seat_clicked), GINT_TO_POINTER(leg));
        gtk_grid_attach(GTK_GRID(grid), button, column + (column >= 3 ? 1 : 0), row, 1, 1);
        if (!info.is_free) {
            // Tải lại sau khi ghế vừa bị người khác lấy: bỏ ghế đó khỏi lựa chọn
            for (int p = 0; p < passenger_count; p++) {
                if (strcmp(seats[leg][p], seat) == 0) seats[leg][p][0] = '\0';
            }
        }
    }
    GtkWidget *aisle = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
    gtk_widget_set_size_request(aisle, 18, 1);
    gtk_grid_attach(GTK_GRID(grid), aisle, 3, 0, 1, 1);
    gtk_widget_show_all(grid);
    show_chosen_seats();
    show_passenger_limit();
}

typedef struct {
    int serial, leg;
} seat_request_t;

static void seat_map_done(const cc_response_t *response, gpointer data) {
    seat_request_t *request = data;
    bool is_current = request->serial == booking_serial;
    int leg = request->leg;
    g_free(request);
    if (!is_current || report_error(response)) return;
    show_seat_map(leg, response);
}

static void load_seat_maps(void) {
    for (int leg = 0; leg < leg_count; leg++) {
        seat_request_t *request = g_new(seat_request_t, 1);
        request->serial = booking_serial;
        request->leg = leg;
        request_async(seat_map_done, request, "SEATMAP", flights[leg].id, seat_class, NULL);
    }
}

// ---------- Tạo đơn ----------

// Bỏ khoảng trắng, dấu chấm và gạch nối người dùng hay gõ trong số điện thoại: "0912 345 678" -> "0912345678"
static void compact_phone(const char *text, char *out, size_t out_size) {
    size_t length = 0;
    for (; *text != '\0' && length + 1 < out_size; text++) {
        if (strchr(" .-", *text) == NULL) out[length++] = *text;
    }
    out[length] = '\0';
}

static bool is_contact_phone(const char *phone) {
    const char *digits = phone[0] == '+' ? phone + 1 : phone;
    size_t length = strlen(digits);
    return length >= MIN_CONTACT_PHONE_DIGITS && strlen(phone) < PHONE_NUMBER_SIZE && strspn(digits, "0123456789") == length;
}

static void book_done(const cc_response_t *response, gpointer data) {
    set_sending(false);
    if (GPOINTER_TO_INT(data) != booking_serial) return;
    if (report_error(response)) {
        if (response->code == 220 || response->code == 221) load_seat_maps();   // ghế vừa bị người khác giữ: vẽ lại sơ đồ
        if (response->code == 222) refresh_bookings();                         // đủ đơn chờ: hiện thông báo trên trang
        return;
    }
    reset_booking();   // đặt xong: lần đặt sau bắt đầu với form trống
    refresh_bookings();
    open_payment(booked_order_id(response));
}

static void warn_at(GtkWidget *entry, const char *text) {
    show_toast(text, true);
    gtk_widget_grab_focus(entry);
}

// Số thứ tự khớp với tiêu đề thẻ "Hành khách n"
static void warn_passenger(int index, GtkWidget *entry, const char *text) {
    char *full = g_strdup_printf("Hành khách %d: %s", index + 1, text);
    warn_at(entry, full);
    g_free(full);
}

static void on_book_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    if (strchr(entry_text(email_entry), '@') == NULL) {
        warn_at(email_entry, "Hãy nhập email liên hệ để nhận vé");
        return;
    }
    char phone[64];
    compact_phone(entry_text(phone_entry), phone, sizeof(phone));
    if (!is_contact_phone(phone)) {
        warn_at(phone_entry, "Hãy nhập số điện thoại liên hệ, ví dụ 0912345678");
        return;
    }
    char births[MAX_PASSENGERS_PER_BOOKING][16];
    for (int i = 0; i < passenger_count; i++) {
        if (combo_text(title_combos[i])[0] == '\0') {
            warn_passenger(i, title_combos[i], "hãy chọn danh xưng");
            return;
        }
        if (entry_text(name_entries[i])[0] == '\0') {
            warn_passenger(i, name_entries[i], "hãy nhập họ tên");
            return;
        }
        if (!birth_picker_get_iso(birth_entries[i], births[i], sizeof(births[i]))) {
            warn_passenger(i, birth_entries[i], "hãy nhập ngày sinh dạng ngày/tháng/năm, ví dụ 15/03/2004, hoặc bấm biểu tượng lịch để chọn");
            return;
        }
        if (entry_text(id_entries[i])[0] == '\0') {
            warn_passenger(i, id_entries[i], "hãy nhập số căn cước hoặc hộ chiếu");
            return;
        }
    }

    char count_text[8];
    snprintf(count_text, sizeof(count_text), "%d", passenger_count);
    GPtrArray *args = g_ptr_array_new();
    g_ptr_array_add(args, seat_class);
    g_ptr_array_add(args, (gpointer)entry_text(email_entry));
    g_ptr_array_add(args, phone);
    g_ptr_array_add(args, flights[0].id);
    g_ptr_array_add(args, leg_count > 1 ? flights[1].id : (gpointer)"");
    g_ptr_array_add(args, count_text);
    for (int i = 0; i < passenger_count; i++) {
        g_ptr_array_add(args, (gpointer)combo_text(title_combos[i]));
        g_ptr_array_add(args, (gpointer)entry_text(name_entries[i]));
        g_ptr_array_add(args, births[i]);
        g_ptr_array_add(args, (gpointer)entry_text(id_entries[i]));
        g_ptr_array_add(args, seats[0][i]);
        g_ptr_array_add(args, leg_count > 1 ? seats[1][i] : (gpointer)"");
    }
    set_sending(true);
    request_start(book_done, GINT_TO_POINTER(booking_serial), "BOOK", (const char *const *)args->pdata, args->len);
    g_ptr_array_free(args, TRUE);
}

// ---------- Trang ----------

// Về danh sách chuyến bay; thông tin đã nhập được giữ cho lần chọn chuyến sau (open_booking)
static void on_back_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    show_page("search");
}

static void add_trip_summary(int leg) {
    const flight_t *flight = &flights[leg];
    GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack(row, airline_badge(flight->airline_code));
    GtkWidget *texts = box_new(GTK_ORIENTATION_VERTICAL, 2, NULL);
    char depart[16], arrive[16], day[48];
    format_clock(flight->depart_at, "%H:%M", depart, sizeof(depart));
    format_clock(flight->arrive_at, "%H:%M", arrive, sizeof(arrive));
    format_day(flight->depart_at, day, sizeof(day));
    char *title = g_strdup_printf("%s: %s → %s", LEG_NAMES[leg], city_name(flight->from), city_name(flight->to));
    char *detail = g_strdup_printf("%s · %s, %s đến %s", flight->number, day, depart, arrive);
    pack(texts, text_label(title, "strong"));
    pack(texts, text_label(detail, "muted"));
    g_free(title);
    g_free(detail);
    pack_fill(row, texts);
    if (leg == 0) pack(row, action_button("Đổi chuyến", "link", G_CALLBACK(on_back_clicked), NULL));
    pack(trip_box, row);
}

static void add_passenger_form(int index) {
    GtkWidget *card = box_new(GTK_ORIENTATION_VERTICAL, 10, "card");
    GtkWidget *head = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    GtkWidget *avatar = add_class(svg_icon("user", 18, "#2563eb"), "avatar");
    gtk_widget_set_valign(avatar, GTK_ALIGN_CENTER);
    pack(head, avatar);
    char *title = g_strdup_printf("Hành khách %d", index + 1);
    pack_fill(head, text_label(title, "strong"));
    g_free(title);
    seat_labels[index] = text_label("", "pill");
    gtk_widget_set_valign(seat_labels[index], GTK_ALIGN_CENTER);
    pack(head, seat_labels[index]);
    if (passenger_count > 1) {
        GtkWidget *remove = action_button("Xóa", "remove", G_CALLBACK(on_remove_passenger_clicked), GINT_TO_POINTER(index));
        gtk_widget_set_tooltip_text(remove, "Xóa hành khách này");
        pack(head, remove);
    }
    pack(card, head);
    name_entries[index] = vietnamese_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(name_entries[index]), "Như trên giấy tờ, ví dụ Nguyễn Văn An");
    title_combos[index] = combo_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(title_combos[index]), "", "Chọn");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(title_combos[index]), "MR", "Ông (nam)");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(title_combos[index]), "MS", "Bà (nữ)");
    gtk_combo_box_set_active(GTK_COMBO_BOX(title_combos[index]), 0);
    GtkWidget *name_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack(name_row, field("Danh xưng", title_combos[index]));
    pack_fill(name_row, field("Họ và tên", name_entries[index]));
    pack(card, name_row);
    GtkWidget *row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    id_entries[index] = gtk_entry_new();
    birth_entries[index] = birth_picker_new();
    pack_fill(row, field("Số căn cước hoặc hộ chiếu", id_entries[index]));
    pack_fill(row, field("Ngày sinh", birth_entries[index]));
    pack(card, row);
    pack(passenger_box, card);
}

// Thông tin một hành khách, chép ra trước khi form bị dựng lại
typedef struct {
    char *title, *name, *identity_number, *birth_date;
} passenger_draft_t;

static passenger_draft_t take_draft(int index) {
    return (passenger_draft_t){ .title = g_strdup(combo_text(title_combos[index])), .name = g_strdup(entry_text(name_entries[index])),
                                .identity_number = g_strdup(entry_text(id_entries[index])),
                                .birth_date = g_strdup(entry_text(birth_entries[index])) };
}

static void restore_draft(int index, passenger_draft_t *draft) {
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(title_combos[index]), draft->title);
    gtk_entry_set_text(GTK_ENTRY(name_entries[index]), draft->name);
    gtk_entry_set_text(GTK_ENTRY(id_entries[index]), draft->identity_number);
    gtk_entry_set_text(GTK_ENTRY(birth_entries[index]), draft->birth_date);
}

static void free_draft(passenger_draft_t *draft) {
    g_free(draft->title);
    g_free(draft->name);
    g_free(draft->identity_number);
    g_free(draft->birth_date);
}

// Dựng lại các thẻ hành khách theo passenger_count, điền lại drafts rồi giải phóng chúng
static void build_passenger_forms(passenger_draft_t drafts[], int draft_count) {
    clear_children(passenger_box);
    for (int i = 0; i < passenger_count; i++) add_passenger_form(i);
    for (int i = 0; i < draft_count; i++) {
        if (i < passenger_count) restore_draft(i, &drafts[i]);
        free_draft(&drafts[i]);
    }
    gtk_widget_show_all(passenger_box);
    show_chosen_seats();
    show_total();
    show_passenger_limit();
}

static void on_add_passenger_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    if (is_sending) return;   // đơn đang được gửi với số khách cũ
    passenger_draft_t drafts[MAX_PASSENGERS_PER_BOOKING];
    int draft_count = passenger_count;
    for (int i = 0; i < draft_count; i++) drafts[i] = take_draft(i);
    for (int leg = 0; leg < 2; leg++) seats[leg][passenger_count][0] = '\0';
    passenger_count++;
    build_passenger_forms(drafts, draft_count);
    set_search_passengers(passenger_count);
    gtk_widget_grab_focus(title_combos[passenger_count - 1]);
}

// Các khách phía sau dồn lên một chỗ, giữ nguyên thông tin và ghế đã chọn
static void on_remove_passenger_clicked(GtkButton *button, gpointer data) {
    (void)button;
    if (is_sending) return;
    int removed = GPOINTER_TO_INT(data);
    passenger_draft_t drafts[MAX_PASSENGERS_PER_BOOKING];
    int draft_count = 0;
    for (int i = 0; i < passenger_count; i++) {
        if (i == removed) continue;
        for (int leg = 0; leg < 2; leg++) memmove(seats[leg][draft_count], seats[leg][i], SEAT_TEXT_SIZE);
        drafts[draft_count++] = take_draft(i);
    }
    passenger_count = draft_count;
    build_passenger_forms(drafts, draft_count);
    set_search_passengers(passenger_count);
}

void reset_booking(void) {
    booking_serial++;
    clear_children(passenger_box);
    passenger_count = 0;
    // Điền sẵn theo tài khoản; người đặt hộ thì sửa lại
    gtk_entry_set_text(GTK_ENTRY(email_entry), app.profile.email);
    gtk_entry_set_text(GTK_ENTRY(phone_entry), app.profile.phone);
}

void open_booking(const flight_t *outbound, const flight_t *inbound, int passengers, const char *class_code) {
    booking_serial++;
    flights[0] = *outbound;
    leg_count = 1;
    if (inbound != NULL) {
        flights[1] = *inbound;
        leg_count = 2;
    }
    passenger_draft_t drafts[MAX_PASSENGERS_PER_BOOKING];
    int draft_count = passenger_count;
    for (int i = 0; i < draft_count; i++) drafts[i] = take_draft(i);
    passenger_count = passengers;
    g_strlcpy(seat_class, class_code, sizeof(seat_class));
    memset(seats, 0, sizeof(seats));

    clear_children(trip_box);
    for (int leg = 0; leg < leg_count; leg++) {
        add_trip_summary(leg);
        clear_children(seat_grids[leg]);
        free_seats[leg] = flights[leg].free_seats;
    }
    build_passenger_forms(drafts, draft_count);
    if (draft_count == 0) {
        // Bắt đầu đặt mới: điền sẵn liên hệ và hành khách đầu tiên từ hồ sơ tài khoản
        gtk_entry_set_text(GTK_ENTRY(email_entry), app.profile.email);
        gtk_entry_set_text(GTK_ENTRY(phone_entry), app.profile.phone);
        if (passengers > 0) {
            if (app.profile.title[0] != '\0') gtk_combo_box_set_active_id(GTK_COMBO_BOX(title_combos[0]), app.profile.title);
            gtk_entry_set_text(GTK_ENTRY(name_entries[0]), app.profile.full_name);
            birth_picker_set_iso(birth_entries[0], app.profile.birth_date);
            gtk_entry_set_text(GTK_ENTRY(id_entries[0]), app.profile.identity_number);
        }
    }
    gtk_widget_show_all(trip_box);

    GtkWidget *return_page = gtk_stack_get_child_by_name(GTK_STACK(seat_stack), "return");
    gtk_stack_set_visible_child_name(GTK_STACK(seat_stack), "depart");
    gtk_widget_set_visible(return_page, leg_count > 1);
    gtk_widget_set_visible(seat_switcher, leg_count > 1);
    set_sending(false);
    load_seat_maps();
    refresh_bookings();            // số đơn chờ thanh toán có thể đã đổi
    show_page("booking");
    gtk_widget_grab_focus(title_combos[0]);
}

static GtkWidget *legend_item(const char *seat_style, const char *text) {
    GtkWidget *box = box_new(GTK_ORIENTATION_HORIZONTAL, 6, NULL);
    GtkWidget *sample = add_class(gtk_button_new_with_label(" "), seat_style);
    gtk_widget_set_can_focus(sample, FALSE);
    gtk_widget_set_sensitive(sample, FALSE);
    pack(box, sample);
    pack(box, text_label(text, "small muted"));
    return box;
}

static void on_pending_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    open_pending_bookings();
}

static GtkWidget *build_pending_notice(void) {
    pending_notice = box_new(GTK_ORIENTATION_HORIZONTAL, 12, "strip warn");
    pack_fill(pending_notice, wrap_label("Bạn đang có 2 đơn chờ thanh toán nên chưa đặt thêm được. Hãy thanh toán hoặc hủy bớt một đơn.", NULL));
    pack(pending_notice, action_button("Xem đơn đang chờ", "link", G_CALLBACK(on_pending_clicked), NULL));
    gtk_widget_show_all(pending_notice);
    gtk_widget_set_no_show_all(pending_notice, TRUE);
    gtk_widget_hide(pending_notice);
    return pending_notice;
}

GtkWidget *build_booking_page(void) {
    GtkWidget *page = box_new(GTK_ORIENTATION_VERTICAL, 14, "page");
    add_class(page, "page-body");
    pack(page, text_label("Hành khách và chỗ ngồi", "h2"));
    pack(page, stepper_new(2));
    pack(page, build_pending_notice());

    GtkWidget *columns = box_new(GTK_ORIENTATION_HORIZONTAL, 18, NULL);
    GtkWidget *left = box_new(GTK_ORIENTATION_VERTICAL, 12, NULL);
    trip_box = box_new(GTK_ORIENTATION_VERTICAL, 12, "card");
    pack(left, trip_box);
    GtkWidget *contact = box_new(GTK_ORIENTATION_VERTICAL, 10, "card");
    email_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(email_entry), "ten@example.com");
    phone_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(phone_entry), "0912345678");
    gtk_entry_set_input_purpose(GTK_ENTRY(phone_entry), GTK_INPUT_PURPOSE_PHONE);
    GtkWidget *contact_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    pack_fill(contact_row, field("Email liên hệ", email_entry));
    pack_fill(contact_row, field("Số điện thoại liên hệ", phone_entry));
    pack(contact, contact_row);
    pack(contact, wrap_label("Vé điện tử được gửi tới email này, có thể khác email đăng ký. Hãy kiểm tra kỹ trước khi thanh toán.", "small muted"));
    pack(left, contact);
    passenger_box = box_new(GTK_ORIENTATION_VERTICAL, 12, NULL);
    pack(left, passenger_box);
    GtkWidget *add_row = box_new(GTK_ORIENTATION_HORIZONTAL, 12, NULL);
    add_passenger_button = action_button("+ Thêm hành khách", "plain", G_CALLBACK(on_add_passenger_clicked), NULL);
    pack(add_row, add_passenger_button);
    add_passenger_hint = text_label("", "small muted");
    pack(add_row, add_passenger_hint);
    pack(left, add_row);
    pack_fill(columns, left);

    GtkWidget *right = box_new(GTK_ORIENTATION_VERTICAL, 12, NULL);
    gtk_widget_set_size_request(right, 410, -1);
    GtkWidget *seat_card = box_new(GTK_ORIENTATION_VERTICAL, 12, "card");
    pack(seat_card, text_label("Chọn ghế", "h2"));
    pack(seat_card, wrap_label("Bấm ghế theo thứ tự hành khách. Khách không chọn sẽ được xếp ghế tự động.", "small muted"));
    seat_stack = gtk_stack_new();
    seat_switcher = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(seat_switcher), GTK_STACK(seat_stack));
    gtk_widget_set_halign(seat_switcher, GTK_ALIGN_CENTER);
    pack(seat_card, seat_switcher);
    for (int leg = 0; leg < 2; leg++) {
        // Thân máy bay nhìn từ trên: mũi, khoang ghế, đuôi
        GtkWidget *plane = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
        gtk_widget_set_halign(plane, GTK_ALIGN_CENTER);
        GtkWidget *cabin = box_new(GTK_ORIENTATION_VERTICAL, 0, "cabin");
        pack(plane, add_class(gtk_label_new("Đầu máy bay"), "nose caption"));
        pack(plane, cabin);
        pack(plane, add_class(gtk_label_new("Đuôi"), "tail caption"));
        seat_grids[leg] = gtk_grid_new();
        gtk_grid_set_row_spacing(GTK_GRID(seat_grids[leg]), 6);
        gtk_grid_set_column_spacing(GTK_GRID(seat_grids[leg]), 6);
        pack(cabin, seat_grids[leg]);
        gtk_stack_add_titled(GTK_STACK(seat_stack), plane, leg == 0 ? "depart" : "return", LEG_NAMES[leg]);
    }
    pack(seat_card, seat_stack);
    GtkWidget *legend = box_new(GTK_ORIENTATION_HORIZONTAL, 14, NULL);
    gtk_widget_set_halign(legend, GTK_ALIGN_CENTER);
    pack(legend, legend_item("seat", "Còn trống"));
    pack(legend, legend_item("seat mine", "Đang chọn"));
    pack(legend, legend_item("seat taken", "Đã có người"));
    pack(seat_card, legend);
    pack(right, seat_card);

    GtkWidget *total_card = box_new(GTK_ORIENTATION_VERTICAL, 10, "card");
    pack(total_card, text_label("Tổng tiền", "muted"));
    total_label = text_label("", "total");
    pack(total_card, total_label);
    book_button = action_button("Giữ ghế và thanh toán", "primary", G_CALLBACK(on_book_clicked), NULL);
    pack(total_card, book_button);
    pack(right, total_card);
    pack(columns, right);
    stack_when_narrow(columns, false);
    pack(page, columns);
    GtkWidget *whole = box_new(GTK_ORIENTATION_VERTICAL, 0, NULL);
    pack(whole, page_back("Quay lại", G_CALLBACK(on_back_clicked)));
    pack(whole, clamp_new(page, 1240));
    return scrolled(whole);
}
