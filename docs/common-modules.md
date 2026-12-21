# Thư mục `common/`: đầu vào, đầu ra và liên kết giữa các file

Tài liệu này trả lời ba câu hỏi cho từng file trong `common/` trước khi viết code: **nhận gì vào, trả gì ra, và dùng/được dùng bởi ai**. Danh sách file lấy từ [decisions.md](decisions.md) (ADR-002), kích thước lấy từ [c-conventions.md](c-conventions.md) mục 3.3, định dạng dòng lấy từ [protocol.md](protocol.md) mục 2–4.

> Các chữ ký hàm của `str`, `codec` ở mục 2 là **đề xuất ban đầu**, chốt khi bắt tay viết file đó. Chữ ký của `status` đã có trong `common/status.h`. `framer` ở mục 3 là thiết kế đủ chi tiết để code ngay.

## 1. Bản đồ phụ thuộc

```
size_limits.h (chỉ #define, không include gì)
status.h/.c   (không include gì của dự án)
     ▲
str.h/.c   ──► status.h
     ▲
codec.h/.c ──► status.h, size_limits.h, str.h
framer.h/.c ─► status.h, size_limits.h        (KHÔNG dùng codec)
```

| File | Include | Được dùng bởi |
|---|---|---|
| `size_limits.h` | không | mọi file bên dưới, server, client |
| `status.h/.c` | không | mọi hàm có thể lỗi |
| `str.h/.c` | `status.h` | `codec`, handler của server, client |
| `codec.h/.c` | `status.h`, `size_limits.h`, `str.h` | server `dispatch`, handler, `client_core` |
| `framer.h/.c` | `status.h`, `size_limits.h` | server `core/net`, `client_core` (luồng nhận) |

Quy tắc: `common/` chỉ include thư viện chuẩn C và POSIX. Không include gì của `server/` hay `client/`. `framer` và `codec` **độc lập nhau**: `framer` chỉ cắt dòng, không hiểu dấu `|`; `codec` chỉ xử lý một dòng đã cắt sẵn, không biết dòng đến từ đâu. Nhờ vậy test được từng cái riêng.

Thứ tự nên viết (mỗi file xong thì `make test` được ngay): `size_limits.h` → `status.c` → `str` → **`framer`** → `codec`.

## 2. Từng file làm gì

| File | Đầu vào | Đầu ra | Ghi chú |
|---|---|---|---|
| `size_limits.h` | không | các hằng `MAX_LINE_SIZE` (4096), `MAX_FIELD_COUNT` (64), `RECV_BUFFER_SIZE` (8192), `COMMAND_NAME_SIZE` (16), `REQUEST_ID_SIZE` (11), `RESPONSE_CODE_SIZE` (4) và các hằng `_SIZE` khác | Chỉ `#define`, không có `.c` |
| `status.c` | `status_t` | `const char *` mô tả tiếng Việt (`status_text`) | `status.h` đã xong; còn thiếu `status.c` |
| `str` | chuỗi nguồn, buffer đích kèm kích thước | `status_t` (`ST_OK` hoặc `ST_TRUNCATED`); số qua tham số ra | Chữ ký ở c-conventions mục 3.2 |
| `codec` (đề xuất) | **một dòng** đã bỏ LF, hoặc các trường cần ghép | trường đã tách và đã giải mã `%XX`; hoặc dòng đã ghép, thoát ký tự, có LF | Xem 2.1 |
| `framer` | từng mảng byte bất kỳ từ `recv` | từng dòng hoàn chỉnh | Xem mục 3 |

### 2.1. Đề xuất chữ ký cho `codec`

```c
// Tách một dòng (không có LF) thành các trường, rồi giải mã %XX từng trường.
// Sửa trực tiếp trong `line`: thay '|' bằng '\0', fields[i] trỏ vào `line`.
// Lỗi: ST_BAD_SYNTAX (% sai), ST_WRONG_FIELD_COUNT (quá MAX_FIELD_COUNT).
status_t codec_split(char *line, char *fields[], size_t max_fields, size_t *field_count);

// Thoát ký tự một trường: % | CR LF và ký tự điều khiển -> %XX. Ghi vào `out`.
// Lỗi: ST_TRUNCATED nếu không vừa `out_size`.
status_t codec_escape(const char *field, char *out, size_t out_size);

// Ghép các trường thành một dòng hoàn chỉnh "a|b|c\n" (có thoát ký tự, đã chặn quá MAX_LINE_SIZE).
// Lỗi: ST_LINE_TOO_LONG.
status_t codec_join(const char *const fields[], size_t field_count, char *out, size_t out_size, size_t *out_len);
```

