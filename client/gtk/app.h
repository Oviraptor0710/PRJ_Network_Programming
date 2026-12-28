// include guard
#ifndef CLIENT_GTK_APP_H
#define CLIENT_GTK_APP_H

#include <gtk/gtk.h>
#include <stdbool.h>
#include "client_core.h"
#include "reply.h"

// Trạng thái dùng chung và hàm tiện ích của client GTK. Mỗi màn hình nằm trong một file riêng (login.c, profile.c,
// search.c, booking.c, payment.c, tickets.c, notify.c, flight_operations.c) và chỉ nói chuyện với nhau qua các hàm khai báo ở đây.

#define CLIENT_NAME "gtk-0.2"

typedef struct {
    cc_client_t *client;
    GtkWidget *window;
    GtkWidget *stack;              // "login" hoặc "main"
    GtkWidget *pages;              // các trang trong "main": search, booking, payment, orders, notify, flight_operations
    bool is_admin;
    bool is_reconnecting;          // đang chạy cc_reconnect trên luồng phụ
    int running_requests;          // số yêu cầu và lần kết nối đang chạy trên luồng phụ
    char username[64];             // rỗng khi chưa đăng nhập
    profile_t profile;             // của tài khoản, để điền sẵn khi đặt vé; trừ email, trường nào cũng có thể rỗng

    // Đăng nhập
    GtkWidget *host_entry, *port_entry, *user_entry, *password_entry;
} app_t;

extern app_t app;

// ---------- widgets.c: hộp thoại, widget nhỏ, bố cục ----------
// Báo ngắn trượt xuống từ mép trên rồi tự ẩn, không chặn thao tác
void show_toast(const char *text, bool is_error);
void show_toast_with_view(const char *text, bool is_error, void (*view)(void));   // thêm nút "Xem", bấm thì ẩn báo ngắn rồi gọi view
GtkWidget *build_toast(void);
void show_focus_for_keyboard_only(GtkWidget *window);   // viền xanh quanh nút chỉ hiện khi dùng bàn phím, bấm chuột thì ẩn
// Khung hộp thoại dùng chung: nền trắng, tiêu đề và nút đóng (trả GTK_RESPONSE_CANCEL) ở trên, nút hành động ở dưới bên phải
GtkWidget *dialog_new(const char *title);
GtkWidget *dialog_button(GtkWidget *dialog, const char *text, int answer, const char *css_class);
// Hỏi lại trước khi làm. title là câu hỏi nêu đúng việc sắp làm; facts là các dòng tên và số tiền, dòng cuối được làm nổi bật.
typedef struct {
    const char *title;
    const char *hint;              // giải thích thêm, NULL nếu không cần
    struct { const char *name, *value; } facts[3];
    size_t fact_count;
    const char *accept_label;      // ghi đúng việc sẽ làm, không ghi "Đồng ý"
    bool is_danger;                // không hoàn tác được: nút đỏ, phím Enter là quay lại
} confirm_t;
bool confirm(const confirm_t *question);
const char *entry_text(GtkWidget *entry);
// Gõ tiếng Việt kiểu Telex qua ibus-unikey, chỉ ở các ô tạo bằng vietnamese_entry_new; ô khác (email, tên đăng nhập, mật khẩu)
// không qua bộ gõ. Máy chưa cài ibus-unikey thì ô vẫn gõ được chữ không dấu.
void start_vietnamese_input(void);
GtkWidget *vietnamese_entry_new(void);
GtkWidget *combo_new(void);                                       // ô chọn; danh sách mở ngay dưới ô, rộng bằng ô
const char *combo_text(GtkWidget *combo);
GtkWidget *add_class(GtkWidget *widget, const char *css_class);   // trả lại chính widget
void set_class(GtkWidget *widget, const char *css_class, bool is_on);
GtkWidget *text_label(const char *text, const char *css_class);   // nhãn canh trái
GtkWidget *wrap_label(const char *text, const char *css_class);   // nhãn canh trái, tự xuống dòng
GtkWidget *pill(const char *text, const char *kind);               // nhãn trạng thái bo tròn; kind: "ok", "wait", "bad" hoặc NULL
// Biểu tượng SVG Phosphor nhúng trong GResource (client/gtk/assets/icons/<name>.svg), tô đúng mã màu hex_color
GdkPixbuf *icon_pixbuf(const char *name, int size, const char *hex_color);
GtkWidget *svg_icon(const char *name, int size, const char *hex_color);
void svg_icon_set(GtkImage *image, const char *name, int size, const char *hex_color);
GtkWidget *icon_label(const char *icon_name, const char *text);   // biểu tượng rồi chữ
GtkWidget *action_button(const char *text, const char *css_class, GCallback callback, gpointer data);
GtkWidget *password_entry_new(void);                              // ô mật khẩu có nút mắt để hiện hoặc giấu
void show_password(GtkWidget *entry, bool is_shown);
GtkWidget *code_entry_new(void);                                  // ô nhập mã 6 chữ số gửi qua email
// Nút quay lại có mũi tên trái; dùng trên nền sáng ("back-btn") hoặc trên ảnh bìa ("hero-btn")
GtkWidget *back_button(const char *text, const char *css_class, GCallback back);
// Hàng đầu của trang nền sáng: nút quay lại ở góc trên bên trái cửa sổ, trùng chỗ với nút của page_hero để mọi trang như nhau.
// Hàng này nằm ngoài clamp_new, tên trang nằm trong phần nội dung bên dưới. back(button, NULL) khi bấm.
GtkWidget *page_back(const char *text, GCallback back);
// Đầu trang dạng ảnh bìa gọn khớp với trang chủ: nút quay lại, tiêu đề, phụ đề (trả về qua subtitle_out nếu cần cập nhật),
// và vùng đặt nút hành động bên phải (right_action có thể NULL).
GtkWidget *page_hero(const char *title, const char *subtitle, int max_width, GCallback back,
                     GtkWidget *right_action, GtkWidget **subtitle_out);
