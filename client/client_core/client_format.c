#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "client_core.h"

#define VIETNAM_UTC_OFFSET_SECONDS (7 * 3600)

// ---------- Hiển thị ----------

static bool is_number(const char *text) {
    if (*text == '\0') return false;
    for (; *text != '\0'; text++) {
        if (*text < '0' || *text > '9') return false;
    }
    return true;
}

void cc_format_time(const char *unix_text, char *out, size_t out_size) {
    if (!is_number(unix_text)) {
        snprintf(out, out_size, "%s", unix_text);
        return;
    }
    time_t shifted = (time_t)(atoll(unix_text) + VIETNAM_UTC_OFFSET_SECONDS);
    struct tm parts;
    if (gmtime_r(&shifted, &parts) == NULL || strftime(out, out_size, "%d/%m/%Y %H:%M", &parts) == 0) {
        snprintf(out, out_size, "%s", unix_text);
    }
}

void cc_format_money(const char *amount_text, char *out, size_t out_size) {
    if (!is_number(amount_text)) {
        snprintf(out, out_size, "%s", amount_text);
        return;
    }
    size_t length = strlen(amount_text);
    char grouped[64];
    size_t used = 0;
    for (size_t i = 0; i < length && used + 2 < sizeof(grouped); i++) {
        if (i > 0 && (length - i) % 3 == 0) grouped[used++] = '.';
        grouped[used++] = amount_text[i];
    }
    grouped[used] = '\0';
    snprintf(out, out_size, "%s đ", grouped);
}

// Ghi text vào out ở vị trí *used, thoát ký tự HTML. Trả false nếu hết chỗ.
static bool append_escaped(char *out, size_t out_size, size_t *used, const char *text) {
    for (; *text != '\0'; text++) {
        const char *replacement = NULL;
        switch (*text) {
            case '&': replacement = "&amp;"; break;
            case '<': replacement = "&lt;"; break;
            case '>': replacement = "&gt;"; break;
            case '"': replacement = "&quot;"; break;
            default: break;
        }
        size_t needed = replacement == NULL ? 1 : strlen(replacement);
        if (*used + needed + 1 > out_size) return false;
        if (replacement == NULL) out[(*used)++] = *text;
        else {
            memcpy(out + *used, replacement, needed);
            *used += needed;
        }
    }
    out[*used] = '\0';
    return true;
}

static bool append_raw(char *out, size_t out_size, size_t *used, const char *text) {
    size_t length = strlen(text);
    if (*used + length + 1 > out_size) return false;
    memcpy(out + *used, text, length + 1);
    *used += length;
    return true;
}

int cc_ticket_to_html(const cc_response_t *ticket, char *out, size_t out_size) {
    if (ticket->code != 100 || ticket->head.count < 4 + 15) return -1;
    char depart[32], arrive[32], issued[32], price[48];
    cc_format_time(cc_field(ticket, 8), depart, sizeof(depart));
    cc_format_time(cc_field(ticket, 9), arrive, sizeof(arrive));
    cc_format_time(cc_field(ticket, 14), issued, sizeof(issued));
    cc_format_money(cc_field(ticket, 12), price, sizeof(price));

    // Nhãn và giá trị theo thứ tự hiển thị
    const char *rows[][2] = {
        { "Số vé", cc_field(ticket, 0) }, { "Mã đặt chỗ", cc_field(ticket, 1) },
        { "Hành khách", cc_field(ticket, 2) }, { "Số giấy tờ", cc_field(ticket, 3) },
        { "Hãng bay", cc_field(ticket, 4) }, { "Chuyến bay", cc_field(ticket, 5) },
        { "Từ", cc_field(ticket, 6) }, { "Đến", cc_field(ticket, 7) },
        { "Giờ đi (giờ Việt Nam)", depart }, { "Giờ đến (giờ Việt Nam)", arrive },
        { "Ghế", cc_field(ticket, 10) }, { "Hạng", cc_field(ticket, 11) },
        { "Giá vé", price }, { "Trạng thái", cc_field(ticket, 13) }, { "Giờ cấp vé", issued },
    };
    size_t used = 0;
    out[0] = '\0';
    bool ok = append_raw(out, out_size, &used,
        "<!doctype html>\n<html lang=\"vi\"><head><meta charset=\"utf-8\"><title>Vé điện tử ")
        && append_escaped(out, out_size, &used, cc_field(ticket, 0))
        && append_raw(out, out_size, &used,
        "</title><style>body{font-family:sans-serif;max-width:34em;margin:2em auto}"
        "table{border-collapse:collapse;width:100%}th,td{border:1px solid #888;padding:.4em .6em;text-align:left}"
        "th{width:40%;background:#f0f0f0}@media print{body{margin:0}}</style></head><body>"
        "<h1>Vé máy bay điện tử</h1><table>");
    for (size_t i = 0; ok && i < sizeof(rows) / sizeof(rows[0]); i++) {
        ok = append_raw(out, out_size, &used, "<tr><th>") && append_escaped(out, out_size, &used, rows[i][0])
          && append_raw(out, out_size, &used, "</th><td>") && append_escaped(out, out_size, &used, rows[i][1])
          && append_raw(out, out_size, &used, "</td></tr>");
    }
    ok = ok && append_raw(out, out_size, &used,
        "</table><p>Vui lòng mang theo giấy tờ tùy thân khi làm thủ tục. Nhấn Ctrl+P để in.</p></body></html>\n");
    return ok ? 0 : -1;
}

int cc_export_ticket(const cc_response_t *ticket, const char *path) {
    char *html = malloc(16384);
    if (html == NULL) return -1;
    int result = cc_ticket_to_html(ticket, html, 16384);
    if (result == 0) {
        FILE *file = fopen(path, "w");
        if (file == NULL) result = -1;
        else {
            if (fputs(html, file) == EOF) result = -1;
            if (fclose(file) != 0) result = -1;
        }
    }
    free(html);
    return result;
}