## 3. `framer`: ghép bản tin từ dòng byte TCP

### 3.1. Vấn đề cần giải

TCP là **dòng byte, không có ranh giới bản tin**. Một lần `recv` có thể trả:

| Trường hợp | Ví dụ byte nhận được qua các lần `recv` |
|---|---|
| Nửa dòng | `LOGIN\|2\|hi` rồi `en\|mat\n` |
| Đúng một dòng | `PING\|3\n` |
| Nhiều dòng một lần | `PING\|3\nPING\|4\nSEA` (cuối là phần đầu dòng sau) |
| Dòng quá dài | 5000 byte không có `\n` |

Nhiệm vụ của `framer`: **nhận byte vụn, nhả ra từng dòng trọn vẹn**, nhớ phần dư giữa các lần. Quy tắc dòng ở [protocol.md](protocol.md) mục 1 và 4: kết thúc bằng một byte LF (`\n`), tối đa **4096 byte tính cả LF**, tức nội dung tối đa 4095 byte.

### 3.2. Đầu vào và đầu ra

```
        recv()                  framer_feed()             framer_next_line()
 socket ───────► data, data_size ──────────► [bộ đệm ] ──────────────► line (có '\0', không có LF)
                                              nhớ phần dư              + kết quả: có dòng / cần thêm / quá dài
```

| | Nội dung |
|---|---|
| **Vào** | mảng byte `data` dài `data_size` (từ `recv` ở server hoặc client). Có thể rỗng, không có `'\0'`, có thể chứa nhiều dòng |
| **Ra** | một dòng mỗi lần gọi `framer_next_line`: chuỗi kết thúc `'\0'`, **đã bỏ LF**, (server) đã bỏ CR ngay trước LF |
| **Trạng thái giữ lại** | byte chưa đủ một dòng; cờ "đang bỏ qua phần còn lại của dòng quá dài" |
| **Không làm** | không gọi `recv`/`send`, không tách `\|`, không giải mã `%XX`, không biết lệnh nào. Việc đó của `codec` và `dispatch` |

### 3.3. Giao diện đề xuất (`common/framer.h`)

```c
// include guard
#ifndef COMMON_FRAMER_H
#define COMMON_FRAMER_H

#include <stdbool.h>
#include <stddef.h>
#include "size_limits.h"
#include "status.h"

// Kết quả của framer_next_line. Không dùng status_t vì "cần thêm dữ liệu" không phải lỗi.
typedef enum {
    FRAMER_LINE,        // đã lấy được một dòng vào `line`
    FRAMER_NEED_MORE,   // chưa đủ một dòng, hãy recv thêm
    FRAMER_TOO_LONG     // vừa gặp dòng quá dài; framer sẽ tự bỏ phần còn lại đến LF kế tiếp
} framer_result_t;

typedef struct {
    char buffer[RECV_BUFFER_SIZE];   // byte đã nhận, chưa trả ra
    size_t buffered_len;            // số byte đang dùng trong buffer
    bool skipping;                   // đang bỏ qua phần còn lại của dòng quá dài
    bool strip_cr;                   // server: bỏ CR ngay trước LF (protocol.md mục 2); client: false
} framer_t;

// Đặt về trạng thái rỗng. Gọi một lần khi tạo kết nối.
void framer_init(framer_t *framer, bool strip_cr);

// Số byte còn trống. Người gọi PHẢI recv không quá số này.
size_t framer_free_size(const framer_t *framer);

// Nối `data_size` byte vào bộ đệm.
// Lỗi: ST_TRUNCATED nếu data_size > framer_free_size() (lỗi của người gọi, không phải của client mạng).
status_t framer_feed(framer_t *framer, const char *data, size_t data_size);

// Lấy dòng kế tiếp. `line_size` phải >= MAX_LINE_SIZE.
// FRAMER_LINE: *line_length là độ dài không tính '\0'. Gọi lại cho đến khi ra FRAMER_NEED_MORE.
// FRAMER_TOO_LONG: trả đúng một lần cho mỗi dòng quá dài; `line` không dùng được.
framer_result_t framer_next_line(framer_t *framer, char *line, size_t line_size, size_t *line_length);

#endif
```

