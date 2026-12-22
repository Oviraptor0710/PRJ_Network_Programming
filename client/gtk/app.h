// include guard
#ifndef CLIENT_GTK_APP_H
#define CLIENT_GTK_APP_H

#include <gtk/gtk.h>
#include <stdbool.h>
#include "client_core.h"

// Trạng thái dùng chung và hàm tiện ích của client GTK. Mỗi màn hình nằm trong một file riêng (login.c, search.c,
// tickets.c, notify.c, admin.c) và chỉ nói chuyện với nhau qua các hàm khai báo ở đây.

typedef struct {
    cc_client_t *client;
    GtkWidget *window;
    GtkWidget *stack;              // "login" hoặc "main"
    GtkWidget *status;             // dòng trạng thái dưới cùng
    GtkWidget *notebook;
    GtkWidget *admin_page;
    bool is_admin;
    char username[64];

    // Đăng nhập
    GtkWidget *host_entry, *port_entry, *user_entry, *email_entry, *phone_entry, *password_entry;

    // Tìm kiếm
    GtkWidget *from_entry, *to_entry, *date_entry, *return_entry, *passengers_spin, *class_combo, *sort_combo;
    GtkListStore *search_store, *compare_store;
    GtkWidget *search_view;
    char return_flight[16];        // chuyến về đã chọn (khứ hồi)

    // Vé
    GtkListStore *bookings_store, *tickets_store;
    GtkWidget *bookings_view, *tickets_view;

    // Thông báo
    GtkListStore *notify_store;
    GtkWidget *notify_view;

    // Quản trị
    GtkWidget *admin_flight, *admin_kind, *admin_time, *admin_reason;
} app_t;

extern app_t app;

// ---------- util.c ----------
void set_status(const char *text);
void show_message(GtkMessageType type, const char *text);
bool confirm(const char *text);
const char *entry_text(GtkWidget *entry);
GtkWidget *labeled(GtkWidget *grid, int row, const char *label, GtkWidget *widget);
GtkWidget *entry_with(const char *text);
const char *combo_text(GtkWidget *combo);
// Danh sách chỉ đọc nhiều cột chuỗi, bọc trong ô cuộn; store và view_out nhận GtkListStore và GtkTreeView
GtkWidget *make_list(GtkListStore **store, const char *const titles[], size_t count, GtkWidget **view_out);
// Giá trị cột col của dòng đang chọn (g_free sau khi dùng), hoặc NULL nếu chưa chọn dòng nào
char *selected_value(GtkWidget *view, int col);

// Phản hồi đã nhận, chạy trên luồng giao diện. response chỉ dùng được trong lúc hàm chạy.
typedef void (*done_fn)(const cc_response_t *response, gpointer data);
// Gửi yêu cầu trên luồng phụ; done chạy trên luồng giao diện (có thể NULL). args là mảng count chuỗi, được chép lại.
void request_start(done_fn done, gpointer data, const char *command, const char *const args[], size_t count);
// Như request_start, đối số liệt kê và kết thúc bằng NULL
void request_async(done_fn done, gpointer data, const char *command, ...) G_GNUC_NULL_TERMINATED;
// Phản hồi lỗi: hiện hộp thoại với text của server; trả true nếu là lỗi
bool report_error(const cc_response_t *response);

// ---------- Các màn hình ----------
GtkWidget *build_login_page(void);        // login.c
GtkWidget *build_search_page(void);       // search.c
void pay_done(const cc_response_t *response, gpointer data);   // search.c: mở link thanh toán VNPAY
GtkWidget *build_tickets_page(void);      // tickets.c
void refresh_bookings(void);
GtkWidget *build_notify_page(void);       // notify.c
void refresh_notifications(void);
void notifications_done(const cc_response_t *response, gpointer data);
GtkWidget *build_admin_page(void);        // admin.c

#endif
