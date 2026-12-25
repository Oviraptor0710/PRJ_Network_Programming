# Quy ước lỗi, bộ nhớ và chuỗi trong C

[STYLE.md](STYLE.md) quy định *cách viết* (thụt lề, đặt tên, comment). Tài liệu này quy định *cách code an toàn* khi nhiều module và nhiều luồng dùng chung: báo lỗi thế nào, ai giải phóng bộ nhớ, chuỗi và buffer ra sao. Hai tài liệu bổ sung cho nhau; mọi ví dụ dưới đây viết theo STYLE.md (4 dấu cách, `else` xuống dòng, comment `//`).

## 0. Quy chuẩn và kiến thức được dùng

| Chuẩn / nguồn | Dùng cho | Ghi chú |
|---|---|---|
| **ISO C11** (ISO/IEC 9899:2011) | Ngôn ngữ | Biên dịch với `-std=gnu11` (C11 cộng phần mở rộng POSIX của glibc) |
| **POSIX.1-2008** | `pthread`, `errno` riêng từng luồng, các hàm `_r` an toàn luồng | `strerror_r`, `localtime_r`, `strtok_r` |
| **SEI CERT C Coding Standard** (Carnegie Mellon) | Bộ quy tắc lập trình C an toàn, mỗi quy tắc có mã như `ERR33-C` | Là nguồn chính của tài liệu này; mỗi quy tắc bên dưới ghi mã CERT để tra cứu |
| **CWE** (Common Weakness Enumeration, danh mục lỗ hổng của MITRE) | Gọi tên loại lỗi phải tránh | CWE-120 tràn bộ đệm, CWE-416 dùng sau khi giải phóng, CWE-401 rò bộ nhớ, CWE-134 chuỗi định dạng do người dùng điều khiển |
| **Linux kernel coding style**, mục "Centralized exiting of functions" | Mẫu `goto cleanup` khi hàm có nhiều tài nguyên | CERT cũng khuyên dùng (MEM12-C) |
| Quy ước sở hữu của **GLib/GObject** ("transfer full" / "transfer none") | Cách gọi tên ai sở hữu bộ nhớ trả về | GTK dùng đúng quy ước này nên phía client quen luôn |
| Tài liệu **SQLite C API** và **OpenSSL** | Vòng đời đối tượng của hai thư viện | Mục 2.4 |
| **AddressSanitizer, UndefinedBehaviorSanitizer, ThreadSanitizer, Valgrind** | Bắt lỗi bộ nhớ, hành vi không xác định, tranh chấp luồng khi chạy | Mục 7 |

## 1. Báo lỗi

### 1.1. Một kiểu lỗi chung: `status_t`

File `common/status.h` dùng chung cho server và client:

```c
typedef enum {
    STATUS_OK = 0,

    // 2xx: lỗi nghiệp vụ, trùng với mã phản hồi trong docs/protocol.md
    STATUS_INVALID_VALUE = 200,
    STATUS_USERNAME_TAKEN = 201,
    STATUS_SEAT_UNAVAILABLE = 220,
    // ... đủ danh sách ở mục 6.3 của protocol.md

    // 3xx: lỗi yêu cầu
    STATUS_BAD_SYNTAX = 300,
    STATUS_LINE_TOO_LONG = 303,

    // 9xx: lỗi hệ thống
    STATUS_INTERNAL_ERROR = 900,
    STATUS_DATABASE_BUSY = 901,
    STATUS_GATEWAY_UNAVAILABLE = 902,

    // Lỗi nội bộ, không bao giờ gửi cho client (handler đổi thành 900)
    STATUS_OUT_OF_MEMORY = 1000,
    STATUS_IO_ERROR = 1001,  // recv/send/file lỗi
    STATUS_TRUNCATED = 1002, // chuỗi không vừa buffer
    STATUS_NOT_FOUND = 1003  // không có dòng trong database; service đổi thành 2xx phù hợp
} status_t;

const char *status_text(status_t status);   // mô tả tiếng Việt, dùng làm trường text của phản hồi
```

