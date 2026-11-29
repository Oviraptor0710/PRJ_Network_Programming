# Kế hoạch phát triển ứng dụng đặt vé máy bay bằng C

- **Thời lượng:** 3 tuần là lịch chuẩn; 2 tuần là phương án rút gọn.
- **Nhịp làm việc:** 12–15 commit có nội dung mỗi tuần trên toàn nhóm.
- **Trạng thái ngày 23/11/2026:** hai commit chuẩn bị môi trường và điều kiện VNPAY Sandbox đã hoàn thành.
- **Nguyên tắc triển khai:** hoàn thiện và kiểm thử chức năng qua client dòng lệnh trước; làm giao diện cho người dùng ở giai đoạn cuối.

## 1. Mục tiêu và phạm vi

Ứng dụng gồm client và server viết bằng C, giao tiếp qua TCP socket. Người dùng có thể đăng ký, đăng nhập, tìm và so sánh chuyến bay của nhiều hãng, đặt và thanh toán vé, nhận mã vé qua email, xem/hủy/đổi/in vé, và nhận thông báo khi chuyến bay thay đổi.

Phạm vi demo dùng dữ liệu chuyến bay mẫu của ít nhất ba hãng. Không phụ thuộc API đặt chỗ thật của hãng hàng không. **Thanh toán dùng VNPAY Sandbox thật**, không dùng nút “thanh toán thành công” giả lập. Chỉ dùng thẻ test và không lưu thông tin thẻ trong ứng dụng.

Server lưu dữ liệu, xử lý nghiệp vụ và ghi log bản tin gửi/nhận. Client ban đầu là công cụ dòng lệnh để kiểm thử; giao diện hoàn chỉnh được xây sau khi các luồng nghiệp vụ chạy ổn định. Kỹ thuật giao diện C được chọn trước cuối tuần 2, dựa trên yêu cầu chấm điểm và khả năng demo trên máy của nhóm.

## 2. Những quyết định cần kiểm chứng sớm

Kiến trúc chi tiết và giao thức v1 được chốt **sau** khi thử TCP nhiều client và đường IPN HTTPS công khai. Trong 1–2 ngày đầu, nhóm cần nhận mã merchant/secret sandbox, tạo địa chỉ IPN công khai và chứng minh một lời gọi từ ngoài Internet đến được endpoint. Nếu thiếu điều kiện này, các phần tài khoản và chuyến bay vẫn tiếp tục, nhưng mốc tích hợp thanh toán phải được báo là chưa đạt.

Luồng thanh toán dự kiến: giữ ghế có hạn → tạo đơn PENDING_PAYMENT → server ký URL VNPAY → client mở trang thanh toán → server xác minh IPN và cập nhật đơn → phát hành vé → client hỏi trạng thái qua socket. Return URL chỉ hiển thị kết quả cho trình duyệt; IPN hoặc kết quả đối soát querydr mới dùng để cập nhật trạng thái nghiệp vụ. Khi chưa có kết quả rõ ràng, giữ trạng thái VERIFYING/PENDING, không tự coi là thất bại. Hủy vé đã trả tiền cần theo dõi yêu cầu refund và kết quả hoàn tiền.

Chi tiết điều kiện và nguồn VNPAY nằm ở [vnpay-readiness.md](vnpay-readiness.md). Secret chỉ lưu trong cấu hình cục bộ, không đưa vào Git hoặc log.

## 3. Phân công cho nhóm hai người

| Mảng công việc | Thành viên A | Thành viên B | Cùng kiểm tra |
|---|---|---|---|
| Tuần 1 | Server TCP, giao thức truyền nhận, log, xác thực | Client dòng lệnh, dữ liệu chuyến bay, tìm kiếm và so sánh | Kết nối nhiều client; IPN HTTPS có thể truy cập |
| Tuần 2 | Giữ ghế, đơn hàng, ký URL, IPN, querydr | Luồng client thanh toán, vé điện tử, email, xem vé | Thanh toán sandbox và tình huống IPN lặp/muộn |
| Tuần 3 | Hủy/hoàn tiền, đổi vé, sự kiện chuyến bay | Thông báo, giao diện, in vé, tài liệu demo | Kiểm thử tổng thể và trình bày |

