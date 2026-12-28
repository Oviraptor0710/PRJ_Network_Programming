# Kế hoạch phát triển ứng dụng đặt vé máy bay bằng C

> **Cập nhật 25/12/2026:** thanh toán dùng lại VNPAY Sandbox (ADR-017 của [decisions.md](decisions.md)). Ngày 24/12/2026 từng bỏ VNPAY trong một ngày (ADR-015), nay không còn hiệu lực.

- **Thời lượng:** 2 tuần, từ **Thứ Năm 10/12/2026** đến **Thứ Tư 23/12/2026**.
- **Nhịp làm việc:** 14–15 commit có nội dung mỗi tuần trên toàn nhóm (2 người).
- **Trạng thái ngày 10/12/2026:** đã xong commit 1–3 (môi trường, điều kiện VNPAY Sandbox, spike đường HTTPS công khai qua ngrok ngày 30/11). **Chưa có** merchant sandbox (`vnp_TmnCode`, `vnp_HashSecret`).
- **Nguyên tắc triển khai:** nghiệp vụ được kiểm thử qua client dòng lệnh trước; giao diện GTK bắt đầu từ ngày 14/12, chạy song song, dùng chung lõi mạng với client dòng lệnh.
- **Nguyên tắc kỹ thuật:** phần lập trình mạng chỉ dùng hàm và kỹ thuật có trong code mẫu `IT4062/` và lecture note IT4062 (xem mục 3). Thư viện C ngoài (SQLite, OpenSSL crypto, GTK…) được dùng tự do cho phần không phải socket.

## 1. Mục tiêu và phạm vi

Ứng dụng gồm client và server viết bằng C, giao tiếp qua TCP socket bằng giao thức tự định nghĩa. Người dùng đăng ký, đăng nhập, tìm và so sánh chuyến bay của ít nhất ba hãng, đặt vé cho một hoặc nhiều hành khách (một chiều hoặc khứ hồi), thanh toán qua VNPAY Sandbox, nhận mã vé qua email và tin nhắn trong ứng dụng, xem/hủy/đổi/in vé, và nhận thông báo khi chuyến bay đổi lịch, trễ hoặc bị hủy.

Phạm vi demo dùng dữ liệu chuyến bay mẫu, không gọi API đặt chỗ thật của hãng. **Thanh toán dùng VNPAY Sandbox thật**, không có nút “thanh toán thành công” giả lập. Chỉ dùng thẻ test; ứng dụng không bao giờ nhận hay lưu thông tin thẻ (người dùng nhập thẻ trên trang VNPAY). Phương thức demo: thẻ quốc tế test (thẻ tín dụng) và ATM/QR (ví điện tử) — phương thức nào sandbox không cho test được sẽ ghi rõ trong tài liệu demo.

## 2. Kiến trúc đồng thời đã chốt

### Server: mỗi kết nối một luồng (pthread) + một luồng nền

```
                 ┌─ luồng accept TCP ──► pthread_create ─► luồng client 1 ─┐
client TCP ────► │                                     ─► luồng client 2 ─┤
                 │                                     ─► …               │   conn_send()
ngrok → HTTP ──► ├─ luồng accept HTTP ─► luồng xử lý IPN/Return (ngắn) ───┼──► (khóa send_mutex
                 │                                                        │    của từng kết nối)
                 └─ luồng nền (1 s/lần): nhả ghế hết hạn, querydr đơn     ┘
                    VERIFYING, gửi lại email lỗi

Dữ liệu dùng chung: SQLite (mỗi luồng một connection, busy_timeout) ·
bảng online user_id → kết nối (online_mutex) · khóa nghiệp vụ ghế/đơn (booking_mutex)
```

- Mỗi luồng client làm tuần tự: `recv` → ghép bản tin → xử lý → `conn_send`. Việc chậm (SMTP, HTTPS tới VNPAY) chạy luôn trong luồng của client đó, chỉ chặn client đó.
- Listener TCP và listener HTTP chạy ở hai luồng accept riêng, cùng dùng mô hình mỗi kết nối một luồng.
- Mỗi kết nối có bộ đệm nhận riêng để ghép bản tin bị TCP chia/gộp; gửi bằng vòng lặp `send()` đến hết dữ liệu.