GtkWidget *field(const char *label, GtkWidget *widget);           // nhãn nhỏ nằm trên ô nhập
GtkWidget *box_new(GtkOrientation orientation, int spacing, const char *css_class);
void pack(GtkWidget *box, GtkWidget *child);                      // xếp sát đầu, không giãn
void pack_fill(GtkWidget *box, GtkWidget *child);                 // xếp và giãn
void clear_children(GtkWidget *container);
GtkWidget *scrolled(GtkWidget *child);
GtkWidget *clamp_new(GtkWidget *child, int max_width);            // giữ nội dung ở giữa, không giãn quá max_width
// Cửa sổ hẹp (kéo nhỏ, ghim nửa màn hình): các khung đã đăng ký tự đổi bố cục, phóng to lại thì trở về như cũ
void stack_when_narrow(GtkWidget *box, bool share_evenly);        // hộp ngang thành dọc; share_evenly: chia đều chiều cao
void hide_when_narrow(GtkWidget *widget);
void set_narrow(bool is_narrow);
GtkWidget *stepper_new(int current);                              // các bước đặt vé; current tính từ 1
GtkWidget *empty_state(const char *icon_name, const char *title, const char *hint);

// ---------- format.c: giờ, tiền, tên gọi ----------
#define VIETNAM_UTC_OFFSET_SECONDS (7 * 3600)
void format_money(gint64 amount, char *out, size_t out_size);
// Giờ Việt Nam theo mẫu strftime của GLib ("%H:%M")
void format_clock(gint64 unix_time, const char *format, char *out, size_t out_size);
void format_day(gint64 unix_time, char *out, size_t out_size);    // "T6, 26/12/2026"
void format_duration(int minutes, char *out, size_t out_size);    // "2 giờ 10 phút"
gint64 server_now(void);                                          // giờ Unix của server (đã bù lệch đồng hồ)
const char *city_name(const char *airport_code);                  // không biết thì trả lại mã
const char *seat_class_name(const char *seat_class);
GtkWidget *class_combo_new(void);                                 // hạng ghế; id là giá trị giao thức
GtkWidget *airport_combo_new(const char *active_code);            // sân bay; id là mã IATA

// ---------- flight_card.c: thẻ chuyến bay ----------
// Thẻ chuyến bay: hãng, giờ đi, giờ đến, giá và nút chọn. callback(button, data); lấy chuyến bằng button_flight(button).
GtkWidget *flight_card(const flight_t *flight, const char *button_text, GCallback callback, gpointer data);
GtkWidget *flight_button(const flight_t *flight, const char *text, GCallback callback, gpointer data);
const flight_t *button_flight(GtkWidget *button);
GtkWidget *airline_badge(const char *airline_code);
void set_city_cover_class(GtkWidget *widget, const char *airport_code);
// Đường bay có máy bay ở giữa; chữ trên và dưới có thể NULL
GtkWidget *flight_path(const char *above, const char *below, const char *below_class);

// ---------- datepicker.c: nút mở lịch để chọn ngày ----------
typedef void (*date_changed_fn)(GtkWidget *picker, gpointer data);
GtkWidget *date_picker_new(date_changed_fn on_changed, gpointer data);   // ban đầu là ngày mai (giờ Việt Nam)
void date_picker_set(GtkWidget *picker, const GDate *date);              // không gọi on_changed
GDate date_picker_get(GtkWidget *picker);
void date_picker_set_min(GtkWidget *picker, const GDate *date);          // ngày sớm hơn bị kéo về mốc này
GtkWidget *birth_picker_new(void);                                       // ô nhập ngày/tháng/năm có nút mở lịch
bool birth_picker_get_iso(GtkWidget *entry, char *out, size_t out_size); // false: trống, sai dạng hoặc ở tương lai
void birth_picker_set_iso(GtkWidget *entry, const char *iso);            // "YYYY-MM-DD" -> "dd/mm/yyyy", rỗng -> ""
GDate vietnam_date(gint64 unix_time);
gint64 vietnam_midnight(const GDate *date);                              // giờ Unix của 00:00 ngày đó
void format_iso_date(const GDate *date, char *out, size_t out_size);     // "2026-12-26", dạng của giao thức

