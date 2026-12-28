# Nhật ký quyết định kỹ thuật

Ghi lại các quyết định đã chốt trước khi code, theo dạng **ADR** (Architecture Decision Record, cách ghi quyết định kiến trúc do Michael Nygard đề xuất năm 2011). Mỗi quyết định có ba phần: **Bối cảnh** (vì sao phải quyết), **Quyết định**, **Hệ quả** (được gì, mất gì). Muốn đổi một quyết định thì thêm ADR mới ghi "thay thế ADR-xxx", không sửa ADR cũ, để giữ lịch sử lý do.

Các quyết định lớn đã có tài liệu riêng: kiến trúc ([architecture.md](architecture.md)), giao thức ([protocol.md](protocol.md)), quy ước C ([c-conventions.md](c-conventions.md)), quy tắc nghiệp vụ ([business-rules.md](business-rules.md)), dữ liệu mẫu ([sample-data.md](sample-data.md)).

Trạng thái mọi ADR dưới đây: **Đề xuất, ngày 10/12/2026**. Chuyển thành **Đã chốt** khi cả hai thành viên đồng ý.

---

## ADR-001. Build bằng GNU Make

**Bối cảnh.** Hai người cần build giống nhau từ commit đầu tiên; dự án có server, hai client và phần dùng chung.

**Quyết định.**
- Một `Makefile` ở thư mục gốc, dùng `pkg-config` để lấy cờ của `sqlite3`, `openssl` (libssl, libcrypto) và `gtk+-3.0`.
- Chuẩn `-std=gnu11`. Cờ mặc định: `-Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wconversion -g -O0`.
- Các lệnh:

| Lệnh | Việc |
|---|---|
| `make` | Build `build/server`, `build/client_cli`, `build/client_gtk` |
| `make debug` | Build lại với AddressSanitizer và UndefinedBehaviorSanitizer |
| `make tsan` | Build lại với ThreadSanitizer (không dùng chung được với AddressSanitizer) |
| `make test` | Chạy kiểm thử (ADR-008) |
| `make db` | Tạo lại database và dữ liệu mẫu (ADR-007) |
| `make clean` | Xóa `build/` |

**Hệ quả.** Không cần học CMake; Make đủ cho dự án vài chục file. File sinh ra nằm trong `build/` (đã có trong `.gitignore`).

## ADR-002. Thư mục `common/` dùng chung cho server và client

**Bối cảnh.** Mã hóa và giải mã bản tin (thoát ký tự, tách trường, ghép dòng), mã lỗi `status_t`, kích thước buffer phải **giống hệt nhau** ở hai phía. Viết hai lần thì sớm muộn sẽ lệch.

**Quyết định.** Thêm thư mục `common/` cạnh `server/` và `client/`:

```
common/
  status.h/.c    status_t và status_text() (c-conventions mục 1)
  size_limits.h  kích thước buffer (c-conventions mục 3.3)
  str.h/.c       chép chuỗi an toàn, đổi chuỗi sang số
  codec.h/.c     thoát ký tự, tách trường, ghép dòng theo protocol.md
  framer.h/.c    bộ đệm ghép bản tin từ dòng byte TCP
```

`common/` chỉ phụ thuộc thư viện chuẩn C, không phụ thuộc `server/` hay `client/`.

**Hệ quả.** `core/net` của server và `client_core` dùng chung `framer` và `codec`. Kiểm thử một lần cho cả hai phía. Bổ sung vào architecture.md.

## ADR-003. Hai điểm mở rộng giao thức so với plan

**Bối cảnh.** Plan ghi ba nhóm mã (1xx, 2xx, 9xx) và nhắc "token" trong phần log.

**Quyết định.**
1. Thêm **nhóm 3xx** cho lỗi cú pháp, phiên và quyền, để tách lỗi do client viết sai khỏi lỗi do người dùng vi phạm quy tắc.
2. **Phiên gắn với kết nối TCP**; token chỉ dùng cho lệnh `RESUME` khi kết nối lại, không gửi trong mọi lệnh.