Đây là cách chia việc ban đầu, không khóa quyền sửa file. Hai người thống nhất định dạng bản tin và trạng thái dữ liệu trước khi làm song song; mỗi thay đổi ảnh hưởng giao thức hoặc cơ sở dữ liệu phải được người còn lại xem qua.

## 4. Lịch 3 tuần và các commit dự kiến

Mỗi commit cần có một mục đích rõ ràng, build được và có cách kiểm tra. Số thứ tự là mốc theo dõi; có thể chia hoặc gộp một mục khi thực tế yêu cầu, miễn lịch sử vẫn có 12–15 commit có ý nghĩa mỗi tuần. Merge commit và thay đổi định dạng đơn thuần không dùng để bù số lượng.

### Tuần 1 — Môi trường, TCP, tài khoản, tìm kiếm (13 commit)

| # | Commit dự kiến | Kết quả cần thấy |
|---|---|---|
| 1 ✓ | docs(env): add Ubuntu development setup guide | Cách mở WSL và kiểm tra môi trường. |
| 2 ✓ | docs(vnpay): document sandbox setup requirements | Checklist sandbox, cấu hình mẫu, không lộ secret. |
| 3 | spike(vnpay): verify public HTTPS callback route | Endpoint nhận được GET thử nghiệm từ ngoài Internet. |
| 4 | feat(server): accept multiple TCP clients | Server nhận nhiều kết nối trên cổng cấu hình. |
| 5 | feat(client): connect and exchange test messages | Client kết nối, gửi yêu cầu và nhận phản hồi. |
| 6 | feat(protocol): frame messages and handle partial I/O | Một bản tin vẫn đọc đúng khi TCP chia/gộp dữ liệu. |
| 7 | feat(log): record server messages | Log có thời gian, kết nối, chiều gửi/nhận; che dữ liệu nhạy cảm. |
| 8 | feat(data): add schema and sample flights | Dữ liệu ít nhất ba hãng, nhiều mức giá và thời gian bay. |
| 9 | feat(auth): register users | Đăng ký và kiểm tra trùng tài khoản. |
| 10 | feat(auth): sign in and manage sessions | Đăng nhập/đăng xuất; lệnh cần quyền bị từ chối nếu chưa đăng nhập. |
| 11 | feat(flights): search by trip criteria | Lọc điểm đi/đến, ngày đi/về, số khách, hạng ghế. |
| 12 | feat(flights): compare fares and durations | So sánh, sắp xếp theo giá và thời gian bay. |
| 13 | test(integration): cover account and flight flows | Chạy được từ hai client; xử lý ngắt kết nối. |

**Mốc cuối tuần 1:** demo qua client dòng lệnh từ đăng ký đến so sánh chuyến bay. Chốt giao thức và lược đồ dữ liệu phiên bản đầu sau khi đã thử chúng, không chốt trước ở commit 1–2. Nhóm quyết định quy tắc hủy/đổi vé và chuẩn bị tài khoản SMTP thử nghiệm.

### Tuần 2 — Đặt vé và VNPAY Sandbox (13 commit)