Struct nằm trên stack hoặc trong struct kết nối (M7 ở c-conventions). Không cấp phát động, nên không cần `framer_destroy`.

### 3.4. Cách dùng ở hai phía

Vòng đọc **giống nhau** ở server (mỗi kết nối một luồng) và client (luồng nhận):

```c
framer_t framer;
framer_init(&framer, true);                 // server: true; client: false

char buffer[RECV_BUFFER_SIZE];
char line[MAX_LINE_SIZE];

while (1) {
    size_t room = framer_free_size(&framer);
    int bytes_recv = recv(client_socket, buffer, room, MSG_NOSIGNAL);
    if (bytes_recv <= 0) break;             // đóng kết nối hoặc lỗi

    if (framer_feed(&framer, buffer, (size_t)bytes_recv) != ST_OK) break;

    size_t line_length;
    framer_result_t result;
    while ((result = framer_next_line(&framer, line, sizeof(line), &line_length)) != FRAMER_NEED_MORE) {
        if (result == FRAMER_TOO_LONG) {
            // server: gửi RES|0|303|...; client: coi là lỗi giao thức, đóng kết nối
            continue;
        }
        // result == FRAMER_LINE: chuyển `line` cho codec_split rồi dispatch
    }
}
```

Quan trọng: **vòng trong phải chạy đến khi `FRAMER_NEED_MORE`**, vì một lần `recv` có thể mang nhiều dòng; thoát sớm thì các dòng còn lại nằm chờ cho đến lần `recv` sau.

| Phía | Gọi từ | Sau khi có dòng |
|---|---|---|
| Server | `core/net`, luồng của từng kết nối | `codec_split` → `dispatch_command` (if/else theo tên lệnh) |
| Client | `client_core`, luồng nhận | `codec_split` → khớp `request id` trong bảng yêu cầu đang chờ, hoặc xử lý `PUSH` |

**Luồng:** `framer_t` thuộc về **một** luồng đọc, không cần khóa. Phía gửi (`conn_send` với `send_mutex`) hoàn toàn tách riêng, `framer` không liên quan.

### 3.5. Thuật toán gợi ý

Dùng đúng kỹ thuật ở [STYLE.md](STYLE.md) mục 3.5 (bộ đệm cố định + `buffered_len`, tìm `'\n'`, `memmove` phần dư):

1. `framer_feed`: kiểm tra chỗ trống, `memcpy` vào `buffer + buffered_len`, tăng `buffered_len`.
2. `framer_next_line`:
   - Nếu `skipping`: tìm `'\n'` trong `buffer`. Có thì bỏ mọi byte đến hết nó, đặt `skipping = false`, rồi tiếp tục như bình thường. Không có thì bỏ **toàn bộ** `buffer` (`buffered_len = 0`) và trả `FRAMER_NEED_MORE`.
   - Tìm `'\n'` bằng `memchr` (không dùng `strchr`: dữ liệu mạng không có `'\0'` kết thúc).
   - Thấy ở vị trí `pos`: độ dài dòng gồm LF là `pos + 1`. Nếu `pos + 1 > MAX_LINE_SIZE` thì quá dài.
   - Không thấy: nếu `buffered_len >= MAX_LINE_SIZE` thì đã quá 4095 byte nội dung mà chưa có LF: quá dài. Ngược lại trả `FRAMER_NEED_MORE`.
   - Hợp lệ: chép `pos` byte vào `line`, nếu `strip_cr` và byte cuối là `'\r'` thì bỏ nó, đặt `'\0'`, `memmove` phần dư lên đầu, giảm `buffered_len`, trả `FRAMER_LINE`.
   - Quá dài: nếu đã thấy LF thì bỏ dòng đó cho tới hết LF, trả `FRAMER_TOO_LONG`. Nếu chưa thấy LF thì `buffered_len = 0`, `skipping = true`, trả `FRAMER_TOO_LONG`.
3. `RECV_BUFFER_SIZE` = 8192 gấp đôi một dòng nên luôn đủ chỗ giữ phần dư của dòng sau (c-conventions mục 3.3).

### 3.6. Ca kiểm thử cho `make test`

Viết `tests/test_framer.c` bằng `assert` (ADR-008), không cần mạng, chỉ gọi `framer_feed` với chuỗi cho trước:

| # | Đưa vào | Mong đợi |
|---|---|---|
| 1 | `"PING\|1\n"` một lần | 1 dòng `PING\|1`, rồi `NEED_MORE` |
| 2 | `"PI"`, `"NG\|1"`, `"\n"` | `NEED_MORE`, `NEED_MORE`, rồi 1 dòng `PING\|1` |
| 3 | `"A\nB\nC"` một lần | dòng `A`, dòng `B`, rồi `NEED_MORE` (`C` còn chờ) |
| 4 | gửi từng byte một cho `"HELLO\|1\n"` | đúng 1 dòng ở byte cuối |
| 5 | dòng rỗng `"\n"` | 1 dòng độ dài 0 (codec sẽ từ chối, framer thì không) |
| 6 | `"X\r\n"`, `strip_cr = true` | dòng `X`; với `strip_cr = false` thì dòng `X\r` |
| 7 | 4095 byte `'a'` rồi `'\n'` | `FRAMER_LINE` (đúng biên 4096 tính cả LF) |
| 8 | 4096 byte `'a'` rồi `'\n'` | `FRAMER_TOO_LONG` đúng một lần |
| 9 | 6000 byte `'a'` chia nhiều lần, sau đó `"\nOK\n"` | `TOO_LONG` một lần, sau đó dòng `OK` (phục hồi sau khi bỏ dòng dài) |
| 10 | `framer_feed` quá chỗ trống | `ST_TRUNCATED` |

Chạy thêm với `-fsanitize=address,undefined` (c-conventions mục 7) để bắt tràn bộ đệm khi `memmove`/`memcpy`. Biên dịch với `gcc -Wall -Wextra` và không để còn warning (STYLE.md mục 6).

### 3.7. Đối chiếu với STYLE.md

Code viết theo [STYLE.md](STYLE.md) mục 1–2: 4 dấu cách, `{` cùng dòng, `else` xuống dòng riêng, `*` dính vào tên, comment `//` tiếng Việt, `if` một lệnh `break`/`continue`/`return` viết một dòng, vòng lặp vô hạn là `while (1)`. Tên giữ như bạn đã quen: `buffer`, `buffered_len`, `skipping`, `bytes_recv`, `client_socket`.

`framer` là kỹ thuật ở STYLE.md mục 3.5 (tcp-read-block) tách thành module riêng, theo ADR-002. Giữ nguyên ý: bộ đệm cố định, `buffered_len`, cờ `skipping`, `memmove` phần dư, bỏ dòng quá dài. Ba chỗ **cố ý khác** mẫu cũ:

| Mẫu cũ (mục 3.5) | `framer` | Lý do |
|---|---|---|
| `strchr` tìm `'\n'` sau khi đặt `buffer[buffered_len] = '\0'` | `memchr` trên `buffered_len` byte | Dữ liệu mạng có thể chứa byte `0x00`; `strchr` dừng ở đó và sẽ không thấy LF phía sau. Mục 5.3 của STYLE.md cũng cảnh báo `strchr` trả `NULL` |
| `recv` thẳng vào `buffer + buffered_len` rồi xử lý trong luồng | `recv` ra buffer tạm, `framer_feed` chép vào | Server và client dùng chung một đoạn code, không viết hai lần |
| `int buffered_len`, `int bytes_recv` | `size_t buffered_len` trong struct; `bytes_recv` vẫn `int` | c-conventions S6; ép kiểu `(size_t)bytes_recv` sau khi đã kiểm tra `> 0` |

Mẫu cũ có một lỗi cần tránh khi chép: dòng `if (line_end > line_start && line_end[-1] == '\r') line_end[-1] = '\r';` gán lại `'\r'` thay vì `'\0'`, nên CR không bị bỏ. Trong `framer`, bước bỏ CR chỉ giảm độ dài dòng rồi đặt `'\0'`.

## 4. Còn cần chốt

| Câu hỏi | Gợi ý |
|---|---|
| Dòng chứa byte `0x00` giữa chừng thì xử lý ở đâu? | `framer` bỏ qua vì chỉ tìm LF; `codec_split` từ chối vì ký tự điều khiển phải được thoát thành `%XX` (protocol.md mục 3) |
| Kiểm tra UTF-8 hợp lệ ở đâu? | `codec` hoặc `str` (`is_valid_utf8`), không phải `framer` |
| `strip_cr` là tham số khởi tạo hay luôn bật? | Giữ tham số: server phải chấp nhận `telnet`, client không được nhận CR vì server không bao giờ gửi CR |