**Vì sao giá trị enum trùng mã giao thức?** Để chỉ có **một nguồn sự thật**: service trả `STATUS_SEAT_UNAVAILABLE`, handler gửi luôn `220` mà không cần bảng chuyển đổi dễ lệch. Thành công nội bộ là `0` (theo quy ước C), handler đổi thành `100`/`101`.

### 1.2. Quy tắc

| # | Quy tắc | Dựa trên |
|---|---|---|
| E1 | Hàm **có thể thất bại** trả `status_t`. Kết quả trả qua tham số ra (out-parameter), đặt **cuối** danh sách tham số | Thông lệ C; tách "thành công hay không" khỏi "kết quả là gì" |
| E2 | Hàm kiểm tra đúng/sai trả `bool`, tên bắt đầu bằng `is_` (như STYLE.md). Không dùng `bool` để báo lỗi | STYLE.md |
| E3 | **Kiểm tra mọi giá trị trả về** của hàm có thể lỗi: `malloc`, `recv`, `send`, `pthread_create`, `pthread_mutex_lock`, `sqlite3_*`, `SSL_*`, `snprintf` | CERT **ERR33-C** "Detect and handle standard library errors" |
| E4 | `errno` chỉ đọc **ngay sau** lời gọi hệ thống thất bại; đổi thành `status_t` tại chỗ, ghi log bằng `strerror_r` | CERT **ERR30-C** |
| E5 | **Trong luồng client, luồng nền, luồng HTTP: không bao giờ gọi `exit()`** — nó giết cả server và mọi client khác. Trả lỗi, đóng kết nối đó, để luồng kết thúc | CERT **ERR04-C** "Choose an appropriate termination strategy" |
| E6 | `perror` + `exit(EXIT_FAILURE)` như STYLE.md **chỉ** dùng trong `main` lúc khởi động (trước khi tạo luồng): `socket`, `bind`, `listen`, mở database | STYLE.md mục 2 |
| E7 | Chi tiết lỗi kỹ thuật (câu SQL, `errno`, lỗi OpenSSL) **chỉ ghi vào log server**, không gửi cho client. Client chỉ nhận mã và `status_text` | CWE-209 "Information exposure through an error message" |
| E8 | Hàm trả con trỏ chỉ được báo lỗi bằng `NULL` khi **chỉ có một lý do thất bại** (thường là hết bộ nhớ). Có nhiều lý do thì dùng E1 | Tránh mất thông tin lỗi |
| E9 | Đổi chuỗi sang số bằng `strtol`/`strtoll` và kiểm tra `errno`, `endptr`, phạm vi. Không dùng `atoi` với dữ liệu từ mạng (`atoi(argv[1])` cho cổng lúc khởi động thì được) | CERT **ERR34-C** "Detect errors when converting a string to a number" |

### 1.3. Mẫu dọn dẹp bằng `goto`

Khi hàm giữ nhiều tài nguyên (buffer, câu lệnh SQLite, khóa), dùng **một** nhãn `cleanup` ở cuối. Mọi đường thoát đi qua đó nên không quên giải phóng.

```c
// Lấy chi tiết một vé để in. Thành công: *out_ticket do người gọi sở hữu, giải phóng bằng ticket_free().
status_t booking_get_ticket(sqlite3 *db, int64_t user_id, const char *ticket_no, ticket_t **out_ticket) {
    status_t status = STATUS_INTERNAL_ERROR;
    sqlite3_stmt *stmt = NULL;
    ticket_t *ticket = NULL;

    *out_ticket = NULL;                              // thất bại thì người gọi luôn nhận NULL

    if (sqlite3_prepare_v2(db, SQL_GET_TICKET, -1, &stmt, NULL) != SQLITE_OK) {
        log_db_error(db, "prepare get_ticket");
        goto cleanup;
    }
    sqlite3_bind_text(stmt, 1, ticket_no, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, user_id);           // chỉ lấy vé của chính người này

    int rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        status = STATUS_TICKET_NOT_FOUND;
        goto cleanup;
    }
    else if (rc != SQLITE_ROW) {
        status = (rc == SQLITE_BUSY) ? STATUS_DATABASE_BUSY : STATUS_INTERNAL_ERROR;
        log_db_error(db, "step get_ticket");
        goto cleanup;
    }

    ticket = calloc(1, sizeof(*ticket));
    if (ticket == NULL) {
        status = STATUS_OUT_OF_MEMORY;
        goto cleanup;
    }
    // sqlite3_column_text chỉ sống đến lần step/finalize tiếp theo -> phải chép ra
    status = copy_column_text(stmt, 0, ticket->passenger_name, sizeof(ticket->passenger_name));
    if (status != STATUS_OK) goto cleanup;
    // ... các cột khác

    *out_ticket = ticket;                            // chuyển quyền sở hữu cho người gọi
    ticket = NULL;
    status = STATUS_OK;

cleanup:
    free(ticket);                                    // free(NULL) không làm gì
    sqlite3_finalize(stmt);                          // finalize(NULL) cũng an toàn
    return status;
}
```

