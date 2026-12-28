# Đặc tả giao thức client–server, phiên bản 1

Giao thức tầng ứng dụng giữa client (dòng lệnh, GTK) và server qua TCP. Không bao gồm hai địa chỉ HTTP mà VNPAY gọi vào (IPN, Return URL): chúng theo định dạng của VNPAY, xem [vnpay-readiness.md](vnpay-readiness.md).

Liên quan: quy tắc nghiệp vụ ở [business-rules.md](business-rules.md), cách server xử lý song song ở mục 2 của [project-plan.md](project-plan.md), mã lỗi trong code C ở [c-conventions.md](c-conventions.md).

## 0. Quy chuẩn và kiến thức được dùng

Đặc tả này không tự đặt ra mọi thứ mà dựa trên các chuẩn đã có. Bảng dưới đây nói rõ mỗi phần lấy từ đâu và lấy đến mức nào.

| Phần của đặc tả | Dựa trên | Lấy gì |
|---|---|---|
| Từ khóa mức bắt buộc | **RFC 2119** và **RFC 8174** (từ khóa chỉ mức yêu cầu trong đặc tả) | Bốn mức: **PHẢI** (MUST), **KHÔNG ĐƯỢC** (MUST NOT), **NÊN** (SHOULD), **CÓ THỂ** (MAY). Chỉ khi viết in hoa mới mang nghĩa bắt buộc |
| Ngữ pháp bản tin | **ABNF**, RFC 5234 (Augmented Backus–Naur Form, cách viết ngữ pháp chuẩn của các RFC) | Mục 2 viết cú pháp bằng ABNF để hai người hiểu giống nhau, không phải đoán từ ví dụ |
| Kiểu giao thức văn bản theo dòng, lệnh rồi phản hồi | **SMTP** (RFC 5321), **POP3** (RFC 1939), giao thức chat ở **chương 4.3** lecture note IT4062 | Mỗi bản tin một dòng; tên lệnh chữ in hoa; mã phản hồi 3 chữ số, chữ số đầu cho biết loại kết quả |
| Phân loại mã phản hồi | Chương 4.3 (1xx thành công, 2xx lỗi nghiệp vụ, 9xx lỗi hệ thống) và ý tưởng phân nhóm theo chữ số đầu của SMTP (RFC 5321 mục 4.2.1) | Giữ ba nhóm của chương 4.3, **thêm nhóm 3xx** cho lỗi cú pháp và quyền (mục 6) |
| Khớp phản hồi với yêu cầu, tin đẩy | **IMAP4** (RFC 9051): lệnh có *tag*, phản hồi mang lại tag; phản hồi không có tag (`*`) là tin server tự gửi | `request id` đóng vai trò tag; tin `PUSH` là phản hồi không có tag |
| Thoát ký tự đặc biệt | **Percent-encoding**, RFC 3986 mục 2.1 (cách mã hóa ký tự trong URL) | Chỉ mã hóa 4 nhóm ký tự gây nhầm (`%`, `\|`, CR, LF và ký tự điều khiển) thành `%XX` |
| Bảng mã ký tự | **UTF-8**, RFC 3629 | Tên tiếng Việt có dấu; mọi giới hạn độ dài tính theo **byte**, không theo số chữ |
| Ngày và giờ | **ISO 8601** / RFC 3339 cho ngày; **giờ Unix** cho thời điểm | Ngày dạng `YYYY-MM-DD`; thời điểm là số giây kể từ 1/1/1970 UTC |
| Giới hạn độ dài dòng | SMTP giới hạn 1000 byte mỗi dòng (RFC 5321 mục 4.5.3.1.6) | Đặt giới hạn cứng để chống tràn bộ đệm và tấn công gửi dòng vô hạn |
| Chuỗi phiên đăng nhập | **OWASP Session Management Cheat Sheet** | Token ngẫu nhiên ít nhất 128 bit từ nguồn ngẫu nhiên mật mã, không đoán được, có hạn dùng, không ghi vào log |
| Thái độ khi gặp dữ liệu sai | **RFC 9413** (bàn về nguyên tắc "dễ dãi khi nhận" của Postel) | Server **nghiêm ngặt**: sai cú pháp thì từ chối rõ ràng, không đoán ý |
| Thiết kế trạng thái phiên | Máy trạng thái của POP3 (AUTHORIZATION → TRANSACTION) | Ba trạng thái kết nối ở mục 5 |

Ngoài ra dùng kiến thức lập trình mạng của môn: TCP là **dòng byte không có ranh giới bản tin**, nên phải tự tách bản tin (framing) bằng ký tự kết thúc; một lần `recv()` có thể chứa nửa bản tin hoặc nhiều bản tin; một lần `send()` có thể chỉ gửi được một phần.

## 1. Tổng quan

- Kết nối: TCP, cổng cấu hình được (mặc định `5500`).
- Mỗi bản tin là **một dòng văn bản UTF-8** kết thúc bằng một byte LF (`\n`, mã 0x0A).
- Các trường trong dòng ngăn cách bằng `|`.
- Client gửi **yêu cầu**; server trả **phản hồi** mang lại đúng `request id` của yêu cầu. Server cũng có thể gửi **tin đẩy** (`PUSH`) bất cứ lúc nào.
- Server xử lý yêu cầu của **một kết nối theo đúng thứ tự gửi** (mỗi kết nối một luồng), nên phản hồi cũng về theo thứ tự đó.

```
Client                                   Server
  │  HELLO|1|1|cli-0.1                     │
  │ ─────────────────────────────────────► │
  │  RES|1|100|OK|1.0|1797300000|900        │
  │ ◄───────────────────────────────────── │
  │  LOGIN|2|hien|matkhau123                │
  │ ─────────────────────────────────────► │
  │  RES|2|100|OK|7|hien|0|9f2c...          │
  │ ◄───────────────────────────────────── │
  │  PUSH|FLIGHT|12|VN213|DELAY|...         │   ← có thể đến bất cứ lúc nào
  │ ◄───────────────────────────────────── │
```

## 2. Cú pháp (ABNF)

```abnf
; Mọi bản tin
message      = request / response / row / push

; Client → server
request      = command SEP request-id *(SEP field) LF
command      = 1*(%x41-5A / "_")            ; chữ in hoa A-Z và dấu gạch dưới

; Server → client
response     = "RES" SEP request-id SEP code SEP text *(SEP field) LF
row          = "ROW" SEP request-id *(SEP field) LF
push         = "PUSH" SEP push-type *(SEP field) LF
push-type    = 1*(%x41-5A / "_")

request-id   = "0" / (%x31-39 *9DIGIT)      ; 0..2147483647; "0" chỉ server dùng (mục 4)
code         = 3DIGIT
text         = *(safe-octet / pct-encoded)  ; mô tả ngắn cho người đọc
field        = *(safe-octet / pct-encoded)  ; trường rỗng nghĩa là "không có"

safe-octet   = %x20-24 / %x26-7B / %x7D-7E / %x80-FF
               ; mọi byte trừ ký tự điều khiển %x00-1F, "%" (%x25), "|" (%x7C), DEL (%x7F)
pct-encoded  = "%" HEXDIG HEXDIG            ; HEXDIG theo RFC 5234: 0-9 A-F; trừ "%00" (mục 3)
SEP          = "|"
LF           = %x0A
DIGIT        = %x30-39
HEXDIG       = DIGIT / "A" / "B" / "C" / "D" / "E" / "F"
```

Quy tắc kèm theo:

1. Bên gửi **PHẢI** kết thúc dòng bằng đúng một LF. Server **CÓ THỂ** bỏ qua một byte CR (`\r`) ngay trước LF, để client gõ tay bằng `telnet`/`nc` vẫn dùng được; server **KHÔNG ĐƯỢC** gửi CR.
2. Tên lệnh phân biệt chữ hoa: `search` là lệnh không tồn tại.
3. Số trường của mỗi lệnh là cố định (mục 7). Sai số trường thì trả `302`.
4. Bên nhận **PHẢI** bỏ qua các trường **thừa ở cuối** của phản hồi và tin đẩy mà nó không biết. Nhờ vậy có thể thêm trường mới trong phiên bản 1.x mà client cũ vẫn chạy. Quy tắc này **không** áp dụng cho yêu cầu: server kiểm tra số trường chính xác.

## 3. Thoát ký tự (escaping)

Dữ liệu người dùng có thể chứa `|` hoặc xuống dòng (ví dụ lý do hủy chuyến). Nếu không thoát, một dòng sẽ bị hiểu sai thành nhiều trường hoặc nhiều bản tin.