**Hệ quả.** Chi tiết ở protocol.md mục 5 và 6. Client hiển thị thông báo lỗi khác nhau cho 2xx (cho người dùng đọc) và 3xx (lỗi lập trình, cần sửa code).

## ADR-004. Đồng hồ và cấu hình cho demo

**Bối cảnh.** Nhiều quy tắc phụ thuộc thời gian: giữ ghế 15 phút, hủy trước 24 giờ, đổi trước 3 giờ, hết hạn token 24 giờ. Chờ 15 phút trong buổi demo là không thực tế; kiểm thử quy tắc 24 giờ cũng không thể đợi thật.

**Quyết định.**
- Nghiệp vụ dùng giờ hệ thống `time(NULL)` (c-conventions N3). Không có cấu hình lệch giờ: khi demo quy tắc hủy/đổi vé gần giờ bay, sửa `flights.depart_at` trong database.
- Thời gian giữ ghế lấy từ `HOLD_SECONDS` (mặc định 900). Demo đặt 120. `core/config.c` đọc bằng `getenv`, không có bộ đọc file `.env`: `make run` nạp `.env` vào môi trường rồi chạy server. Giá trị sai (không phải số nguyên từ 1 đến 86400) thì dùng mặc định.
- Lệnh `HELLO` gửi số giây này cho client (`protocol.md` mục 7.1), nên client luôn biết đúng hạn giữ ghế của server đang chạy.

**Hệ quả.** Demo và kiểm thử được mọi quy tắc theo giờ. Link VNPAY dùng cùng `HOLD_SECONDS` cho hạn link (`vnp_ExpireDate`), nên giữ ghế và hạn thanh toán luôn khớp.

## ADR-005. Xử lý kết nối

**Bối cảnh.** Lỗi điển hình của server socket: ghi vào socket đã đóng làm chết cả tiến trình, quá nhiều client làm cạn luồng, tắt server giữa chừng làm hỏng dữ liệu.

**Quyết định.**

| Vấn đề | Quyết định | Lý do |
|---|---|---|
| `SIGPIPE` khi `send` vào socket client đã đóng | `signal(SIGPIPE, SIG_IGN)` một lần trong `main`; `send` trả `-1` và luồng đóng kết nối đó | Mặc định của Linux là giết cả tiến trình |
| Số client tối đa | `MAX_CLIENTS` = 2000 (hằng số trong `common/size_limits.h`). Client thứ 2001 nhận `RES\|0\|903\|...` rồi bị đóng | Mỗi client một luồng; giới hạn để không cạn tài nguyên |
| Client im lặng lâu | **Không** tự ngắt ở phiên bản 1. `recv` trả 0 hoặc -1 khi client đóng hay rớt mạng là đủ để dọn | Ngắt theo thời gian cần thêm tùy chọn socket hoặc luồng giám sát ngoài các kỹ thuật đã học; ghi lại là giới hạn |
| Phát hiện server còn sống | Client có thể gửi `PING` | Đơn giản, nằm trong giao thức |
| Tắt server | `Ctrl+C` kết thúc tiến trình. Không cần dọn dẹp phức tạp vì SQLite dùng chế độ WAL và mọi thay đổi nằm trong transaction | Dữ liệu không hỏng; đơn đang dở được luồng nền xử lý khi chạy lại |
| Client mất kết nối | `client_core` thử kết nối lại tối đa 3 lần, cách nhau 2 giây, rồi `RESUME` bằng token (hàm `cc_reconnect`; client GTK tự gọi, client dòng lệnh dùng lệnh `resume`). Hết 3 lần thì GTK hiện nút "Thử lại". Bị đẩy ra vì đăng nhập ở nơi khác thì không tự nối lại | Không bắt người dùng đăng nhập lại |

**Hệ quả.** Server không chết vì một client. Giới hạn về client im lặng được ghi rõ để trả lời khi bảo vệ.

## ADR-006. Quyền quản trị

**Bối cảnh.** Yêu cầu "thông báo thay đổi lịch, trễ, hủy chuyến" (3 điểm) cần ai đó tạo ra sự kiện.

