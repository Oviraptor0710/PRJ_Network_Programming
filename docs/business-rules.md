# Quy tắc nghiệp vụ

Tài liệu này chi tiết hóa mục 4 của [project-plan.md](project-plan.md). Server là nơi duy nhất kiểm tra các quy tắc này; client chỉ hiển thị.

- **Đơn vị tiền:** đồng Việt Nam (VND), số nguyên, không có phần lẻ. Khi gửi sang VNPAY, nhân 100 theo quy định của trường `vnp_Amount`.
- **Thời gian:** server lưu theo giờ Unix (số giây từ 1/1/1970, UTC) và hiển thị theo giờ Việt Nam (UTC+7).
- Mục 4 của [project-plan.md](project-plan.md) tóm tắt các quy tắc chính; tài liệu này là bản đầy đủ.

## 1. Tài khoản

| Quy tắc | Giá trị |
|---|---|
| Tên đăng nhập | **Bắt buộc**, 4–32 ký tự chữ và số; không trùng, **không đổi được** sau khi đăng ký |
| Email | **Bắt buộc**, không trùng (không phân biệt hoa thường); dùng để nhận vé điện tử và mã đặt lại mật khẩu. Phải xác thực bằng mã gửi tới email đó **trước khi** tạo tài khoản; đổi email qua `UPDATE_PROFILE` cũng phải xác thực email mới |
| Mật khẩu | **Bắt buộc**, tối thiểu 8 ký tự (ký tự in được, không khoảng trắng); lưu dạng băm PBKDF2 (Password-Based Key Derivation Function 2) kèm salt riêng, không bao giờ lưu dạng thô. Khi đã đăng nhập có thể đổi bằng `CHANGE_PASSWORD` (phải nhập đúng mật khẩu cũ) |
| Hồ sơ cá nhân mặc định | **Không bắt buộc** (có thể để trống hoặc xóa về trống bằng `UPDATE_PROFILE`), dùng để điền sẵn hành khách đầu tiên và thông tin liên hệ khi đặt vé: số điện thoại (tối đa 20 ký tự, chữ số, có thể bắt đầu bằng `+`), danh xưng (`MR`/`MS`), họ tên (tối đa 150 byte), ngày sinh (`YYYY-MM-DD`, từ `1900-01-01` đến hôm nay), số CCCD/hộ chiếu (tối đa 20 byte). Sửa hồ sơ **không** làm thay đổi thông tin trên các vé/đặt chỗ đã tạo trước đó |
| Mã gửi qua email | Dùng để xác thực email (đăng ký, đổi email) và đặt lại mật khẩu; mã của việc này không dùng được cho việc kia. Mã gồm 6 chữ số, sống 10 phút, dùng một lần, sai 5 lần thì hỏng, mỗi phút gửi tối đa một mã cho một email. Mã chỉ nằm trong bộ nhớ server (và trong thư ở `email_outbox`), nên khởi động lại server thì phải xin mã mới. Server chưa cấu hình SMTP thì không ai đăng ký hay đổi email được |
| Đặt lại mật khẩu | Server gửi mã tới email đã đăng ký. Đổi xong thì phiên đang mở bị ngắt |
| Phiên đăng nhập | Mỗi tài khoản một phiên đang hoạt động. Đăng nhập ở nơi mới thì phiên cũ bị đóng và nhận thông báo đẩy |
| Ghi log | Không ghi mật khẩu, không ghi chuỗi phiên (session token), không ghi số giấy tờ (CCCD/hộ chiếu) |

Hầu hết các lệnh (trừ đăng ký, đăng nhập, đặt lại mật khẩu, tìm kiếm) yêu cầu đã đăng nhập. Người dùng chỉ được xem và thao tác trên đơn của chính mình.

## 2. Tìm kiếm và so sánh