## 2. Bộ nhớ: ai cấp phát, ai giải phóng

### 2.1. Nguyên tắc sở hữu

Mỗi vùng nhớ cấp phát động có **đúng một chủ sở hữu** tại mọi thời điểm. Chủ sở hữu chịu trách nhiệm giải phóng. Quyền sở hữu chỉ được **chuyển** qua những cách đã quy ước ở bảng dưới; không có cách nào khác.

| # | Quy tắc | Dựa trên |
|---|---|---|
| M1 | Module nào cấp phát kiểu dữ liệu của mình thì cung cấp **cặp hàm**: `<kiểu>_new` / `<kiểu>_free` (đối tượng đơn giản) hoặc `<kiểu>_create` / `<kiểu>_destroy` (đối tượng giữ tài nguyên như socket, mutex). Bên ngoài **không** gọi `free()` trực tiếp lên kiểu của module khác | CERT **MEM31-C** "Free dynamically allocated memory when no longer needed" |
| M2 | Tham số `const T *` là **mượn** (transfer none): hàm chỉ đọc, không giữ lại con trỏ sau khi trả về, không giải phóng | Quy ước GLib "transfer none" |
| M3 | Hàm có tên `_new`, `_create`, `_dup`, `_build` và tham số ra `T **out` trả về vùng nhớ **người gọi sở hữu** (transfer full). Comment phía trên hàm **PHẢI** ghi giải phóng bằng hàm nào | Quy ước GLib "transfer full" |
| M4 | Thất bại thì `*out = NULL` và hàm tự dọn những gì nó đã cấp phát; người gọi không phải dọn gì | Tránh rò bộ nhớ ở đường lỗi |
| M5 | Hàm `get_` trả `const T *` là **mượn**: con trỏ chỉ hợp lệ đến khi đối tượng chủ còn sống, và comment ghi rõ đến khi nào | |
| M6 | Sau `free(p)` mà biến `p` còn dùng tiếp (biến toàn cục, trường của struct), gán `p = NULL` | CERT **MEM01-C**; tránh CWE-416 |
| M7 | Ưu tiên buffer **cố định trên stack** với kích thước từ `common/size_limits.h` (mục 3.3). Chỉ cấp phát động khi kích thước thật sự thay đổi (danh sách kết quả, đối tượng sống qua nhiều hàm) | Ít `malloc` thì ít lỗi |
| M8 | Không dùng mảng độ dài thay đổi (VLA, `char buf[n]` với `n` lúc chạy): kích thước lấy từ mạng có thể làm tràn stack | CERT **ARR32-C** |
| M9 | Dùng `calloc` cho struct (mọi trường bắt đầu bằng 0 và `NULL`); kiểm tra kết quả theo E3 | |

### 2.2. Dữ liệu đi qua ranh giới luồng

Luồng là chỗ dễ sai quyền sở hữu nhất (lỗi `&client_socket` mà STYLE.md mục 5.3 đã ghi lại).

- **Đối số cho luồng mới:** cấp phát riêng (`malloc`), **luồng nhận sở hữu** và giải phóng khi kết thúc. Luồng gọi `pthread_create` không đụng vào nữa. Nếu `pthread_create` thất bại, luồng gọi tự giải phóng.
- **Struct kết nối (`conn_t`)** được nhiều luồng dùng (luồng client, luồng IPN, luồng nền đẩy tin) nên dùng **bộ đếm tham chiếu** thay vì một chủ duy nhất (quy tắc 3 của plan):