| # | Commit dự kiến | Kết quả cần thấy |
|---|---|---|
| 14 | feat(booking): hold seats with expiry | Hai client không thể cùng giữ quá số ghế còn lại. |
| 15 | feat(booking): create priced pending orders | Đơn lưu số tiền, thời hạn và mã tham chiếu duy nhất. |
| 16 | feat(vnpay): generate signed payment URLs | Server tạo URL thanh toán đúng cấu hình sandbox. |
| 17 | feat(vnpay): handle browser return display | Người dùng thấy trạng thái chờ/xác minh khi quay lại. |
| 18 | feat(vnpay): validate payment IPN | Kiểm tra chữ ký, merchant, mã đơn, số tiền và trạng thái. |
| 19 | feat(vnpay): apply IPN idempotently | IPN lặp không trừ ghế hay phát hành vé lần hai. |
| 20 | feat(ticket): issue electronic tickets after payment | Chỉ đơn đã thanh toán thành công mới có mã vé. |
| 21 | feat(vnpay): reconcile orders with querydr | Đối soát khi thiếu IPN hoặc kết quả chưa rõ. |
| 22 | feat(client): show live order status | Client hỏi server qua socket sau khi mở VNPAY. |
| 23 | test(vnpay): cover delayed and duplicate outcomes | Thử IPN lặp, IPN muộn, mất mạng, thành công/thất bại rõ ràng. |
| 24 | feat(email): send electronic ticket codes | Gửi email thử nghiệm, ghi nhận lỗi để thử lại. |
| 25 | feat(ticket): list and inspect bookings | Chỉ chủ tài khoản xem được vé và trạng thái của mình. |
| 26 | test(integration): complete sandbox purchase | Một thanh toán test đi từ đặt chỗ đến vé/email. |

**Mốc cuối tuần 2:** thanh toán VNPAY Sandbox hoạt động trọn luồng và có thể đối soát. Đơn không được đánh dấu thất bại chỉ vì mất kết nối hoặc chưa nhận IPN. Chốt lựa chọn công nghệ giao diện và bố cục màn hình dựa trên nghiệp vụ đã chạy.

### Tuần 3 — Quản lý vé, thông báo, giao diện (13 commit)

| # | Commit dự kiến | Kết quả cần thấy |
|---|---|---|
| 27 | feat(ticket): apply cancellation rules | Chỉ vé đủ điều kiện mới được hủy, trạng thái vé rõ ràng. |
| 28 | feat(vnpay): request and track refunds | Có yêu cầu hoàn tiền và trạng thái đang xử lý/đã hoàn/bị từ chối. |
| 29 | feat(ticket): quote eligible exchanges | Kiểm tra chuyến thay thế, ghế và chênh lệch giá. |
| 30 | feat(ticket): complete ticket exchanges | Cập nhật vé/ghế và xử lý khoản chênh lệch theo quy tắc đã chốt. |
| 31 | feat(ticket): export printable tickets | Xuất vé có thể in, với mã và thông tin chuyến bay. |
| 32 | feat(flights): publish schedule changes | Quản trị viên tạo thay đổi lịch, trễ hoặc hủy chuyến. |
| 33 | feat(notification): deliver flight updates | Lưu thông báo; gửi cho client online và trả lại khi đăng nhập sau. |
| 34 | test(integration): verify complete business flows | Thử đặt, trả tiền, hủy, đổi, hoàn tiền, thông báo và nhiều client. |
| 35 | feat(ui): add account and search screens | Đăng ký/đăng nhập, nhập tiêu chí tìm kiếm. |
| 36 | feat(ui): add comparison and booking screens | So sánh, chọn chuyến và đặt chỗ. |
| 37 | feat(ui): show payment and order states | Mở VNPAY và hiển thị PENDING/VERIFYING/PAID rõ ràng. |
| 38 | feat(ui): manage tickets and notifications | Xem, hủy, đổi, in vé và đọc thông báo. |
| 39 | docs(demo): prepare handoff and demonstration | Hướng dẫn chạy, dữ liệu demo, sơ đồ, kịch bản trình bày. |

**Mốc cuối tuần 3:** demo đầy đủ đăng ký → tìm/so sánh → đặt → VNPAY → vé/email → quản lý vé → thông báo. Giao diện bắt đầu sau khi nghiệp vụ cốt lõi đã được kiểm thử ở commit 34.

## 5. Tiêu chí hoàn thành theo yêu cầu đề tài