Bên gửi **PHẢI** mã hóa các byte sau thành `%` + 2 chữ số hex in hoa; mọi byte khác giữ nguyên:

| Byte | Ký tự | Mã hóa |
|---|---|---|
| 0x25 | `%` | `%25` |
| 0x7C | `\|` | `%7C` |
| 0x0A | LF (xuống dòng) | `%0A` |
| 0x0D | CR | `%0D` |
| 0x01–0x1F khác, 0x7F | ký tự điều khiển | `%01` … `%1F`, `%7F` |

- Mã hóa **từng trường** trước khi ghép bằng `|`; giải mã **sau khi** tách trường.
- Byte UTF-8 (≥ 0x80) giữ nguyên: `Nguyễn Văn An` gửi đi đúng như vậy.
- Bên nhận gặp `%` không theo sau bởi 2 chữ số hex hợp lệ **PHẢI** coi là lỗi cú pháp `300`.
- Byte 0 không được phép có trong trường. Bên nhận gặp `%00` hoặc byte `0x00` thô **PHẢI** coi là lỗi cú pháp `300`: chuỗi C kết thúc tại byte 0 nên phần dữ liệu phía sau sẽ bị bỏ qua mà không báo lỗi (tiêm byte rỗng, CWE-158).
- Tên lệnh, `request id`, mã phản hồi, số, ngày và giá trị liệt kê (`ECONOMY`...) không bao giờ chứa ký tự cần thoát.

Ví dụ: lý do `Thời tiết xấu | bão số 9` gửi thành `Thời tiết xấu %7C bão số 9`. Link thanh toán VNPAY có dấu `%` nên `...vnp_OrderInfo=Thanh%20toan...` gửi thành `...vnp_OrderInfo=Thanh%2520toan...`.

## 4. Giới hạn

| Giới hạn | Giá trị | Khi vượt |
|---|---|---|
| Độ dài một dòng, **sau khi** thoát ký tự, tính cả LF | 4096 byte | Server trả `RES\|0\|303\|...`, bỏ dữ liệu đến LF tiếp theo rồi đọc tiếp |
| Số trường trong một dòng (tính cả tên lệnh và `request id`) | 64 | `302` |
| Tên lệnh (và loại tin đẩy) | 17 byte | `300` |
| Số dòng `ROW` trong một phản hồi | 200 | Server cắt bớt và báo trong `text` |
| `request id` | 1 … 2147483647 (vừa kiểu `int32_t`) | `300` |
| Số yêu cầu đang chờ phản hồi trên một kết nối | 16 | Client **KHÔNG ĐƯỢC** gửi thêm khi đã có 16 yêu cầu chưa được trả lời |

Khi server không đọc được `request id` (dòng quá dài, sai cú pháp ngay ở đầu), phản hồi dùng `request id` = `0`.

Độ dài từng trường dữ liệu (tên đăng nhập, email, họ tên...) nằm ở mục 3 của [c-conventions.md](c-conventions.md).

## 5. Phiên kết nối

### 5.1. Trạng thái

```
            HELLO đúng phiên bản              LOGIN / RESUME thành công
CONNECTED ───────────────────────► READY ─────────────────────────────► AUTHENTICATED
                                     ▲                                         │
                                     └──────────────── LOGOUT ─────────────────┘
mọi trạng thái ── QUIT, hoặc bị đẩy ra (PUSH|SESSION|KICKED) ──► đóng kết nối
```

| Trạng thái | Lệnh được phép | Gửi lệnh khác thì |
|---|---|---|
| `CONNECTED` | `HELLO`, `QUIT` | `304` |
| `READY` | `PING`, `VERIFY_EMAIL`, `REGISTER`, `LOGIN`, `RESUME`, `FORGOT_PASSWORD`, `RESET_PASSWORD`, `SEARCH`, `COMPARE`, `SEATMAP`, `QUIT` | `305` |
| `AUTHENTICATED` | Mọi lệnh trừ `HELLO`, `REGISTER`, `LOGIN`, `RESUME`, `FORGOT_PASSWORD`, `RESET_PASSWORD` | `307` |

Lệnh `SET_FLIGHT_STATUS` còn yêu cầu tài khoản quản trị; người thường gửi thì nhận `306`.

### 5.2. Phiên đăng nhập gắn với kết nối

Sau `LOGIN`, server nhớ "kết nối này là của người dùng X". Các lệnh sau **không** gửi kèm token, giống cách FTP, POP3, IMAP làm. Lý do: token nằm trong mọi dòng sẽ dễ lộ qua log và tốn băng thông.

Token chỉ dùng cho `RESUME`, để client kết nối lại sau khi rớt mạng mà không phải nhập lại mật khẩu:

- 128 bit sinh bằng `RAND_bytes` (OpenSSL), gửi dạng 32 ký tự hex chữ thường.
- Hết hạn sau 24 giờ hoặc khi `LOGOUT`. Server chỉ giữ token trong bộ nhớ; khởi động lại server thì phải đăng nhập lại.
- Mỗi tài khoản chỉ có một phiên (quy tắc ở business-rules). `LOGIN` hoặc `RESUME` ở kết nối mới thì kết nối cũ nhận `PUSH|SESSION|KICKED|...`, token cũ mất hiệu lực, rồi server đóng kết nối cũ.

### 5.3. Gửi nhiều yêu cầu liên tiếp (pipelining)

Client **CÓ THỂ** gửi yêu cầu tiếp theo khi chưa nhận phản hồi (tối đa 16 yêu cầu chờ). Server trả lời theo thứ tự. Client **PHẢI** khớp phản hồi theo `request id`, không giả định thứ tự, để sau này server có xử lý song song cũng không phải sửa client.

Client **NÊN** tăng `request id` thêm 1 sau mỗi yêu cầu, bắt đầu từ 1, và **KHÔNG ĐƯỢC** dùng lại một `request id` đang chờ phản hồi.

## 6. Phản hồi và mã phản hồi

### 6.1. Dạng phản hồi

**Một dòng:**

```
RES|<request id>|<mã>|<text>|<trường 1>|<trường 2>|...
```

**Nhiều dòng (mã 101):** dòng đầu có số dòng dữ liệu `n` ở **trường đầu tiên sau `text`**, theo sau là các trường tiêu đề (nếu có), rồi đúng `n` dòng `ROW`:

```
RES|<request id>|101|<text>|<n>|<trường tiêu đề...>
ROW|<request id>|<trường...>
... (n dòng)
```

Server **PHẢI** gửi toàn bộ phản hồi nhiều dòng trong **một lần gọi `conn_send()`** (giữ `send_mutex` của kết nối trong suốt). Nhờ vậy tin `PUSH` không bao giờ chen vào giữa các dòng `ROW` của cùng một phản hồi. `n` = 0 là hợp lệ (không có kết quả).

Vì sao cần khóa: luồng của client gửi `RES`/`ROW`, còn luồng khác (HTTP, luồng nền, luồng của quản trị viên) gửi `PUSH` vào **cùng một socket**. TCP là dòng byte không có ranh giới bản tin, nên khi bộ đệm gửi đầy, tin của luồng kia có thể rơi vào giữa một dòng. Ví dụ `ROW|5|12A|FREE` bị tách thành:

```
ROW|5|12PUSH|ORDER|12|PAID|34|...
A|FREE
```

Client đọc sai dữ liệu của dòng `ROW` và mất tin `PUSH`. Cách làm trong code: `server/core/conn.c`, quyết định ở [decisions.md](decisions.md) ADR-018.

`text` là mô tả ngắn cho người đọc, tiếng Việt có dấu, đã thoát ký tự. Client **KHÔNG ĐƯỢC** dựa vào nội dung `text` để quyết định; chỉ dựa vào mã.

### 6.2. Nhóm mã

| Nhóm | Ý nghĩa | Trạng thái server sau lỗi |
|---|---|---|
| **1xx** | Thành công | Đã thay đổi theo yêu cầu |
| **2xx** | Lỗi nghiệp vụ: cú pháp đúng nhưng vi phạm quy tắc (ghế đã có người, quá hạn hủy...) | **Không đổi gì** |
| **3xx** | Lỗi yêu cầu: sai cú pháp, sai trạng thái phiên, thiếu quyền. **Nhóm thêm mới** so với chương 4.3, để tách lỗi do client viết sai khỏi lỗi do người dùng vi phạm quy tắc | **Không đổi gì** |
| **9xx** | Lỗi hệ thống: database, VNPAY, quá tải. Thử lại sau có thể thành công | **Không đổi gì** (mọi thay đổi nằm trong transaction đã rollback) |

