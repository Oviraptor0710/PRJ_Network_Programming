#include <stdarg.h>
#include <string.h>
#include "app.h"

// Đường từ màn hình xuống server. cc_request và cc_connect chặn luồng gọi nên chạy trên luồng phụ, kết quả về luồng giao diện
// bằng g_idle_add(). Màn hình không gọi thẳng hai hàm đó.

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
    app.running_requests--;
    if (job->result != 0) {
        memset(&job->response, 0, sizeof(job->response));   // code 0: không có phản hồi
        // -2 khi vẫn còn kết nối là yêu cầu quá dài; mọi trường hợp khác là rớt mạng hoặc server im lặng quá hạn
        if (job->result == -2 && cc_is_connected(app.client) && !app.is_reconnecting) {
            show_toast("Thông tin nhập quá dài, hãy rút gọn rồi thử lại", true);
        }
        else {
            connection_lost();
        }
    }
    if (job->done != NULL) job->done(&job->response, job->data);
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
    app.running_requests++;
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

// ---------- Kết nối tới server ----------

typedef struct {
    char *host;
    int port;
    connected_fn done;
    gpointer data;
    bool is_connected;
} connect_job_t;

static gboolean connect_finished(gpointer pointer) {
    connect_job_t *job = pointer;
    app.running_requests--;
    job->done(job->is_connected, job->data);
    g_free(job->host);
    g_free(job);
    return G_SOURCE_REMOVE;
}

static gpointer connect_thread(gpointer pointer) {
    connect_job_t *job = pointer;
    job->is_connected = cc_connect(app.client, job->host, job->port, CLIENT_NAME) == 0;
    g_idle_add(connect_finished, job);
    return NULL;
}

void connect_async(const char *host, int port, connected_fn done, gpointer data) {
    connect_job_t *job = g_new0(connect_job_t, 1);
    job->host = g_strdup(host);
    job->port = port;
    job->done = done;
    job->data = data;
    app.running_requests++;
    g_thread_unref(g_thread_new("connect", connect_thread, job));
}

// ---------- Phản hồi lỗi ----------

bool report_error(const cc_response_t *response) {
    if (response->code == 0) return true;   // mất kết nối: connection_lost đã báo
    if (response->code < 200) return false;
    char *text = g_strdup_printf("%s (mã %d)", cc_text(response), response->code);
    show_toast(text, true);
    g_free(text);
    return true;
}
