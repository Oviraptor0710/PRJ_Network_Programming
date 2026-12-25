// include guard
#ifndef CLIENT_CORE_CLIENT_CORE_H
#define CLIENT_CORE_CLIENT_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "size_limits.h"

// Lõi mạng dùng chung cho client dòng lệnh và client GTK (docs/project-plan.md mục 2, "Client: luồng chính + luồng nhận").
// Một luồng nhận duy nhất gọi recv(): ghép dòng bằng framer, khớp phản hồi RES/ROW với request id đang chờ, và chuyển
// tin PUSH cho hàm gọi lại. Giao diện không bao giờ gọi recv trực tiếp. Hàm cc_request chặn luồng gọi đến khi có
// phản hồi; GTK gọi nó từ luồng phụ rồi đưa kết quả về luồng giao diện bằng g_idle_add().

#define CC_DEFAULT_PORT 5500
#define CC_DISCOVERY_PORT 5501
#define CC_REQUEST_TIMEOUT_SECONDS 30
#define CC_RECONNECT_ATTEMPTS 3
#define CC_RECONNECT_DELAY_SECONDS 2
#define CC_PROTOCOL_VERSION "1"

// Một dòng đã tách trường và giải mã %XX. Các con trỏ trong fields trỏ vào buffer.
typedef struct {
    char *buffer;
    char *fields[MAX_FIELD_COUNT];
    size_t count;
} cc_line_t;

// Phản hồi của một yêu cầu: dòng RES và (với mã 101) các dòng ROW theo sau.
typedef struct {
    int code;              // mã trong dòng RES (100, 101, 2xx, 3xx, 9xx)
    cc_line_t head;        // fields[0]="RES", [1]=request id, [2]=mã, [3]=text, [4...]=trường thêm
    cc_line_t *rows;       // fields[0]="ROW", [1]=request id, [2...]=trường dữ liệu
    size_t row_count;
} cc_response_t;

// Trường thứ index (từ 0) sau text của dòng RES, hoặc "" nếu không có
const char *cc_field(const cc_response_t *response, size_t index);
// Text (mô tả ngắn) của dòng RES
const char *cc_text(const cc_response_t *response);
// Trường thứ index (từ 0) của dòng ROW thứ row, hoặc "" nếu không có
const char *cc_row_field(const cc_response_t *response, size_t row, size_t index);
// Giải phóng mọi bộ nhớ của phản hồi (an toàn khi gọi hai lần hoặc trên phản hồi rỗng)
void cc_response_free(cc_response_t *response);

// Hàm gọi lại khi có tin PUSH: fields[0] = "PUSH", fields[1] = loại tin. Chạy trên luồng nhận; con trỏ chỉ dùng được
// trong lúc hàm chạy. Giao diện GTK phải chép dữ liệu rồi đẩy về luồng chính bằng g_idle_add().
typedef void (*cc_push_fn)(const char *const fields[], size_t count, void *user);
// Gọi một lần khi kết nối đóng (server đóng, mạng rớt hoặc cc_close). Chạy trên luồng nhận hoặc luồng gọi cc_close.
typedef void (*cc_closed_fn)(void *user);

typedef struct cc_client cc_client_t;

cc_client_t *cc_create(cc_push_fn on_push, cc_closed_fn on_closed, void *user);

// Kết nối TCP tới host:port, chạy luồng nhận và gửi HELLO. Trả 0 nếu thành công, -1 nếu không kết nối được hoặc
// quá hạn, hoặc mã phản hồi (304...) nếu server từ chối HELLO. client_name: tên gửi trong HELLO (ví dụ "cli-0.1").
int cc_connect(cc_client_t *client, const char *host, int port, const char *client_name);