Server **KHÔNG ĐƯỢC** đóng kết nối vì lỗi 2xx, 3xx hay 9xx; client vẫn gửi lệnh tiếp được.

### 6.3. Danh sách mã

| Mã | Tên (dùng làm hằng số trong C) | Khi nào |
|---|---|---|
| 100 | `OK` | Thành công, một dòng |
| 101 | `OK_LIST` | Thành công, có `n` dòng `ROW` theo sau |
| 102 | `PAYMENT_REQUIRED` | Thành công, một dòng, nhưng phải trả thêm tiền mới hoàn tất. Chỉ dùng cho `CHANGE_TICKET` |
| **Tài khoản** | | |
| 200 | `INVALID_VALUE` | Giá trị sai định dạng hoặc ngoài phạm vi (ngày quá khứ, số khách 0...) |
| 201 | `USERNAME_TAKEN` | Tên đăng nhập đã có |
| 202 | `EMAIL_TAKEN` | Email đã có |
| 203 | `BAD_CREDENTIALS` | Sai tên đăng nhập hoặc mật khẩu (không nói rõ sai cái nào) |
| 204 | `WEAK_PASSWORD` | Mật khẩu dưới 8 ký tự |
| 205 | `SESSION_INVALID` | Token `RESUME` sai hoặc hết hạn |
| 206 | `EMAIL_CODE_INVALID` | Mã gửi qua email sai, hết hạn, đã nhập sai 5 lần, hoặc chưa xin mã cho email đó (không nói rõ). Dùng cho `REGISTER`, `UPDATE_PROFILE`, `RESET_PASSWORD`; với `RESET_PASSWORD` còn gồm email không có tài khoản |
| **Chuyến bay** | | |
| 210 | `FLIGHT_NOT_FOUND` | Không có chuyến |
| 211 | `FLIGHT_NOT_BOOKABLE` | Chuyến đã hủy, đã bay hoặc còn dưới 3 giờ |
| **Giữ ghế và đơn** | | |
| 220 | `SEAT_UNAVAILABLE` | Ghế được chọn đã có người giữ hoặc đã bán |
| 221 | `NOT_ENOUGH_SEATS` | Không đủ ghế trống ở hạng đã chọn |
| 222 | `TOO_MANY_PENDING` | Đã có 2 đơn đang chờ thanh toán |
| 223 | `ORDER_NOT_FOUND` | Không có đơn, hoặc đơn của người khác |
| 224 | `ORDER_EXPIRED` | Đơn đã hết hạn giữ ghế |
| 225 | `ORDER_STATE_INVALID` | Thao tác không hợp với trạng thái đơn (ví dụ thanh toán đơn đã `PAID`) |
| **Vé** | | |
| 240 | `TICKET_NOT_FOUND` | Không có vé, hoặc vé của người khác |
| 241 | `CANCEL_NOT_ALLOWED` | Hết hạn hủy hoặc hạng vé không được hủy |
| 242 | `CHANGE_NOT_ALLOWED` | Hết hạn đổi |
| 243 | `CHANGE_ROUTE_MISMATCH` | Chuyến mới khác tuyến |
| 244 | `CHANGE_CLASS_DOWNGRADE` | Hạng mới thấp hơn hạng cũ |
| 245 | `TICKET_STATE_INVALID` | Vé không ở trạng thái `ISSUED` |
| **Thông báo** | | |
| 250 | `NOTIFICATION_NOT_FOUND` | Không có thông báo, hoặc thông báo của người khác |
| **Lỗi yêu cầu** | | |
| 300 | `BAD_SYNTAX` | Sai cú pháp ABNF, `%` sai, `request id` sai |
| 301 | `UNKNOWN_COMMAND` | Lệnh không tồn tại |
| 302 | `WRONG_FIELD_COUNT` | Sai số trường của lệnh |
| 303 | `LINE_TOO_LONG` | Dòng quá 4096 byte |
| 304 | `NEED_HELLO` | Chưa `HELLO`, hoặc phiên bản giao thức không hỗ trợ |
| 305 | `NOT_AUTHENTICATED` | Lệnh cần đăng nhập |
| 306 | `FORBIDDEN` | Cần quyền quản trị |
| 307 | `ALREADY_AUTHENTICATED` | Đã đăng nhập rồi |
| **Lỗi hệ thống** | | |
| 900 | `INTERNAL_ERROR` | Lỗi không lường trước (chi tiết chỉ ghi vào log server) |
| 901 | `DATABASE_BUSY` | SQLite bận quá `busy_timeout` |
| 902 | `GATEWAY_UNAVAILABLE` | Server chưa cấu hình VNPAY khi `PAY`, hoặc chưa cấu hình SMTP khi `VERIFY_EMAIL`, `FORGOT_PASSWORD` |
| 903 | `SERVER_FULL` | Đã đủ số client tối đa; server gửi mã này rồi đóng kết nối |

Một lỗi chỉ có một mã. Nếu một yêu cầu sai nhiều chỗ, server báo lỗi đầu tiên theo thứ tự: 3xx (cú pháp, phiên, quyền) → 2xx (nghiệp vụ).

## 7. Danh sách lệnh

Quy ước trong bảng: `<id>` là `request id`; trường trong `[...]` được để **rỗng** (vẫn giữ dấu `|`); "**Phiên**" là trạng thái tối thiểu (mục 5.1).

### 7.0. Các trường dùng chung: ý nghĩa và nguồn gốc

Nhiều trường xuất hiện ở nhiều lệnh. Bảng này nói mỗi trường là gì, **ai tạo ra**, client **lấy ở đâu** và dùng vào việc gì. Client không tự đặt giá trị cho các trường do server cấp; chỉ dùng lại giá trị đã nhận.

| Trường | Là gì | Ai tạo, lấy từ đâu | Dùng để |
|---|---|---|---|
| `<id>` (`request id`) | Số nguyên đánh dấu một yêu cầu | **Client** tự tạo: bắt đầu từ 1, tăng 1 sau mỗi yêu cầu (mục 5.3). Server chép nguyên vào phản hồi (`RES`, `ROW`); chỉ dùng `0` khi không đọc được request id của yêu cầu (mục 4). Tin `PUSH` không có | Khớp phản hồi với đúng yêu cầu, nhất là khi gửi nhiều yêu cầu liền nhau. Không lưu vào database, không có nghĩa nghiệp vụ, chỉ có giá trị trong một kết nối |
| `user id` | Số định danh người dùng | **Server** cấp khi `REGISTER` (khóa chính bảng `users`); client nhận trong phản hồi `REGISTER` và `LOGIN` | Client biết mình là ai; các lệnh sau không gửi lại vì server đã gắn kết nối với người dùng (mục 5.2) |
| `token` | Chuỗi bí mật 32 ký tự hex đại diện một phiên đăng nhập | **Server** sinh ngẫu nhiên ở `LOGIN`/`RESUME` (mục 5.2) | Chỉ để gửi lại cho `RESUME` sau khi rớt mạng; không gắn vào các lệnh khác; không ghi vào log |
| `flight id` | Số định danh một chuyến bay cụ thể (một giờ bay của một số hiệu), khác với số hiệu `VN213` vốn lặp lại hằng ngày | **Server**, khóa chính bảng `flights`. Client lấy từ cột `flight id` của `ROW` trong `SEARCH` | Chọn chuyến cho `SEATMAP`, `BOOK`, `CHANGE_QUOTE`, `CHANGE_TICKET`, `SET_FLIGHT_STATUS` |
| `mã đặt chỗ` | Mã 6 ký tự cho cả một lần đặt (có thể nhiều hành khách, khứ hồi), người dùng đọc và nhớ được, ví dụ `K7Q2MX` | **Server** sinh ngẫu nhiên khi `BOOK` thành công, dùng bảng chữ bỏ `I`, `O`, `0`, `1` để khỏi nhầm; trùng thì sinh lại. Client nhận trong phản hồi `BOOK` hoặc `BOOKINGS` | Xem các vé của lần đặt đó (`LIST_TICKETS`) |
| `order id` | Số định danh một **đơn thanh toán** (đặt mới `BOOKING` hoặc đổi vé `CHANGE`) | **Server** tạo khi `BOOK`, hoặc khi `CHANGE_TICKET` phải trả thêm tiền (phản hồi `102`) | `PAY` để lấy link thanh toán, `ORDER` để hỏi trạng thái. Một mã đặt chỗ có thể có nhiều đơn (đặt, rồi đổi vé) |
| `số vé` | Số 13 chữ số của **một vé**: một hành khách trên một chặng | **Server** cấp khi đơn được thanh toán xong (vé thành `ISSUED`); chưa thanh toán thì chưa có. Client lấy từ `LIST_TICKETS` | `TICKET_DETAIL`, `CANCEL_QUOTE`, `CANCEL_TICKET`, `CHANGE_QUOTE`, `CHANGE_TICKET` |
| `notification id` | Số định danh một thông báo | **Server** tạo khi lưu thông báo; client lấy từ `NOTIFICATIONS` hoặc từ tin `PUSH` | `MARK_READ` để đánh dấu đã đọc |
| `username`, `email`, `password`, `phone` | Thông tin tài khoản | **Người dùng nhập** | Đăng ký, đăng nhập. Mật khẩu chỉ đi trên đường truyền ở `REGISTER`/`LOGIN`/`RESET_PASSWORD`, server băm trước khi lưu, bị che khi ghi log (mục 11) |
| `from`, `to`, `mã hãng` | Mã sân bay (3 chữ, `HAN`), mã hãng (2 chữ, `VN`) theo IATA | **Người dùng chọn** từ danh mục có sẵn trong database (`airports`, `airlines`) | Điều kiện tìm kiếm; cũng có trong kết quả |
| `hạng` | Hạng ghế `ECONOMY` hoặc `BUSINESS` | **Người dùng chọn** | Giá, số ghế, quy tắc hủy và đổi đều phụ thuộc hạng |
| `giờ server` | Thời điểm hiện tại của server, giờ Unix | **Server** | Client tính độ lệch đồng hồ để hiện đếm ngược giữ ghế cho đúng |
| `hạn giữ ghế` | Thời điểm đơn hết hạn giữ ghế | **Server** tính = lúc tạo đơn + `HOLD_SECONDS` | Client hiện đếm ngược; qua mốc này chưa trả tiền thì đơn `EXPIRED` |

