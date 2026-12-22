#include <stdarg.h>
#include "app.h"

// ---------- Tiện ích ----------

void set_status(const char *text) {
    gtk_label_set_text(GTK_LABEL(app.status), text);
}

void show_message(GtkMessageType type, const char *text) {
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(app.window), GTK_DIALOG_MODAL, type, GTK_BUTTONS_OK, "%s", text);
    gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
}

bool confirm(const char *text) {
    GtkWidget *dialog = gtk_message_dialog_new(GTK_WINDOW(app.window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION,
                                               GTK_BUTTONS_YES_NO, "%s", text);
    int answer = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    return answer == GTK_RESPONSE_YES;
}

const char *entry_text(GtkWidget *entry) {
    return gtk_entry_get_text(GTK_ENTRY(entry));
}

GtkWidget *labeled(GtkWidget *grid, int row, const char *label, GtkWidget *widget) {
    gtk_grid_attach(GTK_GRID(grid), gtk_label_new(label), 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), widget, 1, row, 1, 1);
    gtk_widget_set_hexpand(widget, TRUE);
    return widget;
}

GtkWidget *entry_with(const char *text) {
    GtkWidget *entry = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(entry), text);
    return entry;
}

// Danh sách chỉ đọc nhiều cột chuỗi, bọc trong ô cuộn
GtkWidget *make_list(GtkListStore **store, const char *const titles[], size_t count, GtkWidget **view_out) {
    GType types[32];
    for (size_t i = 0; i < count; i++) types[i] = G_TYPE_STRING;
    *store = gtk_list_store_newv((gint)count, types);
    GtkWidget *view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(*store));
    for (size_t i = 0; i < count; i++) {
        GtkCellRenderer *renderer = gtk_cell_renderer_text_new();
        GtkTreeViewColumn *column = gtk_tree_view_column_new_with_attributes(titles[i], renderer, "text", (gint)i, NULL);
        gtk_tree_view_column_set_resizable(column, TRUE);
        gtk_tree_view_append_column(GTK_TREE_VIEW(view), column);
    }
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_container_add(GTK_CONTAINER(scroll), view);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_widget_set_hexpand(scroll, TRUE);
    if (view_out != NULL) *view_out = view;
    return scroll;
}

// Giá trị cột col của dòng đang chọn (g_free sau khi dùng), hoặc NULL nếu chưa chọn dòng nào
char *selected_value(GtkWidget *view, int col) {
    GtkTreeModel *model;
    GtkTreeIter iter;
    if (!gtk_tree_selection_get_selected(gtk_tree_view_get_selection(GTK_TREE_VIEW(view)), &model, &iter)) return NULL;
    char *value = NULL;
    gtk_tree_model_get(model, &iter, col, &value, -1);
    return value;
}

// ---------- Yêu cầu bất đồng bộ ----------

typedef struct {
    char *command;
    char **args;
    size_t count;
    done_fn done;
    gpointer data;
    cc_response_t response;
    int result;
} job_t;

static gboolean job_finished(gpointer pointer) {
    job_t *job = pointer;
    if (job->result == 0) {
        if (job->done != NULL) job->done(&job->response, job->data);
    }
    else {
        set_status("Mất kết nối hoặc quá hạn chờ phản hồi");
    }
    cc_response_free(&job->response);
    g_free(job->command);
    g_strfreev(job->args);
    g_free(job);
    return G_SOURCE_REMOVE;
}

static gpointer job_thread(gpointer pointer) {
    job_t *job = pointer;
    job->result = cc_request(app.client, job->command, (const char *const *)job->args, job->count, &job->response,
                             CC_REQUEST_TIMEOUT_SECONDS);
    g_idle_add(job_finished, job);
    return NULL;
}

void request_start(done_fn done, gpointer data, const char *command, const char *const args[], size_t count) {
    job_t *job = g_new0(job_t, 1);
    job->command = g_strdup(command);
    job->done = done;
    job->data = data;
    job->count = count;
    job->args = g_new0(char *, count + 1);
    for (size_t i = 0; i < count; i++) job->args[i] = g_strdup(args[i]);
    g_thread_unref(g_thread_new("request", job_thread, job));
}

void request_async(done_fn done, gpointer data, const char *command, ...) {
    GPtrArray *args = g_ptr_array_new();
    va_list list;
    va_start(list, command);
    for (const char *arg = va_arg(list, const char *); arg != NULL; arg = va_arg(list, const char *)) {
        g_ptr_array_add(args, (gpointer)arg);
    }
    va_end(list);
    request_start(done, data, command, (const char *const *)args->pdata, args->len);
    g_ptr_array_free(args, TRUE);
}

// Phản hồi lỗi: hiện hộp thoại với text của server; trả true nếu là lỗi
bool report_error(const cc_response_t *response) {
    if (response->code < 200) return false;
    char *text = g_strdup_printf("%s (mã %d)", cc_text(response), response->code);
    show_message(GTK_MESSAGE_WARNING, text);
    g_free(text);
    return true;
}

const char *combo_text(GtkWidget *combo) {
    return gtk_combo_box_get_active_id(GTK_COMBO_BOX(combo));
}