### Năm quy tắc đồng bộ bắt buộc

1. **Truyền socket vào luồng bằng vùng nhớ riêng:** `malloc` một struct kết nối cho mỗi client, không truyền `&client_socket` như `pthread_server.c`. Luồng tự `pthread_detach` và giải phóng khi kết thúc.
2. **Mọi lần gửi đi qua `conn_send()`** có khóa `send_mutex` của kết nối đó, kể cả khi luồng khác (IPN, admin, luồng nền) đẩy tin `PUSH|` vào. Như vậy hai bản tin không bao giờ chen nhau trên một socket.
3. **Bảng client online** (`user_id` → kết nối) chỉ thêm/xóa/tra cứu khi giữ `online_mutex`. Kết nối có bộ đếm tham chiếu, để không gửi vào kết nối vừa bị giải phóng.
4. **Giữ ghế, cấp vé, hủy/đổi vé là thao tác nguyên tử:** bao bằng `booking_mutex` và một transaction SQLite `BEGIN IMMEDIATE`. Bước “kiểm tra ghế trống rồi ghi giữ” không được tách rời.
5. **Thứ tự khóa cố định:** `booking_mutex` → `online_mutex` → `send_mutex`. Không gọi việc chậm (SMTP, HTTPS) khi đang giữ khóa.

### Client: luồng chính + luồng nhận

- Client dòng lệnh: luồng chính đọc bàn phím và gửi lệnh; một luồng phụ chỉ `recv()`, khớp phản hồi theo request id và in tin `PUSH|` ngay khi đến.
- Client GTK dùng chung module `client_core`: luồng nhận chuyển dữ liệu lên giao diện bằng `g_idle_add()`; giao diện không gọi `recv()` trực tiếp.

### Cấu trúc module

Server là modular monolith: một module nền tảng `core/` (mạng, ghép bản tin, log, database, mật mã, cấu hình, luồng nền; việc chọn handler theo tên lệnh dùng `if / else if` ở `server/dispatch.c`) và các module tính năng `auth`, `session`, `flight`, `booking`, `payment`, `notify`, `mailer`, mỗi module gồm handler → nghiệp vụ → repo, mỗi tầng là file riêng. Module tính năng gọi `core`, `core` không gọi ngược; không có vòng phụ thuộc giữa các module. Chi tiết, sơ đồ và phân công theo module: [architecture.md](architecture.md).

### Lý do chọn pthread và các mô hình đã cân nhắc

| Mô hình | Đánh giá |
|---|---|
| **Mỗi client một luồng (L4) — chọn** | Code xử lý mỗi client tuần tự, dễ viết; việc chậm không chặn client khác; nhóm đã quen pthread, quan trọng với lịch 2 tuần. Cái giá là phải khóa trạng thái dùng chung, được kiểm soát bằng 5 quy tắc trên. |
| `select()` (L5) | Không cần khóa vì chỉ một luồng, nhưng phải tự quản bộ đệm và trạng thái từng kết nối, và cần thêm worker + `pipe()` cho việc chậm. Hợp lý về kỹ thuật nhưng nhóm chưa quen. |
| Đa tiến trình `fork`/preforking (L3) | Ghế, phiên, client online nằm ở các tiến trình khác nhau → cần IPC để đẩy thông báo tới client do tiến trình khác giữ. |
| Non-blocking hỏi liên tục (L1) | Quay vòng tốn 100% CPU khi không có việc. |
| Lặp tuần tự (L2) | Một client chiếm server; không đạt yêu cầu nhiều client. |

## 3. Kiến thức IT4062 được dùng