Ba loại định danh hay bị nhầm: `order id` là đơn thanh toán (tiền), `mã đặt chỗ` là lần đặt (người dùng đọc), `số vé` là một vé của một hành khách trên một chặng. Quan hệ: mỗi đơn thuộc về một mã đặt chỗ; một mã đặt chỗ có một hoặc nhiều vé.

### 7.1. Kết nối và tài khoản

| Lệnh | Phiên | Phản hồi thành công |
|---|---|---|
| `HELLO\|<id>\|<phiên bản giao thức>\|<tên client>` | CONNECTED | `RES\|<id>\|100\|OK\|<phiên bản server>\|<giờ server>\|<số giây giữ ghế>` |
| `PING\|<id>` | READY | `RES\|<id>\|100\|PONG\|<giờ server>` |
| `VERIFY_EMAIL\|<id>\|<email>` | READY, AUTHENTICATED | `RES\|<id>\|100\|<text>` |
| `REGISTER\|<id>\|<username>\|<email>\|<password>\|[phone]\|<mã 6 chữ số>` | READY | `RES\|<id>\|100\|OK\|<user id>` |
| `LOGIN\|<id>\|<username>\|<password>` | READY | `RES\|<id>\|100\|OK\|<user id>\|<username>\|<is admin 0/1>\|<token>\|<email>\|[phone]` |
| `RESUME\|<id>\|<token>` | READY | Như `LOGIN` (token mới) |
| `FORGOT_PASSWORD\|<id>\|<email>` | READY | `RES\|<id>\|100\|<text>` |
| `RESET_PASSWORD\|<id>\|<email>\|<mã 6 chữ số>\|<mật khẩu mới>` | READY | `RES\|<id>\|100\|OK` |
| `LOGOUT\|<id>` | AUTHENTICATED | `RES\|<id>\|100\|OK` |
| `PROFILE\|<id>` | AUTHENTICATED | `RES\|<id>\|100\|OK\|<user id>\|<username>\|<email>\|[phone]\|[danh xưng]\|[họ tên]\|[ngày sinh]\|[số giấy tờ]` |
| `UPDATE_PROFILE\|<id>\|<email>\|[phone]\|[danh xưng]\|[họ tên]\|[ngày sinh]\|[số giấy tờ]\|[mã 6 chữ số]` | AUTHENTICATED | `RES\|<id>\|100\|OK` |
| `CHANGE_PASSWORD\|<id>\|<mật khẩu cũ>\|<mật khẩu mới>` | AUTHENTICATED | `RES\|<id>\|100\|OK` |
| `QUIT\|<id>` | mọi trạng thái | `RES\|<id>\|100\|BYE`, rồi server đóng kết nối |

Phiên bản giao thức hiện tại là `1`. Server trả `304` nếu client gửi giá trị khác.

Ý nghĩa từng lệnh:

- **`HELLO`**: lệnh đầu tiên bắt buộc sau khi kết nối. Client báo phiên bản giao thức và tên mình; server báo phiên bản của nó, giờ hiện tại (để client biết độ lệch đồng hồ) và số giây giữ ghế. Thành công thì kết nối chuyển từ `CONNECTED` sang `READY`. Gửi lệnh nào khác trước đó nhận `304`.
- **`PING`**: kiểm tra kết nối còn sống và đo độ trễ, không đổi trạng thái. Server trả `PONG` kèm giờ server.
- **`VERIFY_EMAIL`**: xin mã xác thực gửi tới một email **chưa có tài khoản**, để dùng trong `REGISTER` hoặc khi đổi email bằng `UPDATE_PROFILE`. Vừa xin mã chưa đầy 60 giây vẫn nhận `100` nhưng không có thư mới, mã trước vẫn dùng được. `100` nghĩa là thư đã vào hàng đợi, không bảo đảm thư đã tới nơi. Lỗi: `200` email sai dạng, `202` email đã có tài khoản, `902` server chưa cấu hình SMTP.
- **`REGISTER`**: tạo tài khoản mới, kèm mã của `VERIFY_EMAIL` cho đúng email đó. **Không** tự đăng nhập; client phải gửi tiếp `LOGIN`. `phone` được để rỗng. Mã chỉ bị hủy khi tạo xong tài khoản, nên gặp `201` thì đổi tên rồi gửi lại cùng mã. Lỗi: `206` mã không dùng được, `201` trùng tên đăng nhập, `202` trùng email, `204` mật khẩu dưới 8 ký tự, `200` sai định dạng (ví dụ email).
- **`LOGIN`**: đăng nhập bằng tên đăng nhập và mật khẩu. Thành công thì kết nối chuyển sang `AUTHENTICATED` và server trả `token` để dùng cho `RESUME`. Cột `<is admin 0/1>` cho client biết có hiện chức năng điều hành bay hay không; `<email>` và `[phone]` của tài khoản để client điền sẵn thông tin liên hệ khi đặt vé. Lỗi: `203` sai tên hoặc mật khẩu, `307` kết nối này đã đăng nhập. Nếu tài khoản đang đăng nhập ở kết nối khác thì kết nối cũ bị đẩy ra (mục 5.2).
- **`RESUME`**: đăng nhập lại bằng `token` của lần `LOGIN` trước, dùng khi rớt mạng và client kết nối lại. Phải `HELLO` trước. Thành công thì trả token **mới** (token cũ bị hủy). Lỗi `205` nếu token sai, hết hạn (24 giờ), đã `LOGOUT`, hoặc server đã khởi động lại.
- **`FORGOT_PASSWORD`**: xin mã đặt lại mật khẩu, gửi tới email của tài khoản. Email không có tài khoản, hoặc vừa xin mã chưa đầy 60 giây, vẫn nhận `100` nhưng không có thư, để người ngoài không dò được email nào đã đăng ký. Lỗi: `200` email sai dạng, `902` server chưa cấu hình SMTP.
- **`RESET_PASSWORD`**: đổi mật khẩu bằng mã trong email. **Không** tự đăng nhập. Phiên đang mở của tài khoản bị ngắt và token cũ mất hiệu lực. Lỗi: `206` mã không dùng được, `204` mật khẩu dưới 8 ký tự, `200` sai định dạng.
- **`LOGOUT`**: kết thúc phiên đăng nhập, hủy token, quay về `READY`. Kết nối vẫn mở, client có thể `LOGIN` bằng tài khoản khác.
- **`PROFILE`**: xem toàn bộ hồ sơ tài khoản hiện tại của người đang đăng nhập. Các trường trong ngoặc vuông (`phone`, `danh xưng`, `họ tên`, `ngày sinh`, `số giấy tờ`) có thể rỗng nếu chưa khai báo.
- **`UPDATE_PROFILE`**: cập nhật hồ sơ tài khoản của người đang đăng nhập. `username` không đổi được. Quy tắc từng trường:
  - `email`: **bắt buộc**, đúng dạng email; lưu chữ thường; trùng với tài khoản khác nhận `202`.
  - `mã 6 chữ số`: **bắt buộc khi `email` khác email hiện tại** (không phân biệt hoa thường), lấy bằng `VERIFY_EMAIL` với email mới; sai hoặc thiếu nhận `206`. Giữ email cũ thì để rỗng, server bỏ qua trường này.
  - `phone`: **không bắt buộc** (được để rỗng); nếu có thì dài tối đa 20 ký tự, chỉ gồm chữ số và có thể bắt đầu bằng `+`.
  - `danh xưng`: **không bắt buộc** (được để rỗng); nếu có thì là `MR` hoặc `MS`.
  - `họ tên`: **không bắt buộc** (được để rỗng); nếu có thì tối đa 150 byte.
  - `ngày sinh`: **không bắt buộc** (được để rỗng); nếu có thì là ngày có thật dạng `YYYY-MM-DD`, từ `1900-01-01` đến hôm nay.
  - `số giấy tờ`: **không bắt buộc** (được để rỗng); nếu có thì tối đa 20 byte.
  - Sai quy tắc bất kỳ trường nào nhận `200`. Việc sửa hồ sơ chỉ dùng cho các lần đặt vé sau, không sửa các vé hay đặt chỗ đã tạo.
