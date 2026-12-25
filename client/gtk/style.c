#include <fontconfig/fontconfig.h>
#include "app.h"

// ---------- Giao diện: phông chữ và bảng kiểu (client/gtk/assets) ----------

// Nạp phông đi kèm mà không cần cài vào máy. Thư mục tính từ vị trí file chạy (build/client_gtk) nên chạy từ đâu cũng được;
// không thấy thư mục thì GTK tự dùng phông của hệ thống.
static void load_fonts(void) {
    char *program = g_file_read_link("/proc/self/exe", NULL);
    if (program == NULL) return;
    char *build_dir = g_path_get_dirname(program);
    char *font_dir = g_build_filename(build_dir, "..", "client", "gtk", "assets", "fonts", NULL);
    if (g_file_test(font_dir, G_FILE_TEST_IS_DIR)) FcConfigAppFontAddDir(NULL, (const FcChar8 *)font_dir);
    g_free(font_dir);
    g_free(build_dir);
    g_free(program);
}

void load_style(void) {
    load_fonts();
    // Giao diện chỉ thiết kế cho nền sáng: cố định bộ Adwaita để máy đang dùng chủ đề tối vẫn đọc được chữ
    g_object_set(gtk_settings_get_default(), "gtk-theme-name", "Adwaita", "gtk-application-prefer-dark-theme", FALSE,
                 "gtk-font-name", "Be Vietnam Pro 10",
                 // WSL chỉ bật sẵn nút đóng; cần đủ ba nút như cửa sổ Windows
                 "gtk-decoration-layout", ":minimize,maximize,close", NULL);
    GtkCssProvider *provider = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(provider, "/vn/edu/flightbooking/style.css");
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(provider);
}