**Quyết định.**
- Cột `users.is_admin`. Tài khoản quản trị là tài khoản đăng ký bình thường, sau đó được đặt `is_admin = 1` trực tiếp trong database (lệnh ở README); không có lệnh nào trong giao thức để tự nâng quyền.
- Điều hành bay dùng **cùng giao thức và cùng client** (lệnh `SET_FLIGHT_STATUS`); client chỉ hiện mục "Điều hành bay" khi `LOGIN` trả `is admin = 1`. Server vẫn tự kiểm tra quyền (mã `306`), không tin client.
- Module tên `flight_operations` (điều hành bay), lệnh tên `SET_FLIGHT_STATUS`, không dùng chữ `admin`: chức năng này chỉ hoãn, đổi lịch, hủy chuyến, không quản trị hệ thống. `is_admin` chỉ là cờ phân quyền.

**Hệ quả.** Không phải viết thêm chương trình điều hành riêng. Demo: một cửa sổ đăng nhập quản trị đổi lịch chuyến, cửa sổ khác của hành khách nhận `PUSH|FLIGHT` ngay.

## ADR-007. Quản lý lược đồ database

**Bối cảnh.** Hai người cùng sửa `db/schema.sql`; dữ liệu chỉ là dữ liệu mẫu, sinh lại được.

**Quyết định.**
- **Không viết migration.** Đổi lược đồ = sửa `db/schema.sql` + chạy `make db` tạo lại từ đầu. Server không kiểm tra phiên bản lược đồ, nên sau khi lấy code có đổi lược đồ phải tự chạy `make db`.
- Đổi lược đồ phải được người kia xem trước khi merge (quy định của plan).
- Mỗi connection bật `PRAGMA foreign_keys = ON`; file database bật `PRAGMA journal_mode = WAL` một lần lúc tạo.

**Hệ quả.** Đơn giản, đủ cho 2 tuần. Mất dữ liệu đặt vé thử mỗi lần đổi lược đồ, chấp nhận được.

## ADR-008. Chiến lược kiểm thử

**Bối cảnh.** Lỗi khó nhất của đồ án là lỗi giữa nhiều client và nhiều luồng; kiểm tra bằng tay không phát hiện được.

**Quyết định.** Ba mức:

| Mức | Kiểm gì | Công cụ |
|---|---|---|
| Hàm thuần | `codec` (thoát ký tự, tách trường), `framer` (dòng bị chia/gộp), tính phí hủy/đổi, kiểm tra dữ liệu đầu vào | Chương trình C nhỏ dùng `assert`, không cần khung kiểm thử; chạy bằng `make test` |
| Giao thức | Gửi từng dòng, so phản hồi với protocol.md; chạy lại ví dụ ở mục 10 của protocol.md | Script Python dùng `socket` (chỉ là công cụ kiểm thử, không phải code nộp) |
| Đồng thời | 2–10 client cùng giữ một ghế: chỉ một người thành công; client rớt giữa chừng; tin đẩy không chen vào giữa phản hồi nhiều dòng | Script Python mở nhiều kết nối; server build bằng `make tsan` |

Kiểm thử thanh toán: test đơn vị và `tests/integration.sh` tự ký IPN bằng khóa thử, máy chủ `querydr`/hoàn tiền giả nằm trong `tests/mock_server.h`. Không test nào gọi VNPAY thật; luồng với sandbox thử bằng tay theo [vnpay-readiness.md](vnpay-readiness.md).

**Hệ quả.** Commit 18 của plan có công cụ cụ thể. Script kiểm thử giao thức cũng là tài liệu sống cho protocol.md.

## ADR-009. Quy trình Git

**Bối cảnh.** Đã có nhánh `develop`; plan dùng Conventional Commits.

**Quyết định.**
- `main`: chỉ cập nhật ở các mốc (16/12, 23/12) bằng merge từ `develop`. Đây là bản nộp.
- `develop`: nhánh tích hợp hằng ngày.
- Nhánh làm việc tách từ `develop`, đặt tên `<loại>/<mô tả ngắn>` (`feat/booking-hold`, `docs/protocol-v1`), merge vào `develop` bằng pull request. Người còn lại xem trước khi merge.
- Không commit thẳng vào `main` hay `develop`.
- Pull request phải: build không cảnh báo, `make test` chạy qua.