```c
conn_t *conn_retain(conn_t *conn);   // tăng đếm, trả lại chính conn; gọi khi giữ lại con trỏ
void conn_release(conn_t *conn);     // giảm đếm; về 0 thì đóng socket và giải phóng
```

  Ai lấy `conn_t *` từ bảng client online (dưới `online_mutex`) **PHẢI** `conn_retain` trước khi nhả khóa và `conn_release` khi dùng xong.
- **Không chia sẻ** buffer trên stack của luồng này cho luồng khác.

### 2.3. Ví dụ đúng và sai

```c
// SAI: trả về địa chỉ biến cục bộ, vùng nhớ biến mất khi hàm kết thúc (CERT DCL30-C)
const char *format_price(int64_t price) {
    char text[32];
    snprintf(text, sizeof(text), "%lld", (long long)price);
    return text;
}

// ĐÚNG: người gọi đưa buffer và kích thước, hàm báo nếu không vừa
status_t format_price(int64_t price, char *out, size_t out_size) {
    int written = snprintf(out, out_size, "%lld", (long long)price);
    if (written < 0 || (size_t)written >= out_size) return STATUS_TRUNCATED;
    return STATUS_OK;
}
```

### 2.4. Thư viện ngoài

| Thư viện | Quy tắc |
|---|---|
| SQLite | Mọi `sqlite3_stmt` **PHẢI** được `sqlite3_finalize` trên mọi đường thoát. Con trỏ từ `sqlite3_column_text` chỉ hợp lệ đến lần `step`/`reset`/`finalize` tiếp theo → chép ra buffer của mình. Bind chuỗi bằng `SQLITE_TRANSIENT` để SQLite tự chép. Luôn dùng câu lệnh có tham số, **không** ghép chuỗi SQL (chống SQL injection, CWE-89) |
| OpenSSL | Đối tượng nào tạo bằng `X_new` thì giải phóng bằng `X_free` (`SSL_free`, `SSL_CTX_free`, `EVP_MD_CTX_free`). Xóa khóa bí mật và mật khẩu khỏi bộ nhớ bằng `OPENSSL_cleanse` sau khi dùng (CERT **MSC06-C**) |
| GTK | Theo chú thích "transfer full/none" trong tài liệu của từng hàm |

## 3. Chuỗi và buffer

### 3.1. Quy tắc

| # | Quy tắc | Dựa trên |
|---|---|---|
| S1 | **Mọi chuỗi đều kết thúc bằng `'\0'`.** Mọi kích thước buffer trong code **bao gồm** chỗ cho `'\0'` | CERT **STR32-C**; quyết định của nhóm |
| S2 | Mọi hàm nhận buffer để ghi **PHẢI** nhận kèm kích thước (`char *out, size_t out_size`) và không ghi quá | CERT **STR31-C**, **ARR38-C**; tránh CWE-120 |
| S3 | Chép và ghép chuỗi bằng `snprintf(dst, sizeof(dst), "%s", src)`, rồi kiểm tra kết quả: `< 0` là lỗi, `>= sizeof(dst)` là bị cắt → trả `STATUS_TRUNCATED`, không âm thầm dùng chuỗi bị cắt | CERT **STR31-C** |
| S4 | **Cấm** `gets`, `strcpy`, `strcat`, `sprintf`, `vsprintf`. **Không dùng** `strncpy` (không bảo đảm `'\0'`) và `strncat` (dễ tính sai kích thước) | CERT **STR31-C**, **MSC24-C** |
| S5 | Chuỗi định dạng của `printf`/`snprintf`/log **luôn là hằng chuỗi**: viết `log_info("%s", message)`, không viết `log_info(message)` | CERT **FIO30-C**; tránh CWE-134 |
| S6 | Độ dài dùng kiểu `size_t`; so sánh và trừ kích thước cẩn thận để không bị âm thành số rất lớn | CERT **INT30-C** |
| S7 | Dữ liệu nhận qua `recv` **không** có `'\0'`: luôn `recv(fd, buffer + len, MAX_LINE_SIZE - len - 1, 0)` để chừa chỗ, rồi tự đặt `buffer[len] = '\0'` | STYLE.md mục 3.5 |
| S8 | Chuỗi UTF-8 (tên tiếng Việt): mọi giới hạn tính theo **byte**. Một chữ tiếng Việt có dấu chiếm 2–3 byte. Khi cắt chuỗi, không cắt giữa một ký tự nhiều byte (hoặc từ chối thay vì cắt) | RFC 3629 |
| S9 | Không dùng các hàm có trạng thái ẩn dùng chung giữa các luồng: dùng `strtok_r`, `strerror_r`, `localtime_r`, `gmtime_r`; ngẫu nhiên dùng `RAND_bytes` thay cho `rand` | CERT **CON33-C** "Avoid race conditions when using library functions" |