- Tiêu chí: điểm đi, điểm đến, ngày đi, ngày về (tùy chọn, khứ hồi), số hành khách (1–9), hạng ghế (`ECONOMY` phổ thông, `BUSINESS` thương gia).
- Điều kiện hợp lệ: điểm đi khác điểm đến; ngày đi không ở quá khứ; ngày về không trước ngày đi.
- Chỉ trả về chuyến có trạng thái `SCHEDULED` (đúng lịch), `DELAYED` (trễ) hoặc `RESCHEDULED` (đổi lịch), khởi hành sau thời điểm hiện tại ít nhất 3 giờ, và còn đủ ghế trống ở hạng đã chọn cho đủ số hành khách.
- So sánh: sắp xếp theo giá, thời gian bay hoặc giờ khởi hành; lọc theo hãng. Kết quả hiển thị hãng, số hiệu chuyến, giờ đi/đến, thời gian bay, giá một khách và tổng giá.
- Giá khứ hồi = giá chiều đi + giá chiều về. Mọi hành khách cùng một giá (không phân biệt người lớn/trẻ em, để đơn giản).

## 3. Đặt vé và thanh toán

### 3.1. Cấu trúc một lần đặt

- **Đặt chỗ (booking)** có một **mã đặt chỗ** 6 ký tự (giống mã PNR — Passenger Name Record của hãng bay), gồm danh sách hành khách và một hoặc hai chặng bay.
- Mỗi **hành khách × chặng bay** là một **vé** riêng, có số vé riêng và một ghế riêng. Ví dụ: 2 khách khứ hồi = 4 vé.
- Mỗi lần cần thu tiền tạo một **đơn thanh toán (order)**: đơn đặt mới (`BOOKING`) hoặc đơn đổi vé (`CHANGE`).

#### Thông tin phải nhập

- **Liên hệ (một lần cho cả đặt chỗ)**: email và số điện thoại (**đều bắt buộc**). Client điền sẵn theo tài khoản, người đặt hộ sửa lại được. Email không cần trùng email đăng ký và không xác thực bằng mã: ghế chỉ được giữ 15 phút, và vé luôn xem lại được trong tài khoản. Sau khi đã đặt chỗ, chủ tài khoản vẫn có thể cập nhật lại email và số điện thoại liên hệ của đặt chỗ đó qua `UPDATE_CONTACT` (áp dụng cho các email vé/thông báo gửi sau đó).
- **Mỗi hành khách**: danh xưng, họ tên, ngày sinh, số căn cước hoặc hộ chiếu. Tất cả đều bắt buộc.

### 3.2. Giữ ghế

- Khi người dùng xác nhận đặt, server giữ đủ ghế trong **một thao tác nguyên tử** (khóa `booking_mutex` và transaction `BEGIN IMMEDIATE`). Thiếu một ghế thì không giữ ghế nào.
- Thời gian giữ: **15 phút**. Link thanh toán VNPAY cũng hết hạn sau 15 phút (trường `vnp_ExpireDate`).
- Mỗi người dùng có tối đa 2 đơn đang chờ thanh toán cùng lúc, để tránh giữ ghế tràn lan.
- Người dùng được tự hủy đơn chưa trả tiền khi còn hạn giữ ghế: ghế nhả ngay, đơn không còn tính vào giới hạn trên.

### 3.3. Trạng thái ghế

```
AVAILABLE (trống) ──giữ──► HELD (đang giữ) ──thanh toán xong──► SOLD (đã bán)
       ▲                       │                                   │
       └──hết hạn, tự hủy đơn──┘                                   │
       └──────────────hủy vé / đổi sang chuyến khác────────────────┘
```

### 3.4. Trạng thái đơn thanh toán

```
HOLD ──tạo link VNPAY──► PENDING_PAYMENT ──hết 15 phút hoặc trình duyệt về Return URL──► VERIFYING
                              │                                                            │
                              └──────────── IPN báo thành công ──────────► PAID ◄──────────┤
                                                                                           ├──► FAILED (VNPAY báo thất bại)
                                                                                           └──► EXPIRED (VNPAY xác nhận chưa trả)
```