**Hệ quả.** Lịch sử rõ ràng cho giảng viên xem. Mất thêm vài phút mỗi lần merge; đổi lại tránh được việc một người làm hỏng code của người kia.

## ADR-010. In vé và vé điện tử

**Bối cảnh.** Đề yêu cầu "in vé" và "nhận mã vé qua email hoặc tin nhắn" nhưng không nói định dạng.

**Quyết định.**
- **In vé:** client dòng lệnh ghi file văn bản `ticket_<số vé>.txt`; client GTK dùng `GtkPrintOperation`, cho in ra máy in hoặc lưu thành PDF qua hộp thoại in có sẵn. Không cần thư viện PDF.
- **Email:** văn bản thuần (không HTML, không file đính kèm), gồm mã đặt chỗ, số vé, hành khách, chuyến, ghế, giờ bay.
- **Tin nhắn:** hiểu là thông báo trong ứng dụng (`PUSH|TICKET` và hộp thư `notifications`). Không gửi SMS thật.

**Hệ quả.** Dùng chức năng sẵn có của GTK; email đơn giản nên ít lỗi định dạng.

## ADR-011. Máy chủ gửi email

**Bối cảnh.** Cần một máy chủ SMTP để gửi vé điện tử; plan dùng OpenSSL cho SMTP.

**Quyết định.**
- Dùng **Gmail SMTP**, `smtp.gmail.com` cổng **465 (TLS ngay từ đầu)**, đăng nhập bằng **mật khẩu ứng dụng** (App Password, cần bật xác minh 2 bước cho tài khoản Gmail dùng riêng cho đồ án).
- Chọn cổng 465 thay vì 587 (STARTTLS) vì 465 chỉ cần `connect` rồi `SSL_connect` ngay, giống hệt cách gọi HTTPS tới VNPAY; 587 phải nói chuyện văn bản trước rồi mới nâng cấp lên TLS.
- Phương án dự phòng: một dịch vụ hộp thư thử nghiệm SMTP (ví dụ Mailtrap) nếu Gmail chặn.
- Thông tin đăng nhập nằm trong `.env`, không vào Git.

**Hệ quả.** Một đường TLS (`core/tls_conn.c`) dùng chung cho cả SMTP và VNPAY. Phụ thuộc Gmail; nếu bị chặn khi demo thì hàng đợi `email_outbox` vẫn giữ email để gửi lại.

## ADR-012. Tìm server trong LAN bằng UDP (đã bỏ)

**Bối cảnh.** Plan có commit #30 (tìm server bằng UDP broadcast) là tính năng nâng cao; `SO_BROADCAST` chưa có trong lecture note hiện tại.

**Quyết định.** Để **cuối cùng**, chỉ làm khi mọi yêu cầu chấm điểm chính đã xong và đã kiểm thử. Client luôn cho nhập địa chỉ server bằng tay.

**Hệ quả.** Không rủi ro cho phần chính. Nếu bỏ, không mất điểm của các mục bắt buộc.

**Cập nhật 27/12/2026: đã làm, rồi bỏ khỏi mã nguồn.** Client kết nối TCP thẳng tới địa chỉ server đặt sẵn, hoặc địa chỉ người dùng nhập. Các máy nối với nhau qua Tailscale, nơi tin broadcast không đi qua, nên tìm server bằng UDP không còn tác dụng. Đổi lại, khi server chuyển sang máy khác thì phải nhập địa chỉ mới hoặc sửa địa chỉ mặc định trong hai client.

## ADR-013. Dữ liệu mẫu

**Quyết định.** Sân bay và đường bay thật, lấy một lần từ OurAirports và Wikipedia rồi lưu trong `data/*.csv`; `db/seed.sql` sinh từ các file đó. Lịch bay tự đặt, sinh theo ngày tương đối (60 ngày kể từ ngày mai so với lúc chạy `make db`); giá sinh theo công thức, chặn trên bằng giá trần của Thông tư 44/2024/TT-BGTVT. Chi tiết và lý do ở [sample-data.md](sample-data.md).