| Thành phần | Hàm / kỹ thuật | Nguồn |
|---|---|---|
| TCP server/client | `socket`, `setsockopt(SO_REUSEADDR)`, `bind`, `listen`, `accept`, `connect`, `send`, `recv`, `close`, `htons`, `inet_addr`, `inet_ntop` | Chương 2.3; `2-Chap2/tcp_server.c`, `tcp_client.c` |
| Nhiều client, luồng nền, luồng nhận ở client | `pthread_create`, `pthread_detach`, `pthread_self`, `pthread_mutex_lock/unlock` | Chương 3.4; `3-Chap3/L4-MultiThreading/pthread_server.c`, `pthread_client.c`, `pthread_chatroom.c` (danh sách client online + gửi cho client khác) |
| Giao thức ứng dụng | Lệnh dạng text, mã phản hồi số, tin server chủ động gửi, làm việc theo phiên | Chương 4.3 (giao thức chat) |
| IPN/Return URL | Phân tích HTTP request, trả HTTP response | Chương 4.2.1; `4-Chap4/http_server.c`, `spikes/ipn_ping` |
| SMTP gửi vé, HTTPS tới VNPAY | `getaddrinfo`, `SSL_CTX_new`, `SSL_new`, `SSL_set_fd`, `SSL_connect`, `SSL_write`, `SSL_read`, `SSL_shutdown` | Chương 2.2, 5.1, 4.2 (giao thức text kiểu POP3/SMTP) |
| Tìm server trong LAN (nâng cao; đã bỏ, xem ADR-012) | UDP `sendto`/`recvfrom`; thêm `SO_BROADCAST` | Chương 2.4; `2-Chap2/udp_sender.c`, `udp_receiver.c`. `SO_BROADCAST` thuộc buổi 12 trong đề cương, chưa có trong lecture note hiện tại — nếu nhóm muốn bám sát tài liệu đã phát thì bỏ #30. |

Ngoài phần mạng: SQLite cho dữ liệu, OpenSSL `HMAC`/`RAND_bytes`/`PKCS5_PBKDF2_HMAC` cho chữ ký VNPAY và băm mật khẩu, GTK 3 cho giao diện.

**Lỗi trong code mẫu phải tránh khi tái sử dụng:** truyền `&client_socket` (biến cục bộ đang thay đổi) vào `pthread_create`; trong `pthread_chatroom.c`, chỉ chép phần tử đầu danh sách rồi duyệt tiếp ngoài khóa, `free` sai con trỏ, và `send()` từ nhiều luồng vào cùng socket không có khóa; coi một lần `recv()` là trọn một bản tin; bỏ qua giá trị trả về của `send()`, `bind()`, `accept()`, `pthread_create()`.

## 4. Giao thức và dữ liệu (chốt ở commit 4, ngày 10/12)