### 3.2. Hàm tiện ích dùng chung (`common/str.h`)

Viết một lần, mọi module dùng chung, để không ai phải tự viết lại vòng lặp chép chuỗi:

```c
status_t str_copy(char *dst, size_t dst_size, const char *src);         // S3, báo STATUS_TRUNCATED
status_t str_append(char *dst, size_t dst_size, const char *src);
bool is_valid_utf8(const char *text);
status_t parse_int64(const char *text, int64_t min, int64_t max, int64_t *out);   // E9
```

### 3.3. Kích thước buffer (`common/size_limits.h`)

Mọi kích thước **đã tính `'\0'`** (S1). Tên hằng kết thúc bằng `_SIZE` để phân biệt với độ dài tối đa của dữ liệu (`_LEN`).

| Hằng | Giá trị | Lý do |
|---|---|---|
| `MAX_LINE_SIZE` | 4096 | Giới hạn một dòng giao thức (protocol.md mục 4); bằng `MAX_BUFFER` 4096 mà STYLE.md đã dùng |
| `MAX_FIELD_COUNT` | 64 | protocol.md mục 4 |
| `RECV_BUFFER_SIZE` | 8192 | Gấp đôi một dòng, để chứa phần dư của dòng sau khi một lần `recv` nhận nhiều dòng |
| `COMMAND_NAME_SIZE` | 16 | Tên lệnh tối đa 15 byte (protocol.md mục 4); lệnh dài nhất hiện có là `NOTIFICATIONS` (13) |
| `REQUEST_ID_SIZE` | 11 | `request id` tối đa 2147483647, 10 chữ số + `'\0'` |
| `RESPONSE_CODE_SIZE` | 4 | Mã phản hồi 3 chữ số + `'\0'` |
| `USERNAME_SIZE` | 33 | Tối đa 32 byte (business-rules) + `'\0'` |
| `EMAIL_SIZE` | 255 | Email dài nhất 254 byte theo giới hạn đường dẫn của RFC 5321 |
| `PASSWORD_SIZE` | 129 | Tối đa 128 byte; PBKDF2 không giới hạn nhưng chặn để chống gửi mật khẩu khổng lồ |
| `FULL_NAME_SIZE` | 151 | 150 byte ≈ 50 chữ tiếng Việt có dấu |
| `TITLE_SIZE` | 4 | Danh xưng `MR` hoặc `MS` |
| `DATE_SIZE` | 11 | Ngày dạng `YYYY-MM-DD` |
| `IDENTITY_NUMBER_SIZE` | 21 | CCCD 12 số, hộ chiếu tối đa khoảng 9–20 ký tự |
| `MIN_CONTACT_PHONE_DIGITS` | 8 | Số liên hệ khi đặt vé; số Việt Nam có 10 chữ số, số nước ngoài có thể ngắn hơn |
| `PHONE_NUMBER_SIZE` | 21 | Chuẩn E.164 tối đa 15 chữ số, có dư cho dấu `+` |
| `AIRPORT_CODE_SIZE` / `AIRLINE_CODE_SIZE` | 4 / 3 | Mã 3 và 2 ký tự |
| `FLIGHT_NUMBER_SIZE` | 9 | Ví dụ `VN1234` |
| `SEAT_NUMBER_SIZE` | 5 | Ví dụ `12A` |
| `BOOKING_CODE_SIZE` | 7 | Mã đặt chỗ 6 ký tự |
| `TICKET_NUMBER_SIZE` | 14 | Số vé 13 chữ số |
| `TOKEN_HEX_SIZE` | 33 | 128 bit = 32 ký tự hex |
| `PAYMENT_URL_SIZE` | 2048 | Link VNPAY thường 600–1000 byte; dư gấp đôi |
| `STATUS_TEXT_SIZE` | 256 | Trường `text` trong phản hồi |