## ADR-014. Đối tượng yêu cầu `request_t` truyền cho handler

**Bối cảnh.** Phản hồi `RES|<id>|<code>|...` không mang tên lệnh, nhưng log phải che trường nhạy cảm theo lệnh (protocol.md mục 11): token ở `LOGIN`, link ở `PAY`, số giấy tờ ở `TICKET_DETAIL`. Cần cách để chỗ gửi phản hồi và chỗ ghi log biết phản hồi này thuộc lệnh nào.

**Các phương án.**
1. Lưu "tên lệnh đang xử lý" trong `client_t`. Gọn, nhưng là trạng thái ngầm: chỉ đúng khi mọi phản hồi gửi đồng bộ trong lúc xử lý đúng dòng đó, và quên cập nhật thì sai âm thầm.
2. Cho `RES` mang tên lệnh. Phải sửa giao thức, mọi ví dụ, bảng chỉ số trường, `codec` và client, chỉ để phục vụ log.
3. Bảng "request id → tên lệnh". Cần khi một kết nối xử lý song song nhiều yêu cầu; hiện không có.
4. **Gom thành `request_t` truyền tường minh.**

**Quyết định.** Phương án 4: `typedef struct { const char *id; const char *command; } request_t;`. `dispatch_command` tạo `request_t` từ `fields[1]` và `fields[0]`, mọi handler và `send_response(client, request, ...)` nhận nó. Lỗi xảy ra trước khi đọc được request id dùng `{ "0", <tên lệnh nếu có> }`. `client_t` không còn trường `command`.

**Hệ quả.**
- Không có trạng thái ngầm; quên truyền `request` là lỗi biên dịch, không phải lỗi lộ dữ liệu trong log.
- Giao thức không đổi. Chữ ký handler đổi một lần, rẻ vì mới có `HELLO`, `PING`, `QUIT`.
- Thêm thông tin về yêu cầu (thời điểm nhận, người dùng) chỉ cần thêm vào `request_t`.
- Con trỏ trong `request_t` trỏ vào dòng đang xử lý nên chỉ sống đến khi handler trả về. Việc gửi phản hồi từ luồng khác phải chép ra trước.

## ADR-015. Bỏ VNPAY, thanh toán mô phỏng

> **Không còn hiệu lực** từ 25/12/2026, thay bằng ADR-017.

**Bối cảnh.** Kế hoạch ban đầu dùng VNPAY Sandbox: link thanh toán, IPN, Return URL, `querydr` và API hoàn tiền. Ngày 24/12/2026 quyết định không làm thanh toán VNPAY nữa. Vé vẫn chỉ được cấp khi đơn `PAID`, nên cần cách khác để chốt đơn.

**Quyết định.** Giữ lệnh `PAY` và bước giữ ghế có hạn; `PAY` chuyển đơn `HOLD` thành `PAID` và cấp vé trong một transaction, không gọi dịch vụ ngoài. Hủy vé ghi khoản hoàn ngay. Client ghi rõ "mô phỏng".

**Hệ quả.**
- Bỏ trạng thái đơn `PENDING_PAYMENT`, `VERIFYING`, `FAILED` và trạng thái vé `CANCEL_REQUESTED`, `REFUNDING`, `REFUND_REJECTED`.
- Bỏ cổng HTTP của server, máy khách HTTPS và mọi biến `VNPAY_*`, `HTTP_PORT`. Không cần địa chỉ công khai.
- Database tạo bằng lược đồ cũ phải tạo lại bằng `make db`.
- Không có tiền thật được chuyển: phải nói rõ điều này khi demo.

## ADR-016. Tách ba tầng thành file riêng

**Bối cảnh.** Ba tầng handler, nghiệp vụ và repo ban đầu chỉ là quy ước: mọi handler nằm chung trong `core/dispatch.c`, còn file nghiệp vụ tự gọi SQLite. `core` vì thế phải `#include` các module, và đoạn mã transaction bị lặp ở năm file.