- **Bản tin:** text UTF-8, mỗi bản tin một dòng kết thúc `\n` (tối đa 4096 byte), trường ngăn bằng `|`, ký tự đặc biệt thoát theo percent-encoding. Ví dụ `SEARCH|<request id>|HAN|SGN|2026-12-20|2026-12-25|2|ECONOMY||` (hai trường cuối là cách sắp xếp và hãng, để rỗng). Phản hồi `RES|<request id>|<mã>|...` theo kiểu chương 4.3: 1xx thành công, 2xx lỗi nghiệp vụ, **3xx lỗi cú pháp/phiên/quyền** (bổ sung), 9xx lỗi hệ thống. Đặc tả đầy đủ: [protocol.md](protocol.md).
- **Tin server chủ động gửi** bắt đầu bằng `PUSH|`: `PUSH|ORDER|…`, `PUSH|TICKET|…`, `PUSH|FLIGHT|…`. Client phân biệt tin đẩy với phản hồi nhờ tiền tố (`PUSH` hoặc `RES`/`ROW`) và `request id`.
- **Trạng thái đơn:** `HOLD` → `PENDING_PAYMENT` → `VERIFYING` → `PAID` / `FAILED` / `EXPIRED`. **Vé:** `ISSUED`, `CANCEL_REQUESTED`, `REFUNDING`, `REFUNDED`, `REFUND_REJECTED`, `EXCHANGED`.
- **Giữ ghế:** 15 phút, bằng thời hạn link VNPAY. Hết hạn thì đơn sang `VERIFYING` và vẫn giữ ghế cho đến khi `querydr` trả lời rõ; không nhả ghế khi chưa chắc chắn.
- **Quy tắc hủy/đổi (chốt cùng commit 4, theo phí cố định như Vietnam Airlines và Vietjet):**

  | | Phổ thông | Thương gia |
  |---|---|---|
  | Hủy | Trước giờ bay ≥ 24 giờ, phí 500.000 đ/vé | Trước giờ bay ≥ 3 giờ, phí 300.000 đ/vé |
  | Đổi | Trước giờ bay ≥ 3 giờ, phí 350.000 đ/vé + chênh lệch | Trước giờ bay ≥ 3 giờ, miễn phí, chỉ trả chênh lệch |

  Số tiền hoàn = giá vé − phí, không âm. Đổi sang chuyến cùng tuyến, hạng bằng hoặc cao hơn; tiền phải trả > 0 thì tạo đơn `CHANGE` và thanh toán lại qua VNPAY; giá mới thấp hơn thì không hoàn chênh lệch. Dưới 3 giờ hoặc sau giờ bay: không hủy, không đổi.
- **Hãng hủy chuyến, đổi lịch hoặc trễ ≥ 3 giờ sau khi khách đặt vé:** hành khách được hoàn 100% hoặc đổi miễn phí sang chuyến cùng tuyến, cùng hạng.
- **IPN đến sau khi đơn đã EXPIRED:** vẫn ghi nhận tiền, đưa đơn vào yêu cầu hoàn tiền, không cấp vé.
- **Chi tiết:** giao thức ở [protocol.md](protocol.md); quy ước lỗi, bộ nhớ, chuỗi trong C ở [c-conventions.md](c-conventions.md); các quyết định kỹ thuật khác (build, kiểm thử, Git, email...) ở [decisions.md](decisions.md); dữ liệu mẫu ở [sample-data.md](sample-data.md); cấu trúc module và quy tắc phụ thuộc ở [architecture.md](architecture.md); quy tắc đầy đủ ở [business-rules.md](business-rules.md); lược đồ CSDL ở [database.md](database.md) và `db/schema.sql`; sơ đồ module ở `docs/diagrams/components.drawio`.

## 5. Phân công

| | Thành viên A — server | Thành viên B — client và dữ liệu | Cùng làm |
|---|---|---|---|
| Tuần 1 | Server đa luồng, framing, log, xác thực, HTTP IPN, giữ ghế, đơn | Client dòng lệnh, dữ liệu mẫu, tìm kiếm, so sánh, khung GTK | Chốt giao thức (10/12); kiểm thử cuối tuần |
| Tuần 2 | Luồng nền, VNPAY (URL, IPN, querydr), thông báo, hủy/hoàn tiền, đổi vé | Vé điện tử + email, xem/in vé, màn hình GTK, UDP discovery (đã bỏ, ADR-012) | Kiểm thử tổng thể, tài liệu demo |

Đây là cách chia ban đầu, không khóa quyền sửa file. Mọi thay đổi giao thức hoặc lược đồ CSDL phải được người còn lại xem qua trước khi merge.

## 6. Lịch 2 tuần và các commit dự kiến

Mỗi commit có một mục đích rõ ràng, build được và có cách kiểm tra. Có thể chia hoặc gộp khi cần; merge commit và thay đổi định dạng đơn thuần không tính.

### Đã xong

| # | Commit | Kết quả |
|---|---|---|
| 1 ✓ | docs(env): add Ubuntu development setup guide | Cách mở WSL và kiểm tra môi trường. |
| 2 ✓ | docs(vnpay): document sandbox setup requirements | Checklist sandbox, cấu hình mẫu, không lộ secret. |
| 3 ✓ | spike(vnpay): verify public HTTPS callback route | GET từ Internet qua ngrok đến được chương trình C (30/11). |