- **`CHANGE_PASSWORD`**: đổi mật khẩu khi đang đăng nhập. Phải nhập đúng `mật khẩu cũ` (sai nhận `203`). `mật khẩu mới` dưới 8 ký tự nhận `204`, chứa ký tự không hợp lệ hoặc quá 128 byte nhận `200`. Phiên hiện tại vẫn được giữ nguyên (không bị đăng xuất), mã đặt lại mật khẩu cũ (nếu có) bị hủy.
- **`QUIT`**: đóng kết nối có chủ đích. Server trả `BYE` rồi mới đóng, nên client biết lệnh đã được nhận. Dùng được ở mọi trạng thái.

`<số giây giữ ghế>` trong phản hồi `HELLO` là giá trị `HOLD_SECONDS` của server đang chạy (mặc định `900`, demo có thể đặt `120`; decisions.md ADR-004). Client dùng số này, không tự giả định 900.

### 7.2. Tìm kiếm và so sánh

**`SEARCH|<id>|<from>|<to>|<ngày đi>|[ngày về]|<số khách>|<hạng>|[sắp xếp]|[hãng]`** — phiên READY.

- `from`, `to`: mã sân bay IATA 3 chữ (`HAN`). Ngày: `YYYY-MM-DD` theo giờ Việt Nam. Số khách 1–9. Hạng: `ECONOMY` hoặc `BUSINESS`.
- Sắp xếp: `PRICE` (mặc định), `DURATION`, `DEPART`. Hãng: mã 2 chữ (`VN`), rỗng là mọi hãng.
- Thứ tự trường đầu giữ đúng như ví dụ trong plan.

```
RES|<id>|101|OK|<n>
ROW|<id>|<chiều OUT/RET>|<flight id>|<mã hãng>|<tên hãng>|<số hiệu>|<from>|<to>|<giờ đi>|<giờ đến>|<số phút bay>|<hạng>|<giá 1 khách>|<số ghế trống>|<trạng thái chuyến>
```

**`COMPARE|<id>|<from>|<to>|<ngày đi>|<số khách>|<hạng>`** — phiên READY. So sánh các hãng trên một tuyến trong một ngày. Mỗi `ROW` là một hãng có chuyến còn đủ ghế cho `số khách`: số chuyến, giá thấp nhất và trung bình (cho 1 khách), thời gian bay ngắn nhất (số phút) và giờ đi sớm nhất. Hãng không có chuyến phù hợp thì không xuất hiện; `n` = 0 là hợp lệ. Các trường đầu vào có ý nghĩa như ở `SEARCH`.

```
RES|<id>|101|OK|<n>
ROW|<id>|<mã hãng>|<tên hãng>|<số chuyến>|<giá thấp nhất>|<giá trung bình>|<số phút bay ngắn nhất>|<giờ đi sớm nhất>
```

**`SEATMAP|<id>|<flight id>|<hạng>`** — phiên READY.

```
RES|<id>|101|OK|<n>
ROW|<id>|<số ghế, ví dụ 12A>|<FREE hoặc TAKEN>
```

Trả về sơ đồ ghế của một chuyến, ở hạng đã chọn, để client vẽ và cho người dùng chọn ghế trước khi `BOOK`. Lỗi: `210` không có chuyến. Sơ đồ chỉ phản ánh lúc truy vấn; ghế `FREE` vẫn có thể bị người khác lấy trước, khi đó `BOOK` trả `220`.

Server không phân biệt "đang giữ" với "đã bán" trong sơ đồ ghế, để không lộ thông tin đơn của người khác.

### 7.3. Đặt vé và thanh toán

**`BOOK|<id>|<hạng>|<email liên hệ>|<điện thoại liên hệ>|<flight id đi>|[flight id về]|<n>|` + `n` nhóm 6 trường hành khách** — phiên AUTHENTICATED.

Mỗi nhóm hành khách: `<danh xưng>|<họ tên>|<ngày sinh>|<số giấy tờ>|[ghế chiều đi]|[ghế chiều về]`. Ghế để rỗng thì server tự chọn ghế trống đầu tiên. Không có chiều về thì để rỗng `flight id về` và các `ghế chiều về`. Tổng số trường phải đúng `8 + 6 × n` (n tối đa 9 → 62 trường, dưới giới hạn 64 ở mục 4).

Kiểm tra giá trị (vi phạm một điều thì cả lần đặt bị từ chối với `200`, không giữ ghế nào):

| Trường | Quy tắc |
|---|---|
| `hạng` | `ECONOMY` hoặc `BUSINESS` |
| `email liên hệ` | Đúng dạng: một `@`, sau `@` có dấu chấm không đứng đầu và không đứng cuối, không có khoảng trắng. Có thể khác email của tài khoản; server không kiểm tra hộp thư có tồn tại |
| `điện thoại liên hệ` | **Bắt buộc**, 8 đến 20 ký tự: chữ số, có thể bắt đầu bằng `+` |
| `flight id đi` | Lớn hơn 0 |
| `flight id về` | Rỗng (một chiều), hoặc lớn hơn 0 và khác `flight id đi` |
| `n` | Từ 1 đến 9 |
| `danh xưng` | `MR` (ông, nam) hoặc `MS` (bà, nữ) |
| `họ tên` | **Bắt buộc**, tối đa 150 byte |
| `ngày sinh` | **Bắt buộc**, ngày có thật dạng `YYYY-MM-DD`, từ `1900-01-01` đến hôm nay |
| `số giấy tờ` | **Bắt buộc** (CCCD hoặc hộ chiếu), tối đa 20 byte; server không kiểm tra định dạng |
| `ghế chiều đi` | Được rỗng (server tự chọn); tối đa 4 byte; ghế không tồn tại hoặc đã có người thì báo `220` khi giữ ghế |
| `ghế chiều về` | Được rỗng; **phải rỗng nếu không có chiều về** |

Trong nhóm hành khách chỉ hai trường ghế được để rỗng, và vẫn phải giữ đủ dấu `|`. Server không phát hiện hai hành khách trùng thông tin.

```
RES|<id>|101|OK|<số dòng>|<mã đặt chỗ>|<order id>|<tổng tiền>|<hạn giữ ghế>
ROW|<id>|<thứ tự khách, từ 1>|<OUT/RET>|<flight id>|<số ghế>|<giá>
```

Lỗi hay gặp: `220`, `221`, `222`, `211`.

**`PAY|<id>|<order id>`** — phiên AUTHENTICATED. Tạo link thanh toán VNPAY. Đơn `HOLD` → `PENDING_PAYMENT`. Gọi lại khi đơn đang `PENDING_PAYMENT` thì trả lại đúng link cũ. Vé **chưa** được cấp ở bước này: kết quả đến sau bằng `PUSH|ORDER` và `PUSH|TICKET` (mục 8).

Lỗi: `223` không có đơn hoặc đơn của người khác; `224` đơn đã hết hạn giữ ghế; `225` đơn không ở trạng thái chờ thanh toán (đã `PAID`, `FAILED`, đang `VERIFYING`); `902` server chưa cấu hình VNPAY. `hạn của link` trùng `hạn giữ ghế` của đơn.

```
RES|<id>|100|OK|<link thanh toán, đã thoát ký tự>|<hạn của link>
```