| Trạng thái | Ý nghĩa |
|---|---|
| `HOLD` | Đã giữ ghế, chưa tạo link thanh toán |
| `PENDING_PAYMENT` | Đã gửi link VNPAY, đang chờ người dùng trả |
| `VERIFYING` | Chưa rõ kết quả; luồng nền hỏi VNPAY bằng API `querydr` (query transaction result) mỗi phút |
| `PAID` | Đã thanh toán, đã cấp vé |
| `FAILED` | VNPAY báo thất bại; nhả ghế |
| `EXPIRED` | Quá hạn và VNPAY xác nhận chưa trả tiền, hoặc người dùng tự hủy đơn khi chưa trả tiền; nhả ghế |

Quy tắc:

1. **Nguồn sự thật về thanh toán** là IPN (Instant Payment Notification — VNPAY gọi vào server) và kết quả `querydr`. Return URL (trình duyệt quay về) không bao giờ dùng để cấp vé hay nhả ghế; nếu đúng chữ ký và báo thành công thì chỉ đưa đơn sang `VERIFYING` để server hỏi VNPAY sớm hơn.
2. **Không nhả ghế khi chưa chắc chắn.** Hết 15 phút, đơn đã có link chuyển sang `VERIFYING` và vẫn giữ ghế cho đến khi `querydr` trả lời rõ ràng (đơn chưa lấy link thì `EXPIRED` ngay). Nếu 15 phút nữa vẫn không có câu trả lời, đơn chuyển `EXPIRED`.
3. **Kiểm tra IPN:** đúng chữ ký (khóa bí mật `vnp_HashSecret`), đúng mã giao dịch (`vnp_TxnRef`), đúng số tiền. Sai một điều kiện thì từ chối.
4. **Idempotent (xử lý lặp không gây hại):** IPN cho đơn đã `PAID` thì trả lời "đã xác nhận", không cấp vé lần hai.
5. **IPN đến sau khi đơn `EXPIRED` hoặc `FAILED`:** vẫn ghi nhận tiền, tạo yêu cầu hoàn 100%, không cấp vé, gửi thông báo cho người dùng (giữ nguyên quy tắc trong plan).
   Quy tắc này cũng áp dụng khi server biết khoản tiền qua `querydr`.
6. Chuyển trạng thái chỉ đi một chiều theo sơ đồ. Đơn ở trạng thái kết thúc (`PAID`, `FAILED`, `EXPIRED`) không đổi nữa.
7. **Người dùng tự hủy đơn:** chỉ khi đơn ở `HOLD` hoặc `PENDING_PAYMENT` và còn hạn giữ ghế; đơn sang `EXPIRED` và nhả ghế ngay. Khác quy tắc 2, ở đây được nhả ghế khi chưa hỏi VNPAY vì chính người dùng yêu cầu và đã được cảnh báo. Link VNPAY vẫn dùng được đến hết hạn, nên với đơn đã có link, luồng nền còn hỏi VNPAY tới 15 phút sau hạn giữ ghế; thấy đã trả tiền thì áp dụng quy tắc 5. Hủy đơn đổi vé không ảnh hưởng vé cũ.

### 3.5. Cấp vé

Khi đơn `PAID`, trong cùng một transaction: ghế `HELD` → `SOLD`, mỗi vé nhận số vé 13 chữ số và trạng thái `ISSUED`. Sau khi transaction xong (không giữ khóa):

- Đẩy tin `PUSH|TICKET|…` nếu người dùng đang online.
- Lưu thông báo vào hộp thư trong ứng dụng.
- Đưa email vé điện tử vào hàng đợi gửi. Email lỗi thì luồng nền gửi lại, tối đa 5 lần, cách nhau tăng dần.

## 4. Hủy và đổi vé (người dùng tự yêu cầu)

Quy tắc dựa trên điều kiện vé của Vietnam Airlines và Vietjet (xem mục 7), đơn giản hóa cho đồ án. Tính **cho từng vé** (một hành khách, một chặng).

### 4.1. Hạn chót theo thời gian