### Tuần 1 (10/12 – 16/12) — nền mạng, tài khoản, tìm kiếm, giữ chỗ (15 commit)

| # | Ngày | Người | Commit dự kiến | Kết quả cần thấy |
|---|---|---|---|---|
| 4 | 10/12 | A+B | docs(design): define protocol v1, states and concurrency model | Tài liệu bản tin, mã phản hồi, tin PUSH, trạng thái, quy tắc hủy/đổi (mục 4). |
| 5 | 10/12 | A | feat(server): serve each client on its own thread | Nhiều client kết nối; struct kết nối cấp riêng cho từng luồng; luồng tự dọn khi client ngắt. |
| 6 | 10–11/12 | B | feat(client): receive server messages on a separate thread | Luồng chính nhận lệnh gõ, luồng nhận in tin server đẩy về bất cứ lúc nào. |
| 7 | 11/12 | A | feat(protocol): frame messages and handle partial I/O | Bản tin đúng khi TCP chia/gộp; bản tin quá dài bị từ chối. |
| 8 | 11/12 | A | feat(log): record sent and received messages | Log có thời gian, fd/địa chỉ client, chiều gửi/nhận; che mật khẩu và token. |
| 9 | 11–12/12 | B | feat(data): add schema, sample flights and seat maps | ≥ 3 hãng, nhiều mức giá/thời lượng, sơ đồ ghế theo hạng. |
| 10 | 12–13/12 | A | feat(auth): register and sign in with hashed passwords | Đăng ký trùng bị từ chối; mật khẩu lưu dạng PBKDF2 có salt. |
| 11 | 13/12 | A | feat(auth): manage sessions, online users and admin role | Đăng xuất; lệnh cần quyền bị chặn; tài khoản admin riêng; bảng online có `online_mutex` và `conn_send()` có `send_mutex`. |
| 12 | 12–13/12 | B | feat(flights): search by trip criteria | Lọc điểm đi/đến, ngày đi/về, số khách, hạng ghế. |
| 13 | 13–14/12 | B | feat(flights): compare fares and durations | Bảng so sánh các hãng, sắp xếp theo giá hoặc thời gian bay. |
| 14 | 14/12 | A | feat(http): serve IPN and return routes on a listener thread | Luồng accept HTTP riêng, mỗi request một luồng ngắn; nhận request qua ngrok. |
| 15 | 14–15/12 | A | feat(booking): hold selected seats with expiry | Chọn ghế cụ thể; giữ ghế trong `booking_mutex` + `BEGIN IMMEDIATE`; nhiều client tranh cùng ghế chỉ một người được. |
| 16 | 15/12 | A | feat(booking): collect passengers and create pending orders | Thông tin từng hành khách; đơn một chiều/khứ hồi có số tiền, hạn, mã tham chiếu duy nhất. |
| 17 | 14–15/12 | B | feat(ui): add GTK shell and account screens | Cửa sổ GTK đăng ký/đăng nhập qua `client_core`, nhận tin PUSH. |
| 18 | 16/12 | A+B | test(integration): cover week-one flows with multiple clients | Kịch bản từ đăng ký → tìm → so sánh → giữ ghế với ≥ 2 client; script nhiều client tranh cùng ghế; ngắt kết nối giữa chừng; build thêm `-fsanitize=thread` để bắt race. |

**Mốc 16/12:** demo bằng client dòng lệnh từ đăng ký đến tạo đơn chờ thanh toán; GTK đăng nhập được. Đã có merchant sandbox, hoặc đã báo rõ thanh toán đang bị chặn.

### Tuần 2 (17/12 – 23/12) — thanh toán, vé, quản lý vé, thông báo, giao diện (14 commit)

