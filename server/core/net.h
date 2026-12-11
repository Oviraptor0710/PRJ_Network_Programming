// include guard
#ifndef SERVER_CORE_NET_H
#define SERVER_CORE_NET_H

#include <stddef.h>

// Xử lý một client, chạy trong luồng riêng và trả về khi xong với client đó.
// Định nghĩa ở file khác; net.c chỉ gọi. net.c đóng socket sau khi hàm trả về,
// nên hàm này KHÔNG được close(client_socket).
void handle_client(int client_socket);

// Mở cổng, nhận client, mỗi client một luồng chạy handle_client.
// Không bao giờ trả về khi chạy bình thường. Trả -1 nếu không mở được cổng.
// Khi đã đủ max_clients, client mới nhận RES|0|903|... rồi bị đóng, không tạo luồng.
int net_serve(int port, int max_clients);

// Gửi đủ `size` byte (send có thể gửi thiếu). Trả 0 nếu xong, -1 nếu socket lỗi.
int net_send_all(int socket, const char *data, size_t size);

#endif