**Quyết định.** Mỗi module có `<tên>_handler.c`, `<tên>.c` và `<tên>_repo.c`. Chỉ `*_repo.c` và `core/db.c` gọi hàm `sqlite3_*`. `dispatch.c` chuyển ra `server/`, phần gửi phản hồi dùng chung nằm ở `server/response.c`. Chi tiết: [architecture.md](architecture.md) mục 1.

**Hệ quả.**
- Giao thức, lược đồ database và hành vi không đổi.
- Dòng `refunds` do `booking` tạo khi hủy vé, vì `booking` không được gọi ngược lên `payment`. Từ ADR-017, `payment` cũng ghi bảng này: tạo khoản hoàn khi tiền đến muộn và cập nhật kết quả gửi VNPAY.
- Tầng nghiệp vụ vẫn truyền `sqlite3 *db` để nhiều module ghi chung một transaction.

## ADR-017. Dùng lại VNPAY Sandbox

**Bối cảnh.** Ngày 25/12/2026 VNPAY cấp lại mã kết nối và khóa bí mật cho môi trường thử, nên lý do bỏ VNPAY ở ADR-015 không còn.

**Quyết định.**
- `PAY` trả link VNPAY đã ký; đơn chỉ thành `PAID` khi có IPN hoặc kết quả `querydr` đúng chữ ký, đúng mã giao dịch và đúng số tiền.
- Return URL không cấp vé. Tham số đúng chữ ký và báo thành công thì đơn chuyển `PENDING_PAYMENT` → `VERIFYING`, để luồng nền hỏi `querydr` ngay thay vì chờ hết hạn giữ ghế.
- `payment` gọi `booking` theo một chiều (không dùng callback như thiết kế đầu): `booking_mark_paid`, `booking_close_unpaid`, `booking_begin_verifying`.
- Luồng nền chạy mỗi 5 giây; cùng một giao dịch chỉ hỏi `querydr` tối đa 1 lần/phút (cột `payments.queried_at`).
- Hủy vé tạo khoản hoàn `REQUESTED`; luồng nền gửi API hoàn tiền sau khi transaction hủy vé đã xong.
- Thiếu `VNPAY_TMN_CODE`, `VNPAY_HASH_SECRET` hoặc `VNPAY_RETURN_URL` thì server vẫn chạy, riêng `PAY` trả `902`.

**Hệ quả.**
- Có lại trạng thái `PENDING_PAYMENT`, `VERIFYING`, `FAILED`, `CANCEL_REQUESTED`, `REFUNDING`, `REFUND_REJECTED`, cổng HTTP và máy khách HTTPS. Database cũ phải tạo lại bằng `make db`.
- IPN cần địa chỉ công khai và phải đăng ký với VNPAY. Không có IPN thì phụ thuộc hoàn toàn vào `querydr`.
- Giới hạn: đơn đã `EXPIRED` sau thời gian xác minh thì server không hỏi `querydr` nữa, chỉ IPN đến muộn mới kích hoạt hoàn tiền. Khoản hoàn kẹt ở `SENT` (server tắt giữa lúc gửi) phải xử lý tay.

## ADR-018. Khóa gửi cho từng kết nối

**Bối cảnh.** Luồng của client gửi `RES`/`ROW`, còn luồng HTTP, luồng nền và luồng của quản trị viên gửi `PUSH` vào cùng một socket mà không có khóa chung. Khi client đọc chậm và bộ đệm gửi đầy, tin `PUSH` có thể chen vào giữa một dòng hoặc chỉ gửi được một phần. Hậu quả: client đọc sai dữ liệu, hoặc thiếu dòng `ROW` nên chờ hết 30 giây rồi kết nối lại. Database không bị ảnh hưởng.