| # | Ngày | Người | Commit dự kiến | Kết quả cần thấy |
|---|---|---|---|---|
| 19 | 17/12 | A | feat(server): run periodic background jobs | Luồng nền mỗi giây nhả ghế/đơn hết hạn và đẩy `PUSH|ORDER`; khung để querydr và gửi lại email lỗi dùng ở #22, #23. |
| 20 | 17/12 | A | feat(vnpay): generate signed payment URLs | URL HMAC-SHA512 đúng cấu hình sandbox; client mở được trang VNPAY. |
| 21 | 18/12 | A | feat(vnpay): verify and apply IPN idempotently | Kiểm tra chữ ký, merchant, mã đơn, số tiền; IPN lặp không cấp vé lần hai; trả `RspCode` đúng. |
| 22 | 18–19/12 | B | feat(ticket): issue e-tickets by message and email | Chỉ đơn PAID có mã vé; client nhận `PUSH|TICKET`; email qua SMTP/TLS, lỗi thì thử lại. |
| 23 | 19/12 | A | feat(vnpay): reconcile pending orders with querydr | Đơn VERIFYING được đối soát qua HTTPS; mất IPN không làm đơn bị đánh dấu thất bại. |
| 24 | 19/12 | B | feat(ticket): list, inspect and export printable tickets | Chỉ chủ tài khoản xem được vé; xuất file HTML in được, có mã vé và thông tin chuyến. |
| 25 | 19–20/12 | A | feat(notification): publish flight changes and push to holders | Người điều hành bay đổi lịch/trễ/hủy chuyến; người có vé nhận ngay nếu online, nhận lại khi đăng nhập nếu offline. |
| 26 | 19–20/12 | B | feat(ui): add search, comparison, seat and booking screens | Tìm, so sánh, chọn ghế trên sơ đồ, nhập hành khách, mở VNPAY. |
| 27 | 20–21/12 | A | feat(ticket): cancel by rules and track refunds | Hủy đúng quy tắc; gửi refund sandbox; trạng thái đang xử lý/đã hoàn/bị từ chối. |
| 28 | 21/12 | A | feat(ticket): exchange tickets with fare difference | Báo giá đổi; giá cao hơn thì thanh toán chênh lệch qua VNPAY; cập nhật ghế/vé. |
| 29 | 21/12 | B | feat(ui): show order states, tickets and notifications | PENDING/VERIFYING/PAID rõ ràng; xem/hủy/đổi/in vé; hộp thông báo. |
| 30 | 21/12 | B | feat(discovery): locate server by UDP broadcast | Client tự tìm địa chỉ server trong LAN, không cần nhập IP. **Đã bỏ**, xem ADR-012. |
| 31 | 22/12 | A+B | test(integration): verify full business and payment edge cases | Đặt, trả tiền, IPN lặp/muộn, querydr, hủy, đổi, hoàn tiền, thông báo, nhiều client. |
| 32 | 23/12 | A+B | docs(demo): prepare run guide and demonstration script | Hướng dẫn build/chạy, dữ liệu demo, sơ đồ kiến trúc, kịch bản trình bày. |

**Mốc 23/12:** demo đầy đủ đăng ký → tìm/so sánh → chọn ghế, đặt → VNPAY → vé qua tin nhắn/email → xem/hủy/đổi/in → thông báo chuyến bay, trên GTK.

### Thứ tự cắt giảm nếu trễ