// Kết nối lại sau khi rớt mạng (docs/decisions.md ADR-005): thử tối đa CC_RECONNECT_ATTEMPTS lần tới địa chỉ của cc_connect
// gần nhất, cách nhau CC_RECONNECT_DELAY_SECONDS giây, rồi RESUME bằng token của lần LOGIN/RESUME trước. Chặn luồng gọi nên GTK gọi từ
// luồng phụ; không gọi từ hàm on_closed (luồng nhận). Trong lúc này cc_request từ luồng khác trả -2 ngay.
// Trả CC_RECONNECT_OK (session là phản hồi RESUME, người gọi giải phóng), CC_RECONNECT_LOGIN_REQUIRED nếu đã nối lại nhưng server
// không nhận token (hết hạn, server khởi động lại), hoặc CC_RECONNECT_FAILED nếu không nối được (gọi lại được).
typedef enum { CC_RECONNECT_OK, CC_RECONNECT_LOGIN_REQUIRED, CC_RECONNECT_FAILED } cc_reconnect_t;
cc_reconnect_t cc_reconnect(cc_client_t *client, cc_response_t *session);

// Có token để RESUME hay không. Token bị xóa khi LOGOUT, khi bị PUSH|SESSION|KICKED và khi server từ chối RESUME.
bool cc_has_session(cc_client_t *client);

// Gửi một yêu cầu rồi chờ phản hồi. command: tên lệnh ("LOGIN"); args: các trường sau request id (chưa thoát ký tự, hàm tự
// thoát). Trả 0 nếu nhận được phản hồi (xem response->code), -1 nếu mất kết nối hoặc quá timeout_seconds,
// -2 nếu yêu cầu quá dài hoặc chưa kết nối. Mỗi lần chỉ một yêu cầu chờ trên một client; lời gọi khác chờ lượt.
// Người gọi giải phóng response bằng cc_response_free khi trả 0.
int cc_request(cc_client_t *client, const char *command, const char *const args[], size_t arg_count,
               cc_response_t *response, int timeout_seconds);

bool cc_is_connected(const cc_client_t *client);

// Số giây giữ ghế server báo trong HELLO (mặc định 900 nếu chưa kết nối), và độ lệch đồng hồ
// (giờ server - giờ máy) để hiện đếm ngược cho đúng.
int cc_hold_seconds(const cc_client_t *client);
int64_t cc_clock_offset(const cc_client_t *client);

// Đóng kết nối và dừng luồng nhận. Gọi nhiều lần được.
void cc_close(cc_client_t *client);
// cc_close rồi giải phóng client. Không dùng client sau đó.
void cc_destroy(cc_client_t *client);

// ---------- Tìm server trong LAN bằng UDP broadcast (docs/protocol.md mục 7.7) ----------

// Gửi "DISCOVER|<id>" tới 255.255.255.255:udp_port (hoặc broadcast_address nếu không NULL, ví dụ "127.0.0.1" khi kiểm thử)
// và chờ timeout_ms mili giây. Trả 0 và điền host (địa chỉ người trả lời) và *tcp_port nếu tìm được, -1 nếu không.
int cc_discover(const char *broadcast_address, int udp_port, int timeout_ms, char *host, size_t host_size,
                int *tcp_port);

// ---------- Tiện ích hiển thị ----------

// Giờ Unix -> "dd/mm/yyyy HH:MM" theo giờ Việt Nam (GMT+7). Giá trị không phải số thì chép nguyên văn.
void cc_format_time(const char *unix_text, char *out, size_t out_size);

// Số tiền VND -> "1.250.000 đ". Giá trị không phải số thì chép nguyên văn.
void cc_format_money(const char *amount_text, char *out, size_t out_size);

// Dựng trang HTML in được của một vé từ phản hồi lệnh TICKET (protocol.md mục 7.4, phản hồi 100: 15 trường sau OK).
// Trả 0 nếu thành công, -1 nếu phản hồi không phải vé hoặc out nhỏ.
int cc_ticket_to_html(const cc_response_t *ticket, char *out, size_t out_size);

// Ghi trang HTML của vé ra file path. Trả 0 nếu thành công, -1 nếu lỗi.
int cc_export_ticket(const cc_response_t *ticket, const char *path);

#endif