**Quyết định.**
- Mỗi kết nối có một `conn_t` gồm socket và `send_mutex` (`server/core/conn.c`). Bảng phiên giữ `conn_t *` thay cho số hiệu socket.
- `conn_send()` cho phản hồi: giữ khóa đến khi gửi hết, chờ được client chậm.
- `conn_try_send()` cho `PUSH`: chờ khóa nhiều nhất 50 ms, gửi với `MSG_DONTWAIT`. Không gửi được thì bỏ tin. Chỉ gửi được một phần thì ngắt kết nối thay vì gửi nốt, vì gửi nốt có thể phải chờ client chậm trong lúc giữ `sessions_lock`.
- Thứ tự khóa: `sessions_lock` → `send_mutex`.

**Hệ quả.**
- Mỗi phản hồi và mỗi tin `PUSH` đến client trọn vẹn, không chen nhau. `tests/test_conn.c` kiểm tra điều này; bỏ khóa thì test lỗi.
- Một client chậm làm mỗi tin `PUSH` gửi tới nó giữ `sessions_lock` thêm nhiều nhất khoảng 50 ms; trong lúc đó đăng nhập, đăng xuất và `PUSH` của người khác phải chờ.
- Tin `PUSH` vẫn có thể bị bỏ; client đọc lại bằng `NOTIFICATIONS`.

## ADR-019. Xác thực email trước khi tạo tài khoản

**Bối cảnh.** Vé điện tử và mã đặt lại mật khẩu đều gửi tới email của tài khoản, nhưng trước đây server chỉ kiểm tra định dạng. Gõ nhầm email thì không nhận được vé và không lấy lại được mật khẩu; người khác cũng có thể chiếm email không phải của mình.

**Quyết định.**
- Xin mã bằng `VERIFY_EMAIL`, rồi gửi mã kèm trong `REGISTER`. Chưa có mã đúng thì không có dòng nào trong `users`.
- Không chọn cách tạo tài khoản trước rồi xác thực sau: cách đó cần thêm cột trạng thái, chặn chức năng của tài khoản chưa xác thực và dọn tài khoản bỏ dở.
- Đổi email bằng `UPDATE_PROFILE` cũng cần mã, nếu không thì đăng ký bằng email thật rồi đổi sang email bất kỳ là bỏ qua được bước xác thực.
- Dùng chung cơ chế mã với đặt lại mật khẩu (`auth_code.c`). Mỗi việc có bảng mã riêng 256 ô trong bộ nhớ, để người chưa đăng nhập xin nhiều mã đăng ký không đẩy mất mã đặt lại mật khẩu.

**Hệ quả.**
- Bắt buộc cấu hình SMTP để đăng ký tài khoản mới; tài khoản cũ không bị ảnh hưởng.
- `REGISTER` và `UPDATE_PROFILE` thêm một trường ở cuối. Phiên bản giao thức giữ là `1` để client cũ vẫn đăng nhập, tìm và đặt vé được; riêng hai lệnh này client cũ nhận `302` cho đến khi cập nhật.
- `VERIFY_EMAIL` trả `202` khi email đã có tài khoản, nên người ngoài dò được email nào đã đăng ký. `REGISTER` vốn đã trả `202` như vậy.
- Giới hạn: chỉ hạn chế số thư theo từng email, chưa hạn chế theo địa chỉ IP. Xin mã cho hơn 256 email trong 10 phút thì mã cũ nhất bị bỏ.

---

## Việc phụ thuộc bên ngoài

Những việc này có thể chặn cả nhóm, nên làm ngay:

| Việc | Ai | Hạn | Nếu chưa xong |
|---|---|---|---|
| Merchant VNPAY Sandbox (`vnp_TmnCode`, `vnp_HashSecret`) | A | Đã có 25/12 | `PAY` trả `902`; không giả kết quả (plan mục 9) |
| Địa chỉ công khai cho IPN, đăng ký với VNPAY | A | Chưa có | Dựa vào `querydr` |
| Tài khoản Gmail riêng cho đồ án + mật khẩu ứng dụng | B | 12/12 | Dùng hộp thư thử nghiệm SMTP (ADR-011) |
| Cài `libsqlite3-dev`, `libssl-dev`, `libgtk-3-dev`, `sqlite3` trên máy cả hai người | A, B | 11/12 | Chưa build được; kiểm tra bằng `scripts/check-env.sh` |