**`ORDER|<id>|<order id>`** — phiên AUTHENTICATED. Xem trạng thái hiện tại của một đơn (đặt mới `BOOKING` hoặc đổi vé `CHANGE`). Client dùng để hỏi lại sau khi người dùng quay về từ trang VNPAY, hoặc khi nghi đơn đã hết hạn giữ ghế. `hạn giữ ghế` là mốc đơn chuyển `EXPIRED` nếu chưa trả tiền. Lỗi: `223` không có đơn hoặc đơn của người khác.

```
RES|<id>|100|OK|<order id>|<BOOKING/CHANGE>|<trạng thái>|<số tiền>|<hạn giữ ghế>|<mã đặt chỗ>
```

**`CANCEL_ORDER|<id>|<order id>`** — phiên AUTHENTICATED. Khách tự hủy một đơn chưa trả tiền (`HOLD` hoặc `PENDING_PAYMENT`, còn hạn giữ ghế). Đơn thành `EXPIRED`, ghế được nhả ngay và đơn không còn tính vào giới hạn 2 đơn chờ thanh toán. Với đơn `CHANGE`, vé cũ giữ nguyên. Server không gửi `PUSH` vì người dùng vừa tự làm. Link VNPAY đã tạo không thu hồi được: nếu người dùng vẫn trả tiền qua link đó thì không có vé, tiền được hoàn toàn bộ ([business-rules.md](business-rules.md) mục 3.4).

Lỗi: `223` không có đơn hoặc đơn của người khác; `224` đơn đã hết hạn giữ ghế hoặc đã hủy; `225` đơn đang `VERIFYING`, hoặc đã `PAID`, `FAILED`.

```
RES|<id>|100|OK
```

### 7.4. Quản lý vé

| Lệnh | Phản hồi thành công |
|---|---|
| `BOOKINGS\|<id>` | `101`, mỗi `ROW`: `<mã đặt chỗ>\|<ONE_WAY/ROUND_TRIP>\|<ngày tạo>\|<from>\|<to>\|<giờ đi chặng đầu>\|<trạng thái đơn gần nhất>\|[order id chờ trả]\|[số tiền]\|[hạn giữ ghế]\|<email liên hệ>\|[điện thoại liên hệ]\|<số vé>\|<số vé đã hủy>` |
| `UPDATE_CONTACT\|<id>\|<mã đặt chỗ>\|<email liên hệ>\|<điện thoại liên hệ>` | `100\|OK` |
| `LIST_TICKETS\|<id>\|<mã đặt chỗ>` | `101`, mỗi `ROW`: `<số vé>\|<họ tên>\|<số hiệu chuyến>\|<from>\|<to>\|<giờ đi>\|<ghế>\|<hạng>\|<trạng thái vé>\|<giá>\|<hủy được 0/1>` |
| `TICKET_DETAIL\|<id>\|<số vé>` | `100\|OK\|<số vé>\|<mã đặt chỗ>\|<họ tên>\|<số giấy tờ>\|<tên hãng>\|<số hiệu>\|<from>\|<to>\|<giờ đi>\|<giờ đến>\|<ghế>\|<hạng>\|<giá>\|<trạng thái>\|<giờ cấp>`. Đủ thông tin để in vé |
| `CANCEL_QUOTE\|<id>\|<số vé>` | `100\|OK\|<phí hoàn>\|<số tiền được hoàn>`. Chỉ báo giá, không đổi gì |
| `CANCEL_TICKET\|<id>\|<số vé>` | `100\|OK\|<trạng thái vé mới>\|<số tiền hoàn>` |
| `CHANGE_QUOTE\|<id>\|<số vé>\|<flight id mới>\|<hạng mới>` | `100\|OK\|<phí đổi>\|<chênh lệch>\|<tổng phải trả>` |
| `CHANGE_TICKET\|<id>\|<số vé>\|<flight id mới>\|<hạng mới>\|[ghế]` | Tổng = 0: `100\|DONE\|<số vé mới>`. Tổng > 0: `102\|PAYMENT_REQUIRED\|<order id>\|<số tiền>\|<hạn giữ ghế>`, sau đó client gọi `PAY` |

Tất cả lệnh ở mục 7.4 cần phiên AUTHENTICATED và chỉ làm việc với vé, đặt chỗ của chính người đăng nhập (vé của người khác nhận `240`). Số tiền tính theo [business-rules.md](business-rules.md) mục 4; đơn vị tiền xem mục 9.

- **`BOOKINGS`**: danh sách các đặt chỗ của người dùng. Mỗi dòng là một `mã đặt chỗ`; `from`, `to`, `giờ đi` lấy từ chặng đầu. Muốn xem vé của đặt chỗ nào thì gửi tiếp `LIST_TICKETS`. Ba trường `order id chờ trả`, `số tiền`, `hạn giữ ghế` là đơn đang `HOLD` hoặc `PENDING_PAYMENT` và còn hạn của đặt chỗ đó (đặt mới hoặc đổi vé), để client cho thanh toán lại mà người dùng không phải nhớ mã đơn; không có đơn chờ trả thì cả ba rỗng. Có nhiều đơn chờ thì trả đơn hết hạn sớm nhất. Tiếp theo là `email liên hệ` và `điện thoại liên hệ` hiện tại của đặt chỗ. `số vé` là số vé đã cấp, không tính vé cũ đã đổi sang vé khác (`0` khi chưa thanh toán); `số vé đã hủy` bằng `số vé` nghĩa là cả đặt chỗ đã hủy. `trạng thái đơn gần nhất` là `CANCELLED` khi khách tự hủy đơn đó bằng `CANCEL_ORDER`; trong database và trong `ORDER` đơn này là `EXPIRED`.
- **`UPDATE_CONTACT`**: cập nhật `email liên hệ` và `điện thoại liên hệ` của một đặt chỗ đã tạo. Cả hai trường đều **bắt buộc**, kiểm tra cùng quy tắc với lệnh `BOOK` (`email` đúng dạng; `điện thoại` 8–20 ký tự, chữ số, có thể bắt đầu bằng `+`). Chỉ chủ sở hữu đặt chỗ mới sửa được; mã đặt chỗ không tồn tại hoặc của người khác nhận `240`, sai định dạng nhận `200`. Thay đổi áp dụng cho các email vé và thông báo gửi về sau cho đặt chỗ đó.
- **`LIST_TICKETS`**: danh sách vé thuộc một đặt chỗ, mỗi dòng một vé (một hành khách trên một chặng; khứ hồi có hai vé cho mỗi người). Đây là dạng tóm tắt để hiện danh sách. `hủy được` là `1` khi vé còn trong hạn hủy lúc hỏi (cùng cách tính với `CANCEL_QUOTE`), để client không hiện nút hủy cho vé đã quá hạn. Đây chỉ là gợi ý cho giao diện: `CANCEL_TICKET` vẫn kiểm tra lại, và vẫn báo `225` khi vé đang có đơn đổi chờ thanh toán.
- **`TICKET_DETAIL`**: chi tiết một vé, đủ để in vé điện tử. `giờ cấp` là lúc đơn được thanh toán xong và vé chuyển sang `ISSUED`. Lỗi: `240`.
- **`CANCEL_QUOTE`**: hỏi trước "nếu hủy vé này thì sao" mà **không** đổi gì. Trả `phí hoàn` (0 khi hãng hủy, đổi lịch hoặc hoãn từ 3 giờ sau khi khách đặt vé) và `số tiền được hoàn` = giá vé − phí, tối thiểu 0. Client nên hiện cho người dùng xác nhận trước khi gửi `CANCEL_TICKET`. Lỗi: `240`, `241` (quá hạn hủy, hoặc vé phổ thông còn dưới 24 giờ), `245` (vé không còn `ISSUED`).
- **`CANCEL_TICKET`**: hủy vé thật, với con số đúng như `CANCEL_QUOTE` tại thời điểm gọi (có thể khác nếu đã qua mốc 24 giờ). Ghế được nhả ngay. `trạng thái vé mới` là `CANCEL_REQUESTED` khi cần hoàn tiền qua VNPAY, hoặc `REFUNDED` khi số tiền hoàn bằng 0. Kết quả hoàn tiền thật đến sau bằng `PUSH|REFUND`. Lỗi như `CANCEL_QUOTE`, thêm `225` khi vé đang có một đơn đổi chờ thanh toán.
- **`CHANGE_QUOTE`**: hỏi trước việc đổi sang chuyến `flight id mới` và `hạng mới`, không đổi gì. `phí đổi` là phí cố định theo hạng; `chênh lệch` là max(0, giá mới − giá cũ), không bao giờ âm vì giá thấp hơn không được hoàn; `tổng phải trả` = phí đổi + chênh lệch. Lỗi: `243` khác tuyến, `244` hạng thấp hơn, `242` quá hạn đổi, `220`/`221` hết ghế, `211` chuyến mới không đặt được, `210` không có chuyến mới, `200` đổi sang đúng chuyến và hạng đang có.
- **`CHANGE_TICKET`**: đổi vé thật. `ghế` rỗng thì server chọn ghế trống đầu tiên. Khi tổng phải trả bằng 0 thì đổi ngay (`DONE`, vé cũ thành `EXCHANGED`, vé mới `ISSUED`). Khi lớn hơn 0 thì server giữ ghế mới và tạo đơn `CHANGE` (`PAYMENT_REQUIRED`); client gọi `PAY` với `order id` đó. Nếu đơn hết hạn hoặc thất bại thì vé cũ giữ nguyên. Lỗi thêm: `220` ghế chọn đã có người giữ, `222` đã có 2 đơn chờ thanh toán, `225` vé đã có một đơn đổi chờ thanh toán.