Kiểm tra độ dài dữ liệu đầu vào **ở handler** (ngay khi tách bản tin), trả `STATUS_INVALID_VALUE` nếu quá dài, trước khi chép vào struct.

## 4. Số nguyên, tiền và thời gian

| # | Quy tắc | Dựa trên |
|---|---|---|
| N1 | **Tiền dùng `int64_t`**, không dùng `int`. Ví dụ: VNPAY yêu cầu số tiền × 100; 9 khách × 2 chặng × 4.000.000 đ × 100 = 7,2 tỷ, vượt giới hạn `int` (≈ 2,1 tỷ) | CERT **INT32-C** "Ensure that operations on signed integers do not result in overflow" |
| N2 | Không dùng số thực (`float`, `double`) cho tiền | Sai số làm tròn |
| N3 | Thời điểm là `int64_t` giờ Unix. Lấy bằng `time(NULL)` (xem decisions.md, ADR-004) | |
| N4 | ID trong database là `int64_t` (`sqlite3_column_int64`) | SQLite dùng số nguyên 64 bit |
| N5 | Ép kiểu khi in: `printf("%lld", (long long)value)` cho `int64_t`, hoặc dùng `PRId64` của `<inttypes.h>` | CERT **FIO47-C** |

## 5. Luồng và khóa

Bổ sung cho 5 quy tắc đồng bộ của plan:

| # | Quy tắc | Dựa trên |
|---|---|---|
| T1 | Mỗi `pthread_mutex_lock` có đúng một `pthread_mutex_unlock` trên **mọi** đường thoát; khi có `goto cleanup`, mở khóa trong `cleanup` dựa vào cờ `is_locked` | CERT **POS48-C** |
| T2 | Không gọi hàm chậm (SMTP, HTTPS, `send` tới client khác) khi đang giữ khóa | Plan, quy tắc 5 |
| T3 | Biến toàn cục dùng chung giữa luồng chỉ đọc/ghi khi giữ khóa của nó; ghi tên khóa bảo vệ trong comment cạnh khai báo | CERT **CON32-C** |
| T4 | Bỏ qua tín hiệu `SIGPIPE` một lần trong `main` (`signal(SIGPIPE, SIG_IGN)`), để `send` vào socket đã đóng trả `-1` thay vì giết cả server | Kiến thức socket Linux; decisions.md ADR-005 |

## 6. File và module

- Mỗi module một file `.h` công khai, có include guard `#ifndef BOOKING_H` ... `#endif`.
- Mọi hàm công khai có tiền tố tên module: `booking_hold`, `flight_search`, `payment_create_url`.
- Hàm và biến chỉ dùng trong một file khai báo `static` (CERT **DCL15-C**).
- Tham số con trỏ chỉ đọc khai báo `const` (CERT **DCL00-C**, **EXP05-C**).
- Comment trên mỗi hàm công khai ghi: làm gì, trả lỗi gì, ai sở hữu bộ nhớ trả về (M3).

### 6.1. Đặt tên theo ý nghĩa

Kiểu chữ là `snake_case` cho hàm và biến, `UPPER_SNAKE_CASE` cho hằng và macro (STYLE.md mục 2). Bảng dưới quy định tên **phải nói lên điều gì**.

