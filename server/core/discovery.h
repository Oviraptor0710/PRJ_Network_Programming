// include guard
#ifndef SERVER_CORE_DISCOVERY_H
#define SERVER_CORE_DISCOVERY_H

#include <stddef.h>

// Trả lời tin tìm server trong mạng LAN bằng UDP (docs/project-plan.md commit #30, docs/protocol.md mục 7.7).
// Client broadcast "DISCOVER|<id>\n" tới cổng UDP discovery; server trả đúng người gửi "RES|<id>|100|OK|<cổng TCP>\n".
// Dùng sendto/recvfrom (chương 2.4, udp_sender.c và udp_receiver.c).

// Soạn phản hồi cho một datagram request. Trả độ dài phản hồi (không tính '\0'), hoặc 0 nếu request không phải
// DISCOVER hợp lệ (khi đó server không trả lời, để không bị dùng làm công cụ phản xạ). Công khai để kiểm thử.
size_t discovery_build_reply(const char *request, size_t request_length, int tcp_port, char *reply, size_t reply_size);

// Mở cổng UDP udp_port ngay trong luồng gọi, rồi tạo luồng nền (detached) trả lời. Trả 0 nếu thành công, -1 nếu không
// mở được cổng hoặc không tạo được luồng. udp_port = 0 thì không làm gì và trả 0 (tắt discovery).
int discovery_start(int udp_port, int tcp_port);

#endif
