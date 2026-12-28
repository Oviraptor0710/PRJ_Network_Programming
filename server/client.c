#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include "dispatch.h"
#include "codec.h"
#include "conn.h"
#include "framer.h"
#include "log.h"
#include "net.h"
#include "session.h"
#include "size_limits.h"
#include "status.h"

// Ghi "ip:cổng" của client vào out; không lấy được thì ghi "unknown".
static void format_peer(int socket, char *out, size_t out_size) {
    struct sockaddr_in address;
    socklen_t length = sizeof(address);
    if (getpeername(socket, (struct sockaddr*)&address, &length) == -1) {
        snprintf(out, out_size, "unknown");
        return;
    }
    char ip[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &address.sin_addr, ip, sizeof(ip));
    snprintf(out, out_size, "%s:%d", ip, ntohs(address.sin_port));
}

// Tách một dòng thành các trường rồi chuyển cho dispatch_command.
// line_length: số byte thật sự nhận được của dòng, không tính '\0' ở cuối.
static void process_line(client_t *client, char *line, size_t line_length) {
    char *fields[MAX_FIELD_COUNT];
    size_t field_count;

    // Ghi log trước khi tách: codec_split sửa trực tiếp trong `line` (thay '|' bằng '\0', giải %XX)
    char command[COMMAND_NAME_SIZE];
    log_extract_command(line, command, sizeof(command));
    log_message(client->conn.socket, client->peer, LOG_RECV, command, line);

    // Lỗi trước khi đọc được request id thì phản hồi dùng request id 0 (protocol.md mục 4)
    request_t unreadable_request = { .id = "0", .command = command };

    // Dòng có byte 0 thô ở giữa: codec_split chỉ thấy phần trước nó, nên phải từ chối ở đây (protocol.md mục 3).
    // Dạng đã thoát (%00) do codec_split từ chối.
    if (strlen(line) != line_length) {
        send_response(client, &unreadable_request, STATUS_BAD_SYNTAX, "Sai cú pháp", NULL, 0);
        return;
    }

    status_t status = codec_split(line, fields, MAX_FIELD_COUNT, &field_count);
    if (status == STATUS_WRONG_FIELD_COUNT) {
        send_response(client, &unreadable_request, STATUS_WRONG_FIELD_COUNT, "Quá nhiều trường", NULL, 0);
        return;
    }
    if (status != STATUS_OK) {
        send_response(client, &unreadable_request, STATUS_BAD_SYNTAX, "Sai cú pháp", NULL, 0);
        return;
    }
    dispatch_command(client, fields, field_count);
}

void handle_client(int client_socket) {
    client_t client = { .state = STATE_CONNECTED, .user_id = 0, .should_close = false };
    conn_init(&client.conn, client_socket);
    format_peer(client_socket, client.peer, sizeof(client.peer));
    log_info("fd=%d %s CONNECT", client_socket, client.peer);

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
                // Dòng quá dài không được lưu nên không có nội dung để ghi và không biết lệnh nào
                log_info("fd=%d %s RECV (dòng quá dài, bỏ qua)", client_socket, client.peer);
                request_t too_long_request = { .id = "0", .command = "" };
                send_response(&client, &too_long_request, STATUS_LINE_TOO_LONG, "Dòng quá dài", NULL, 0);
                continue;
            }
            process_line(&client, line, line_length);
        }
    }
    // Phải gỡ phiên trước khi net.c đóng socket, kẻo fd bị tái dùng mà phiên cũ còn trỏ vào nó
    if (client.state == STATE_AUTHENTICATED) {
        session_detach(client.user_id, &client.conn);
    }
    conn_destroy(&client.conn);   // sau session_detach: từ đây không luồng nào còn giữ con trỏ tới conn
    log_info("fd=%d %s CLOSE", client_socket, client.peer);
}