// ---------- request.c: gửi yêu cầu và kết nối trên luồng phụ ----------
// Phản hồi đã nhận, chạy trên luồng giao diện; response chỉ dùng được trong lúc hàm chạy. Luôn được gọi đúng một lần:
// mất kết nối hoặc quá hạn thì response->code là 0 (người dùng đã được báo), nên data luôn giải phóng được ở đây.
typedef void (*done_fn)(const cc_response_t *response, gpointer data);
// Gửi yêu cầu trên luồng phụ; done có thể NULL. args là mảng count chuỗi, được chép lại.
void request_start(done_fn done, gpointer data, const char *command, const char *const args[], size_t count);
// Như request_start, đối số liệt kê và kết thúc bằng NULL
void request_async(done_fn done, gpointer data, const char *command, ...) G_GNUC_NULL_TERMINATED;
// Kết nối tới server trên luồng phụ rồi gọi connect_done trên luồng giao diện. Mỗi lúc chỉ một lần kết nối: nơi gọi khóa nút trong khi chờ.
void connect_async(const char *host, int port);
void connect_done(bool is_connected);            // định nghĩa ở login.c, request.c gọi khi kết nối xong
// Phản hồi lỗi: báo người dùng bằng text của server; trả true nếu là lỗi
bool report_error(const cc_response_t *response);

// ---------- style.c ----------
void load_style(void);

// ---------- main.c ----------
void show_home(void);                           // về trang chủ: bỏ kết quả tìm kiếm, giữ các ô đã nhập
void show_page(const char *name);               // chuyển trang và tô đậm mục tương ứng trên thanh điều hướng
void on_page_back(GtkButton *button, gpointer data);   // nút quay lại của Đơn của tôi, Thông báo, Điều hành bay: về trang trước đó
void enter_session(const cc_response_t *login); // sau LOGIN: mở phần chính của ứng dụng
void set_unread_count(int count);               // số trên mục "Thông báo"
void connection_lost(void);                     // tự kết nối lại nếu đang đăng nhập

// ---------- Các màn hình ----------
GtkWidget *build_login_page(void);              // login.c
GtkWidget *build_profile_page(void);            // profile.c
void refresh_profile(void);
bool has_unsaved_profile(void);                 // ô hồ sơ khác với lần tải hoặc lưu gần nhất
void reset_profile(void);                       // đăng xuất: xóa thông tin và mật khẩu gõ dở trên trang hồ sơ
GtkWidget *build_search_page(void);             // search.c
void reset_search(void);
void reload_search(void);                       // tải lại lần tìm gần nhất từ chiều đi; chưa tìm lần nào thì giữ nguyên trang chủ
void set_search_passengers(int count);          // số khách đổi ở trang đặt vé: danh sách chuyến lọc lại theo số mới
GtkWidget *build_booking_page(void);            // booking.c
void reset_booking(void);
void show_pending_limit(void);                  // danh sách đơn vừa đổi: cập nhật việc còn đặt thêm được không
void open_booking(const flight_t *outbound, const flight_t *inbound, int passengers, const char *seat_class);   // inbound NULL: một chiều
GtkWidget *build_payment_page(void);            // payment.c
void reset_payment(void);
void open_payment(const char *order_id);
void remember_change_flight(const char *order_id, const flight_t *flight);   // chuyến mới của đơn đổi vé, gọi trước open_payment
// Hỏi xác nhận rồi hủy đơn chưa trả tiền, nhả ghế; is_change: đơn trả phí đổi vé
void cancel_order(const char *order_id, const char *booking_code, bool is_change);
bool is_payment_open(void);                     // đơn đang mở còn chờ trả tiền hoặc chờ VNPAY xác nhận
bool has_finished_purchase(void);               // đơn đặt mới đang mở đã trả tiền xong
void refresh_payment(void);                     // hỏi lại trạng thái đơn đang mở (sau khi kết nối lại)
GtkWidget *build_tickets_page(void);            // tickets.c, ticket_card.c, ticket_change.c
void refresh_bookings(void);
int pending_booking_count(void);                // số đặt chỗ đang chờ thanh toán, theo lần tải gần nhất
void open_pending_bookings(void);               // mở "Đơn của tôi" ở mục chờ thanh toán
void select_booking(const char *code);          // mở trang "Đơn của tôi" ở đặt chỗ này
GtkWidget *build_notify_page(void);             // notify.c
void refresh_notifications(void);
void open_notifications(void);                  // mở trang Thông báo ở mục "Tất cả"
GtkWidget *build_flight_operations_page(void);  // flight_operations.c
void refresh_flight_operations(void);           // tải danh sách chuyến theo tuyến và ngày đang chọn

#endif
