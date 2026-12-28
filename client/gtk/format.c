#include <string.h>
#include <time.h>
#include "app.h"

// Đổi giá trị của giao thức sang chữ cho người dùng: tên thành phố, hạng ghế, giờ, tiền; kèm ô chọn dựng từ cùng danh mục.

// ---------- Danh mục ----------

// Giao thức chưa có lệnh lấy danh mục sân bay; bảng này khớp với data/airports.csv, thêm sân bay thì sửa cả hai nơi
static const struct { const char *code, *city; } AIRPORTS[] = {
    { "HAN", "Hà Nội" }, { "SGN", "TP. Hồ Chí Minh" }, { "DAD", "Đà Nẵng" }, { "CXR", "Nha Trang" },
    { "PQC", "Phú Quốc" }, { "HPH", "Hải Phòng" }, { "VII", "Vinh" }, { "HUI", "Huế" },
    { "DLI", "Đà Lạt" }, { "VCA", "Cần Thơ" }, { "UIH", "Quy Nhơn" }, { "BMV", "Buôn Ma Thuột" },
    { "PXU", "Pleiku" }, { "THD", "Thanh Hóa" }, { "VDO", "Hạ Long" }, { "VDH", "Đồng Hới" },
    { "DIN", "Điện Biên Phủ" }, { "VCL", "Tam Kỳ" }, { "TBB", "Tuy Hòa" }, { "CAH", "Cà Mau" },
    { "VCS", "Côn Đảo" }, { "VKG", "Rạch Giá" },
};

const char *city_name(const char *airport_code) {
    for (size_t i = 0; i < G_N_ELEMENTS(AIRPORTS); i++) {
        if (strcmp(AIRPORTS[i].code, airport_code) == 0) return AIRPORTS[i].city;
    }
    return airport_code;
}

GtkWidget *airport_combo_new(const char *active_code) {
    GtkWidget *combo = combo_new();
    for (size_t i = 0; i < G_N_ELEMENTS(AIRPORTS); i++) {
        char *text = g_strdup_printf("%s (%s)", AIRPORTS[i].city, AIRPORTS[i].code);
        gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), AIRPORTS[i].code, text);
        g_free(text);
    }
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(combo), active_code);
    return combo;
}

const char *seat_class_name(const char *seat_class) {
    return strcmp(seat_class, "BUSINESS") == 0 ? "Thương gia" : "Phổ thông";
}

GtkWidget *class_combo_new(void) {
    GtkWidget *combo = combo_new();
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), "ECONOMY", "Phổ thông");
    gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(combo), "BUSINESS", "Thương gia");
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), 0);
    return combo;
}

// ---------- Giờ và tiền ----------

void format_money(gint64 amount, char *out, size_t out_size) {
    char text[32];
    snprintf(text, sizeof(text), "%lld", (long long)amount);
    cc_format_money(text, out, out_size);
}

void format_clock(gint64 unix_time, const char *format, char *out, size_t out_size) {
    // Cộng độ lệch rồi đọc như UTC: đúng giờ Việt Nam dù máy đặt múi giờ nào
    GDateTime *time_value = g_date_time_new_from_unix_utc(unix_time + VIETNAM_UTC_OFFSET_SECONDS);
    char *text = time_value == NULL ? NULL : g_date_time_format(time_value, format);
    snprintf(out, out_size, "%s", text == NULL ? "" : text);
    g_free(text);
    if (time_value != NULL) g_date_time_unref(time_value);
}

void format_day(gint64 unix_time, char *out, size_t out_size) {
    static const char *const WEEKDAYS[] = { "", "T2", "T3", "T4", "T5", "T6", "T7", "CN" };
    GDate date = vietnam_date(unix_time);
    snprintf(out, out_size, "%s, %02d/%02d/%04d", WEEKDAYS[g_date_get_weekday(&date)], g_date_get_day(&date),
             g_date_get_month(&date), g_date_get_year(&date));
}

void format_duration(int minutes, char *out, size_t out_size) {
    if (minutes % 60 == 0) snprintf(out, out_size, "%d giờ", minutes / 60);
    else if (minutes < 60) snprintf(out, out_size, "%d phút", minutes);
    else snprintf(out, out_size, "%d giờ %d phút", minutes / 60, minutes % 60);
}

gint64 server_now(void) {
    return (gint64)time(NULL) + (app.client == NULL ? 0 : cc_clock_offset(app.client));
}