| Thành phần | Tên phải nói | Ví dụ đúng | Ví dụ sai |
|---|---|---|---|
| Hàm làm việc | Động từ + đối tượng | `framer_next_line`, `send_json_response` | `framer_line`, `response` |
| Hàm kiểm tra `bool` | `is_`, `has_`, `can_` | `is_valid_utf8` | `check_utf8` |
| Biến, trường struct | Danh từ: nó chứa gì | `client_fd`, `status_line` | `status`, `data`, `tmp` |
| Biến `bool` | Câu khẳng định đúng/sai | `is_discarding_long_line` | `skipping`, `flag` |
| Kích thước vùng nhớ | `_size` (byte, đã tính `'\0'`) | `buffer_size`, `MAX_LINE_SIZE` | `buffer_len` cho dung lượng |
| Độ dài dữ liệu đang có | `_length` (không tính `'\0'`) | `line_length`, `buffered_length` | `len` lúc `length`, lúc `size` |
| Số lượng phần tử | `_count` | `MAX_FIELD_COUNT` | `MAX_FIELDS` |
| Hằng, macro | Tên **vật được đo** + đơn vị | `FLIGHT_NUMBER_SIZE` | `FLIGHT_NO_SIZE`, `K1024` |
| Giá trị enum | Tiền tố là tên enum đầy đủ + **kết quả hoặc lý do** | `STATUS_LINE_TOO_LONG`, `FRAMER_NEED_MORE_DATA` | `ST_OK`, `FRAMER_LINE` |
| Hàm `static` phụ | Nói việc làm, kèm đối tượng | `remove_leading_bytes` | `remove_front` |
| Tên file | Không trùng header của thư viện chuẩn | `size_limits.h` | `limits.h` (che `<limits.h>` khi có `-Icommon`) |

Quy tắc kèm theo:

- **Một khái niệm, một từ.** Không lẫn `size`/`len`/`length`; không lẫn `get`/`fetch`/`retrieve`.
- **Không viết tắt khó đoán.** Viết `number` thay `no`, `database` thay `db`, `error` thay `err`. Chỉ giữ từ viết tắt có trong giao thức hoặc đã quen thuộc: `fd`, `url`, `ipn`, `iata`, `cr`, `lf`.
- **Tên mã lỗi (`STATUS_*`) lấy đúng từ `docs/protocol.md` mục 6.3**, thêm tiền tố `STATUS_`. Muốn đổi tên mã thì sửa `protocol.md` trước.
- **Tên mô tả hành vi thật.** Hàm đã có tác dụng phụ (ghi file, mở kết nối, đổi trạng thái) thì không đặt tên `get_` hay `is_`.

## 7. Công cụ kiểm tra

| Công cụ | Lệnh (xem decisions.md, ADR-001) | Bắt được |
|---|---|---|
| Cảnh báo trình biên dịch | `-Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wconversion` | Thiếu kiểm tra kiểu, chuỗi định dạng sai, đổi kiểu mất dữ liệu |
| AddressSanitizer + UndefinedBehaviorSanitizer | `make debug` | Tràn bộ đệm, dùng sau khi giải phóng, rò bộ nhớ, tràn số có dấu |
| ThreadSanitizer | `make tsan` | Tranh chấp dữ liệu giữa luồng (race condition) |
| Valgrind memcheck | `valgrind --leak-check=full ./server` | Rò bộ nhớ, đọc vùng nhớ chưa khởi tạo |
| cppcheck | `cppcheck --enable=warning,portability server client common` | Lỗi tĩnh phổ biến |
| clang-tidy | `clang-tidy -checks='cert-*,bugprone-*'` | Kiểm tra trực tiếp theo quy tắc CERT |

Trước khi mở pull request: build sạch cảnh báo, chạy kiểm thử với `make debug` không có lỗi sanitizer.

## 8. Checklist khi review code

- [ ] Mọi giá trị trả về của hàm có thể lỗi đều được kiểm tra (E3)
- [ ] Không có `exit()` ngoài `main` lúc khởi động (E5)
- [ ] Mọi `malloc` có `free` tương ứng trên mọi đường thoát; mọi `sqlite3_stmt` được `finalize`
- [ ] Hàm trả bộ nhớ cho người gọi có comment ghi cách giải phóng (M3)
- [ ] Mọi buffer ghi đều đi kèm kích thước; không có hàm bị cấm ở S4
- [ ] Tiền là `int64_t`; nghiệp vụ không gọi `time()` trực tiếp
- [ ] Khóa được mở trên mọi đường thoát; không gọi việc chậm khi giữ khóa
- [ ] Log không chứa mật khẩu, token, chi tiết lỗi không gửi cho client