Hủy vé có thể kéo theo gọi API hoàn tiền của VNPAY, việc này chậm. Server trả lời `CANCEL_TICKET` **ngay sau khi** ghi trạng thái `CANCEL_REQUESTED` vào database; luồng nền gọi VNPAY sau đó (mỗi 5 giây một lượt), kết quả hoàn tiền đến sau bằng `PUSH|REFUND`.

Trường hợp hãng hủy, đổi lịch hoặc hoãn chuyến từ 3 giờ trở lên sau khi khách đặt vé, `CANCEL_QUOTE`/`CHANGE_QUOTE` tự trả phí 0 theo [business-rules.md](business-rules.md) mục 5; client không cần lệnh riêng.

### 7.5. Thông báo

| Lệnh | Phản hồi thành công |
|---|---|
| `NOTIFICATIONS\|<id>\|<chỉ chưa đọc 0/1>` | `101`, mỗi `ROW`: `<notification id>\|<ORDER/TICKET/FLIGHT/REFUND/ACCOUNT>\|<giờ tạo>\|<đã đọc 0/1>\|<nội dung>\|[mã đặt chỗ]` |
| `MARK_READ\|<id>\|<notification id>` | `100\|OK` |

Cả hai lệnh cần phiên AUTHENTICATED.

- **`NOTIFICATIONS`**: lấy danh sách thông báo của người dùng. `chỉ chưa đọc` = `1` thì chỉ trả thông báo chưa đọc, `0` thì trả tất cả. Loại thông báo cho biết nguồn: `ORDER` (đơn), `TICKET` (vé), `FLIGHT` (hãng đổi hoặc hủy chuyến), `REFUND` (hoàn tiền), `ACCOUNT` (tài khoản). Đây là kho lưu; tin `PUSH` (mục 8) chỉ là bản báo ngay lúc đang online của cùng thông báo. `mã đặt chỗ` là đặt chỗ liên quan để client mở thẳng tới đơn; để rỗng khi không có, hoặc khi người dùng có nhiều đặt chỗ trên chuyến bị đổi.
- **`MARK_READ`**: đánh dấu một thông báo là đã đọc. Chỉ đánh dấu được thông báo của chính người dùng; thông báo không có hoặc của người khác nhận `250`. Đánh dấu lại tin đã đọc vẫn trả `100|OK`. `notification id` sai định dạng nhận `200`.

Sau khi đăng nhập, client **NÊN** gọi `NOTIFICATIONS|<id>|1` để nhận các thông báo phát sinh lúc offline.

### 7.6. Điều hành bay

**`SET_FLIGHT_STATUS|<id>|<flight id>|<DELAY/RESCHEDULE/CANCEL>|[giờ đi mới]|<lý do>`** — phiên AUTHENTICATED, tài khoản quản trị. `giờ đi mới` bắt buộc với `DELAY`, `RESCHEDULE`; để rỗng với `CANCEL`.

```
RES|<id>|100|OK|<số vé bị ảnh hưởng>
```

Server ghi `flight_events`, cập nhật chuyến, rồi gửi `PUSH|FLIGHT` cho mọi người có vé đang online, lưu thông báo và email cho tất cả (kể cả người offline). Chuyến bị `DELAY` hoặc `RESCHEDULE` vẫn được bán theo giờ mới, vẫn có trong `SEARCH` và `COMPARE`.

- `giờ đi mới` là thời điểm (giờ Unix, mục 9). `DELAY`: phải sau giờ đi cũ. `RESCHEDULE`: phải khác giờ đi cũ và ở tương lai. Giờ đến dời cùng khoảng với giờ đi.
- `<lý do>` bắt buộc, tối đa 255 byte. Mỗi người có vé nhận **một** thông báo cho chuyến, dù có nhiều vé. Email gửi tới `email liên hệ` của đặt chỗ; các đặt chỗ có email khác nhau thì mỗi email nhận một thư. Chỉ tính vé `ISSUED`.
- Cả thay đổi, thông báo và email nằm trong một transaction: lỗi thì không có gì được ghi. Tin `PUSH` chỉ gửi sau khi đã lưu xong.
- Lỗi: `306` không phải quản trị, `302` sai số trường, `200` sai định dạng, thiếu lý do, `giờ đi mới` sai quy tắc hoặc trùng giờ với chuyến khác cùng số hiệu, `210` không có chuyến, `211` chuyến đã hủy, đã bay hoặc quá giờ đi.

## 8. Tin đẩy (PUSH)

Tin đẩy không có `request id` và không cần trả lời. Client **PHẢI** bỏ qua loại tin đẩy không biết. Mỗi tin (trừ `SESSION`) có `notification id` để client gọi `MARK_READ`.

| Tin | Khi nào |
|---|---|
| `PUSH\|ORDER\|<order id>\|<trạng thái mới>\|<notification id>\|<nội dung>` | Đơn đổi trạng thái (`PAID`, `FAILED`, `EXPIRED`) |
| `PUSH\|TICKET\|<mã đặt chỗ>\|<order id>\|<số vé được cấp>\|<notification id>` | Đã cấp vé sau thanh toán |
| `PUSH\|FLIGHT\|<flight id>\|<số hiệu>\|<DELAY/RESCHEDULE/CANCEL>\|<giờ đi cũ>\|[giờ đi mới]\|<notification id>\|<lý do>` | Chuyến có vé của người này bị thay đổi |
| `PUSH\|REFUND\|<số vé>\|<REFUNDED/REFUND_REJECTED>\|<số tiền>\|<notification id>` | Có kết quả hoàn tiền |
| `PUSH\|SESSION\|KICKED\|<lý do>` | Tài khoản đăng nhập ở nơi khác hoặc vừa đặt lại mật khẩu; server đóng kết nối ngay sau tin này |

Tin đẩy được gửi **nhiều nhất một lần** và không bảo đảm đến nơi. Server bỏ tin nếu người dùng không online, nếu khóa gửi của kết nối bận quá 50 ms, hoặc nếu bộ đệm gửi đầy vì client đọc chậm. Nếu chỉ gửi được một phần của tin, server đóng kết nối, vì phần còn thiếu làm hỏng các dòng sau; client kết nối lại bằng `RESUME`. Trừ `SESSION`, nội dung luôn có trong bảng `notifications` nên client đọc lại được bằng `NOTIFICATIONS`.

Tin đẩy chỉ mang thông tin tóm tắt. Muốn xem chi tiết, client gửi yêu cầu (`LIST_TICKETS`, `ORDER`...). Cách này giữ dòng ngắn và để database là nơi duy nhất có dữ liệu đầy đủ.

## 9. Kiểu dữ liệu

| Kiểu | Định dạng | Ví dụ |
|---|---|---|
| Số nguyên | Thập phân, không dấu `+`, không số 0 đứng đầu | `42` |
| Tiền | Số nguyên VND, có thể tới hàng chục tỷ (C dùng `int64_t`) | `1850000` |
| Ngày | `YYYY-MM-DD`, giờ Việt Nam | `2026-12-20` |
| Thời điểm | Giờ Unix, giây, UTC | `1797300000` |
| Đúng/sai | `0` hoặc `1` | `1` |
| Giá trị liệt kê | Chữ in hoa ASCII, đúng như database | `ECONOMY`, `PAID` |
| Mã sân bay / hãng | IATA, 3 / 2 ký tự in hoa | `SGN`, `VJ` |
| Văn bản | UTF-8, đã thoát ký tự theo mục 3 | `Nguyễn Văn An` |
| Trường rỗng | Không có ký tự nào giữa hai dấu `\|` | `\|\|` |