1. Bỏ UDP discovery (#30); client nhập IP server. (Đã bỏ, xem ADR-012.)
2. Đổi vé chỉ cho phép chuyến cùng giá hoặc rẻ hơn (bỏ thanh toán chênh lệch ở #28).
3. Nếu merchant chưa được cấp quyền refund trên sandbox: dừng ở trạng thái “đã gửi yêu cầu hoàn tiền” và ghi rõ trong demo, không giả kết quả.

Không cắt: framing, log, IPN idempotent, querydr, tin PUSH, giao diện cho các luồng chính.

## 7. Tiêu chí hoàn thành theo yêu cầu đề tài

| Yêu cầu (điểm) | Commit | Cách chứng minh trong demo |
|---|---|---|
| Kết nối socket (2) | 5, 6, 7 | Nhiều client CLI và GTK dùng cùng một server; tin đẩy hai chiều. |
| Ghi log server (1) | 8 | File log có mọi bản tin gửi/nhận, thời gian, client; không có mật khẩu. |
| Đăng ký, đăng nhập (2) | 10, 11 | Tạo tài khoản, đăng nhập đúng/sai, chặn lệnh khi chưa đăng nhập. |
| Tìm kiếm (2) | 9, 12 | Lọc đủ sáu tiêu chí, một chiều và khứ hồi. |
| So sánh (2) | 13 | ≥ 3 hãng, sắp theo giá và thời gian bay. |
| Đặt vé và thanh toán (3) | 15, 16, 20, 21, 23 | Giữ ghế có hạn; VNPAY Sandbox xác nhận qua IPN/querydr trước khi cấp vé. |
| Mã vé điện tử (2) | 22 | Mã vé duy nhất, gửi qua tin nhắn trong ứng dụng và email. |
| Quản lý vé (3) | 24, 27, 28 | Xem chi tiết, hủy, đổi, in; trạng thái hoàn tiền rõ ràng. |
| Thông báo chuyến bay (3) | 25 | Người điều hành bay đổi lịch/trễ/hủy; người có vé nhận ngay hoặc sau khi đăng nhập. |
| Giao diện (3) | 17, 26, 29 | Mọi luồng chính làm được trên GTK, không phải gõ lệnh. |
| Tính năng nâng cao (5) | 15, 19, 21/23 | Chọn ghế theo sơ đồ; server đa luồng có quy tắc khóa rõ ràng, kiểm chứng bằng ThreadSanitizer; SMTP và HTTPS tự cài trên socket + OpenSSL; IPN idempotent và đối soát. |

## 8. Cách làm việc và kiểm thử

- Mỗi người làm trên nhánh riêng, tích hợp hằng ngày. Commit theo Conventional Commits (`feat`, `fix`, `test`, `docs`, `chore`). Không đưa secret, CSDL thật, log chứa mật khẩu hay tài liệu có bản quyền (`IT4062/0-Docs`) vào Git.
- Trước khi merge: build sạch trong Ubuntu/WSL với `-Wall -Wextra -Werror`, chạy thử chức năng mới, kiểm tra client cũ vẫn giao tiếp được với server mới.
- Cuối mỗi tuần: chạy kịch bản mốc tuần, ghi lỗi còn mở. Một chức năng chỉ tính xong khi chạy được từ client qua socket tới server, dữ liệu được lưu đúng và có trường hợp lỗi cơ bản.
- Thanh toán: thử thành công, thất bại rõ ràng, IPN lặp, IPN muộn (sau khi đơn hết hạn), mất kết nối, querydr. Không phát hành vé hay giải phóng ghế chỉ vì trình duyệt đóng hoặc Return URL không về.

## 9. Rủi ro và điểm quyết định

| Hạn | Việc cần chốt | Nếu chưa đạt |
|---|---|---|
| 10/12 | Giao thức v1, trạng thái, quy tắc hủy/đổi (commit 4) | Không làm song song phần phụ thuộc giao thức cho đến khi chốt. |
| 11/12 | Merchant sandbox; ngrok static domain cho IPN/Return URL | Tiếp tục mọi phần khác; báo giảng viên/nhóm là thanh toán chưa kiểm thử được, không thay bằng kết quả giả. |
| 14/12 | GTK 3 chạy được trên máy demo (WSLg hoặc Ubuntu thật) | Chuyển máy demo sang Ubuntu cài sẵn; không đổi công nghệ giao diện. |
| 17/12 | Tài khoản SMTP test (app password) | Vé vẫn gửi qua tin nhắn trong ứng dụng; email thử lại sau, không mất mã vé. |
| 19/12 | Thanh toán sandbox chạy trọn luồng | Dồn cả hai người vào thanh toán; áp dụng thứ tự cắt giảm ở mục 6. |