| Thời điểm yêu cầu (so với giờ khởi hành) | Phổ thông (`ECONOMY`) | Thương gia (`BUSINESS`) |
|---|---|---|
| Từ 24 giờ trở lên | Được hủy, được đổi | Được hủy, được đổi |
| Từ 3 đến dưới 24 giờ | **Không được hủy**, được đổi | Được hủy, được đổi |
| Dưới 3 giờ, hoặc chuyến đã bay | Không hủy, không đổi | Không hủy, không đổi |

### 4.2. Phí

| | Phổ thông | Thương gia |
|---|---|---|
| Phí hoàn vé | 500.000 đ/vé | 300.000 đ/vé |
| Phí đổi vé | 350.000 đ/vé | Miễn phí |

- **Số tiền hoàn** = giá vé đã trả − phí hoàn. Nếu phí ≥ giá vé thì hoàn 0 đ (vé vẫn được hủy để nhả ghế).
- Tiền hoàn trả về đúng giao dịch VNPAY ban đầu (hoàn một phần).

### 4.3. Điều kiện đổi vé

- Chỉ đổi sang chuyến **cùng điểm đi và điểm đến**; được đổi ngày, giờ, hãng.
- Hạng ghế mới bằng hoặc cao hơn hạng cũ.
- **Tiền phải trả** = phí đổi + max(0, giá vé mới − giá vé cũ). Giá mới thấp hơn thì **không hoàn chênh lệch**.
- Tiền phải trả > 0: tạo đơn `CHANGE` và thanh toán qua VNPAY như đơn mới (giữ ghế mới 15 phút). Bằng 0 (thương gia, giá mới không cao hơn): đổi ngay.
- Khi đơn đổi `PAID`: vé cũ → `EXCHANGED`, ghế cũ → `AVAILABLE`, vé mới `ISSUED` với số vé mới, liên kết với vé cũ.
- Đơn đổi hết hạn hoặc thất bại: vé cũ giữ nguyên `ISSUED`.

### 4.4. Trạng thái vé

```
ISSUED ──yêu cầu hủy──► CANCEL_REQUESTED ──gửi lệnh hoàn VNPAY──► REFUNDING ──► REFUNDED
   │                           │                                      └──────► REFUND_REJECTED
   │                           └── số tiền hoàn = 0 ──► REFUNDED
   └──đổi vé thành công──► EXCHANGED
```

- Ghế được nhả ngay khi vé chuyển sang `CANCEL_REQUESTED`, không chờ tiền hoàn xong.
- Lỗi mạng khi gửi lệnh hoàn: vé trở lại `CANCEL_REQUESTED`, luồng nền gửi lại sau. VNPAY từ chối thì vé thành `REFUND_REJECTED`; không giả kết quả.

### 4.5. Không có mặt (no-show)

Ứng dụng không có bước làm thủ tục, nên sau giờ khởi hành vé coi như đã dùng, không hủy, không đổi.

## 5. Thay đổi từ phía hãng và thông báo

| Sự kiện | Trạng thái chuyến | Quyền của hành khách |
|---|---|---|
| Trễ chuyến dưới 3 giờ | `DELAYED` | Chỉ nhận thông báo |
| Trễ từ 3 giờ trở lên, hoặc đổi lịch | `DELAYED` / `RESCHEDULED` | Hủy hoàn **100%** hoặc đổi **miễn phí** (không phí, không thu chênh lệch) sang chuyến cùng tuyến, cùng hạng |
| Hủy chuyến | `CANCELLED` | Như trên |