## 10. Ví dụ đầy đủ

`C:` là client gửi, `S:` là server gửi. Thời điểm và giá chỉ để minh họa.

```
C: HELLO|1|1|cli-0.1
S: RES|1|100|OK|1.0|1797300000|900
C: LOGIN|2|hien|matkhau123
S: RES|2|100|OK|7|hien|0|9f2c4e1a7b3d5c6e8f0a1b2c3d4e5f60|hien@example.com|0912345678
C: SEARCH|3|HAN|SGN|2026-12-16||2|ECONOMY|PRICE|
S: RES|3|101|OK|2
S: ROW|3|OUT|101|VJ|Vietjet Air|VJ123|HAN|SGN|1797382800|1797390600|130|ECONOMY|1250000|96|SCHEDULED
S: ROW|3|OUT|87|VN|Vietnam Airlines|VN213|HAN|SGN|1797390000|1797397800|130|ECONOMY|2100000|110|SCHEDULED
C: BOOK|4|ECONOMY|hien@example.com|0912345678|101||2|MR|Nguyễn Văn An|2004-03-15|001204000123|12A||MS|Trần Thị Bình|2004-08-20|001304000456|12B|
S: RES|4|101|OK|2|K7Q2MX|55|2500000|1797301000
S: ROW|4|1|OUT|101|12A|1250000
S: ROW|4|2|OUT|101|12B|1250000
C: PAY|5|55
S: RES|5|100|OK|https://sandbox.vnpayment.vn/paymentv2/vpcpay.html?vnp_Amount=250000000&vnp_OrderInfo=Thanh%2520toan%2520don%252055&vnp_TxnRef=55-1797300100|1797301000
S: PUSH|TICKET|K7Q2MX|55|2|301
S: PUSH|ORDER|55|PAID|301|Thanh toán thành công, đã cấp 2 vé Hà Nội → TP. Hồ Chí Minh, bay 16/12/2026 (mã đặt chỗ K7Q2MX)
C: LIST_TICKETS|6|K7Q2MX
S: RES|6|101|OK|2
S: ROW|6|7380000000001|Nguyễn Văn An|VJ123|HAN|SGN|1797382800|12A|ECONOMY|ISSUED|1250000|1
S: ROW|6|7380000000002|Trần Thị Bình|VJ123|HAN|SGN|1797382800|12B|ECONOMY|ISSUED|1250000|1
C: CANCEL_TICKET|7|7380000000002
S: RES|7|241|Vé phổ thông chỉ được hủy trước giờ bay ít nhất 24 giờ
C: SEARCH|8|HAN|HAN|2026-12-16||1|ECONOMY||
S: RES|8|200|Điểm đi và điểm đến phải khác nhau
C: search|9
S: RES|9|301|Lệnh không tồn tại
C: QUIT|10
S: RES|10|100|BYE
```

## 11. Ghi log

Server ghi mọi dòng gửi và nhận (yêu cầu của đề, 1 điểm), dạng:

```
2026-12-10T14:03:22+07:00 fd=5 127.0.0.1:53412 RECV LOGIN|2|hien|***
2026-12-10T14:03:22+07:00 fd=5 127.0.0.1:53412 SEND RES|2|100|OK|7|hien|0|***|hien@example.com|0912345678
```

Các trường **PHẢI** được thay bằng `***` trước khi ghi:

| Bản tin | Vị trí trường (đếm từ 0, tên lệnh là 0) |
|---|---|
| `REGISTER` | 4 (password), 6 (mã) |
| `LOGIN` | 3 (password) |
| `CHANGE_PASSWORD` | 2 (mật khẩu cũ), 3 (mật khẩu mới) |
| `RESET_PASSWORD` | 3 (mã), 4 (password) |
| `RESUME` | 2 (token) |
| `UPDATE_PROFILE` | 7 (số giấy tờ), 8 (mã) |
| Phản hồi `100` của `LOGIN`/`RESUME` | 7 (token) |
| Phản hồi `100` của `PROFILE` | 11 (số giấy tờ) |
| Phản hồi `100` của `PAY` | 4 (link thanh toán VNPAY) |
| `BOOK` | `11 + 6k` với mỗi hành khách thứ `k` (đếm `k` từ 0): số giấy tờ |
| Phản hồi `100` của `TICKET_DETAIL` | 7 (số giấy tờ) |

Lý do che hai trường mới:

- **Link thanh toán** chứa `vnp_TxnRef`, số tiền và thường cả chữ ký `vnp_SecureHash`; ai có link thì mở được trang thanh toán của đơn đó.
- **Số giấy tờ** (CCCD hoặc hộ chiếu) là dữ liệu cá nhân, lộ rồi thì không thu hồi được.


Phản hồi `RES` không mang tên lệnh (giao thức giữ nguyên dạng ở mục 6.1). Server biết dùng dòng nào của bảng nhờ `request_t` (request id và tên lệnh) mà mọi handler nhận và truyền cho `send_response` (ADR-014); không lưu "lệnh hiện tại" trong trạng thái kết nối.

Tên lệnh khi tra bảng được giải mã `%XX` giống cách server giải mã (mục 3), và so không phân biệt hoa thường, nên `LOG%49N|3|hien|pw` vẫn bị che trường 3 dù server trả `301`.

Nếu dòng sai cú pháp, không cắt được trường hoặc thiếu trường cần che, server che cả phần dữ liệu sau tên lệnh thay vì ghi nguyên văn.

Với yêu cầu `LOGIN`, `REGISTER`, `CHANGE_PASSWORD`, `RESET_PASSWORD`, `RESUME`, `UPDATE_PROFILE`, `BOOK`, "sai dạng" nghĩa là: `request id` không phải số, hoặc số trường không đúng (`LOGIN` 4, `REGISTER` 7, `CHANGE_PASSWORD` 4, `RESET_PASSWORD` 5, `RESUME` 3, `UPDATE_PROFILE` 9, `BOOK` là `8 + 6n` với `n` từ 1 đến 9). Khi đó dòng được ghi là `<lệnh>|***`, vì thiếu một trường thì mọi trường sau lệch chỗ và mật khẩu hoặc số giấy tờ có thể rơi vào ô không được che.

### 11.1. Những nơi khác cũng phải che

Quy tắc che không chỉ áp dụng cho file log; mọi nơi in hoặc lưu dữ liệu đều phải theo:

| Nơi | Cần che gì | Cách làm |
|---|---|---|
| In ra màn hình khi debug (`printf`, `fprintf(stderr)`) | Giống file log | Dùng chung một hàm che với phần ghi log, không in thẳng dòng thô |
| Log hoặc màn hình của client | Mật khẩu khi người dùng gõ, token | Tắt hiển thị khi gõ mật khẩu (`termios` bỏ cờ `ECHO`, hoặc `gtk_entry_set_visibility(entry, FALSE)` ở giao diện GTK), chỉ hiện khi người dùng bấm nút mắt; không in lại dòng `LOGIN` đã gửi |
| Bộ nhớ sau khi dùng xong | Mật khẩu, khóa bí mật | `OPENSSL_cleanse` (c-conventions.md mục 2.4) |
| Thông báo lỗi gửi cho client | Câu SQL, `errno` | Chỉ ghi vào log server, không gửi cho client (CWE-209) |
| File `.env` và Git | `ADMIN_PASSWORD`, mật khẩu ứng dụng SMTP, khóa VNPAY | Không đưa vào Git (project-plan.md) |

## 12. Giới hạn bảo mật đã biết

Kết nối client–server là TCP **không mã hóa**, nên mật khẩu đi trên mạng dưới dạng rõ. Mã hóa kênh (TLS) cho socket này nằm ngoài phạm vi các hàm mạng được dùng trong môn. Biện pháp: demo trên `localhost` hoặc mạng LAN tin cậy; mật khẩu vẫn được băm khi lưu; kênh ra ngoài Internet (VNPAY, SMTP) đều dùng TLS. Giới hạn này cần được nói rõ khi bảo vệ.

## 13. Thay đổi phiên bản

- Thêm trường ở **cuối** phản hồi hoặc tin đẩy, thêm lệnh mới, thêm mã phản hồi mới: vẫn là phiên bản 1 (client cũ bỏ qua theo quy tắc ở mục 2).
- Đổi thứ tự trường, đổi ý nghĩa mã, bỏ lệnh: tăng lên phiên bản 2; `HELLO` dùng để từ chối client cũ.
- Mọi thay đổi đặc tả phải được người còn lại xem trước khi merge (quy định ở mục 5 của plan).