| Yêu cầu | Cách chứng minh trong demo |
|---|---|
| Kết nối socket và log server | Hai client dùng cùng server; server lưu bản tin gửi/nhận có thời gian và kết nối. |
| Đăng ký, đăng nhập | Tạo tài khoản mới, đăng nhập đúng/sai, chặn lệnh cần quyền. |
| Tìm kiếm và so sánh | Lọc đủ tiêu chí; hiện ít nhất ba hãng, sắp theo giá và thời gian bay. |
| Đặt vé và thanh toán | Ghế được giữ có hạn; VNPAY Sandbox xác nhận qua IPN/đối soát trước khi cấp vé. |
| Mã vé điện tử | Có mã vé duy nhất và email thử nghiệm chứa thông tin đặt chỗ. |
| Quản lý vé | Xem chi tiết, hủy, đổi và xuất bản vé để in; trạng thái hoàn tiền rõ ràng. |
| Thông báo chuyến bay | Thử thay đổi lịch/trễ/hủy chuyến; người có vé nhận thông báo online hoặc sau khi đăng nhập. |
| Giao diện | Người dùng thực hiện các luồng chính mà không phải gõ lệnh giao thức. |
| Tính năng nâng cao | Ưu tiên xử lý nhiều client, chống đặt quá ghế, IPN lặp và đối soát giao dịch. |

## 6. Cách làm việc và kiểm thử

- Mỗi người làm trên nhánh riêng, tích hợp hằng ngày. Commit dùng Conventional Commits: feat, fix, test, docs hoặc chore với scope ngắn. Không đưa secret, database thật, log chứa mật khẩu hoặc thông tin thẻ vào Git.
- Trước khi tích hợp: build sạch trong Ubuntu/WSL, chạy thử chức năng mới và kiểm tra client cũ vẫn giao tiếp được với server mới.
- Sau mỗi tuần: chạy kịch bản demo của mốc tuần và ghi lại lỗi còn mở. Một chức năng chỉ được tính xong khi chạy được từ client qua socket tới server, dữ liệu được lưu đúng và có trường hợp lỗi cơ bản.
- Với thanh toán: thử thành công, thất bại rõ ràng, IPN lặp, IPN đến muộn, mất kết nối và querydr. Không phát hành vé hay giải phóng ghế dựa trên việc trình duyệt đóng hoặc Return URL không đến.

## 7. Rủi ro và điểm quyết định

| Hạn xử lý | Việc cần chốt | Nếu chưa đạt |
|---|---|---|
| Trong 1–2 ngày đầu | Merchant sandbox và IPN HTTPS công khai | Tiếp tục phần TCP/tài khoản; báo rõ thanh toán chưa thể kiểm thử, không thay bằng kết quả giả. |
| Cuối tuần 1 | Giao thức v1, lược đồ dữ liệu và quy tắc hủy/đổi | Tránh làm song song các phần phụ thuộc cho đến khi hai người thống nhất. |
| Giữa tuần 2 | SMTP test và các tình huống IPN/querydr | Ưu tiên luồng thanh toán đúng; email có thể thử lại nhưng không được mất mã vé. |
| Cuối tuần 2 | Công nghệ giao diện và yêu cầu chấm điểm của giảng viên | Chọn giao diện C đơn giản nhất đáp ứng demo, không mở rộng chức năng mới. |

## 8. Phương án 2 tuần

Chỉ dùng khi merchant sandbox và IPN HTTPS hoạt động từ hai ngày đầu. Giữ **14 commit/tuần** trên toàn nhóm:

- **Tuần 1:** 4 commit môi trường/TCP/IPN; 3 commit dữ liệu và tài khoản; 2 commit tìm kiếm/so sánh; 3 commit giữ ghế/đơn/URL VNPAY; 2 commit kiểm thử và tích hợp.
- **Tuần 2:** 3 commit IPN/querydr/trạng thái; 2 commit vé/email; 3 commit hủy/đổi/hoàn tiền/in; 2 commit thông báo; 3 commit giao diện; 1 commit kiểm thử và tài liệu demo.

Phương án 2 tuần vẫn đi qua mọi mục yêu cầu, nhưng giảm mức hoàn thiện giao diện và số tình huống ngoại lệ. Nếu IPN công khai chưa hoạt động trong hai ngày đầu, lịch 3 tuần là lựa chọn thực tế hơn.