- Sự kiện được tạo bằng lệnh điều hành bay `SET_FLIGHT_STATUS` (cần tài khoản quản trị) để demo.
- Mọi hành khách có vé `ISSUED` trên chuyến đó nhận: tin đẩy `PUSH|FLIGHT|…` nếu đang online, thông báo lưu trong ứng dụng (xem khi đăng nhập lại), và email gửi tới email liên hệ của đặt chỗ.
- Hủy/đổi do hãng không áp dụng hạn chót ở mục 4.1, miễn là trước giờ khởi hành mới.
- Chuyến `DELAYED` hoặc `RESCHEDULED` **vẫn được bán** theo giờ mới; client hiện nhãn "Đã dời giờ" hoặc "Đã đổi lịch". Chuyến `CANCELLED` thì ngừng bán.
- Quyền hoàn 100% và đổi miễn phí do trễ hoặc đổi lịch chỉ tính các thay đổi xảy ra **từ lúc đặt vé trở đi** (`flight_events.created_at` ≥ `orders.created_at` của đơn sinh ra vé). Người đặt sau lần đổi giờ mua theo giờ mới nên theo quy tắc thường ở mục 4; nếu hãng đổi giờ thêm lần nữa thì họ cũng có quyền này. Lấy lúc tạo đơn, không lấy lúc cấp vé: người đặt trước nhưng trả tiền sau khi hãng đổi giờ vẫn được quyền.

`SCHEDULED` và `RESCHEDULED` đều là chuyến có giờ bay hợp lệ và đang bán. Trạng thái cho biết hãng có đổi giờ sau khi mở bán hay không, để hiển thị cho khách; quyền của từng vé xét theo lịch sử trong `flight_events`, không theo trạng thái.

## 6. Thay đổi so với bản plan đầu tiên

Mục 4 của plan đã được cập nhật theo tài liệu này (10/12/2026). Bản đầu tiên ghi: hoàn 70% khi hủy trước ≥ 24 giờ, đổi vé chỉ khi trước ≥ 24 giờ, chưa có quy tắc khi hãng hủy/trễ chuyến. Đã đổi sang phí cố định theo hạng ghế vì các hãng Việt Nam tính như vậy, và cho đổi đến 3 giờ trước giờ bay như cả hai hãng tham khảo. Thành viên còn lại cần xem lại trước khi chốt, theo quy định ở mục 5 của plan.

## 7. Nguồn tham khảo

Các mức phí thay đổi theo thời gian và nguồn tổng hợp ghi khác nhau, nên đây chỉ là căn cứ để đặt quy tắc demo:

- Vietnam Airlines: hạng tiết kiệm được hoàn và đổi có thu phí; hạng linh hoạt đổi miễn phí; hạng siêu tiết kiệm không hoàn; đổi sang vé mới bằng hoặc đắt hơn và trả chênh lệch — [BestPrice](https://www.bestprice.vn/blog/san-ve-may-bay-2/dieu-kien-ve-may-bay-vietnam-airlines_5-1781.html), [VinWonders](https://vinwonders.com/vi/wonderpedia/news/doi-ve-may-bay-vietnam-airlines/).
- Vietjet: Eco đổi có phí cộng chênh lệch; Deluxe/SkyBoss đổi miễn phí; đổi trước giờ bay tối thiểu 3 giờ; phần lớn vé không hoàn tiền — [Vietjet](https://www.vietjetair.com/vi/pages/ve-vietjet-eco-la-gi-nhung-dieu-can-biet-khi-mua-ve-eco-1674667893920), [BestPrice](https://www.bestprice.vn/blog/san-ve-may-bay-2/dieu-kien-ve-may-bay-vietjet-air_5-1779.html).
- Nguyên tắc chung về điều kiện giá vé, không hoàn khi giá trị còn lại nhỏ hơn phí, quyền đổi miễn phí khi hãng thay đổi lịch — [Prince of Travel](https://princeoftravel.com/guides/an-introduction-to-fare-rules-part-1-cancellations-and-no-shows), [Cranky Flier](https://crankyflier.com/2015/08/27/a-primer-on-the-complex-world-of-airline-ticket-changes/).
- Trạng thái giữ ghế và thanh toán: không nhả ghế khi thanh toán còn chưa rõ, hỏi lại nhà cung cấp khi quá thời gian chờ, xử lý xác nhận idempotent — [AWS Builder Center](https://builder.aws.com/content/3JnMmWJFZFFfUSoud18wyyMyqCJ/designing-a-flash-sale-seat-reservation-system-in-aws-part-3-holds-payments-and-the-slow-path), [Exponent](https://www.tryexponent.com/courses/system-design-interviews/transactional-workflows).
