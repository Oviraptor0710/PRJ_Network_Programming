#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include "dispatch.h"
#include "codec.h"
#include "framer.h"
#include "net.h"
#include "size_limits.h"
#include "status.h"

// Tách một dòng thành các trường rồi chuyển cho dispatch_command.
static void process_line(client_t *client, char *line) {
    char *fields[MAX_FIELD_COUNT];
    size_t field_count;

    status_t status = codec_split(line, fields, MAX_FIELD_COUNT, &field_count);
    if (status == STATUS_WRONG_FIELD_COUNT) {
        send_response(client, "0", STATUS_WRONG_FIELD_COUNT, "Quá nhiều trường", NULL, 0);
        return;
    }
    if (status != STATUS_OK) {
        send_response(client, "0", STATUS_BAD_SYNTAX, "Sai cú pháp", NULL, 0);
        return;
    }
    dispatch_command(client, fields, field_count);
}

void handle_client(int client_socket) {
    client_t client = { .socket = client_socket, .state = STATE_CONNECTED, .should_close = false };

    framer_t framer;
    framer_init(&framer, true);   // server bỏ CR trước LF để gõ tay bằng nc vẫn dùng được

    char buffer[RECV_BUFFER_SIZE];
    char line[MAX_LINE_SIZE];

    while (!client.should_close) {
        // Không recv quá chỗ trống của framer
        size_t free_size = framer_free_size(&framer);
        ssize_t bytes_recv = recv(client_socket, buffer, free_size, 0);
        if (bytes_recv <= 0) break;   // client đóng kết nối hoặc socket lỗi

        if (framer_feed(&framer, buffer, (size_t)bytes_recv) != STATUS_OK) break;

        // Một lần recv có thể mang nhiều dòng: lấy đến khi hết
        while (!client.should_close) {
            size_t line_length;
            framer_result_t result = framer_next_line(&framer, line, sizeof(line), &line_length);
            if (result == FRAMER_NEED_MORE_DATA) break;

            if (result == FRAMER_LINE_TOO_LONG) {
                send_response(&client, "0", STATUS_LINE_TOO_LONG, "Dòng quá dài", NULL, 0);
                continue;
            }
            process_line(&client, line);
        }
    }
}
