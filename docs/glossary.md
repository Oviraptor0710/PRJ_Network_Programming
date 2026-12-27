# Từ điển thuật ngữ

Giải thích các thuật ngữ trong [project-plan.md](project-plan.md). Mỗi mục có ví dụ nhà hàng để dễ hình dung: server là nhà hàng, client là khách, luồng là nhân viên.

## 1. Mạng và giao thức

**Socket**
Đầu nối để hai chương trình nói chuyện qua mạng. Mỗi bên có một socket, dữ liệu gửi vào socket này sẽ đến socket kia. *Ví dụ:* đường dây điện thoại giữa khách và nhà hàng.

**Client / Server**
Server là chương trình chờ và phục vụ. Client là chương trình chủ động kết nối và yêu cầu. Trong project: server C giữ dữ liệu vé, client C (dòng lệnh hoặc GTK) là ứng dụng người dùng.

**TCP**
Giao thức truyền dữ liệu tin cậy: dữ liệu đến đủ, đúng thứ tự. Nhưng TCP là *dòng byte liên tục*, không giữ ranh giới bản tin (xem "Ghép bản tin").

**HTTP / HTTPS**
Giao thức của web. HTTPS là HTTP có mã hóa. Server dùng HTTP để nhận tin từ VNPAY và HTTPS để gọi API VNPAY.

**Cổng (port)**
Số hiệu để phân biệt các dịch vụ trên cùng một máy. Server có hai cổng: một cho TCP của client, một cho HTTP của VNPAY.

**Giao thức tự định nghĩa**
Quy ước riêng giữa client và server về dạng bản tin, ví dụ `LOGIN|user|pass`. TCP chỉ chở byte, ý nghĩa do giao thức này quy định.

**Tầng giao vận và tầng ứng dụng**
Trong mô hình mạng, tầng giao vận (TCP, UDP) lo chở byte giữa hai chương trình; tầng ứng dụng quy định các byte đó nghĩa là gì. Môn học này dùng socket, tức giao diện của tầng giao vận (TCP). Còn các lệnh `HELLO`, `LOGIN`... là giao thức tầng ứng dụng do project tự định nghĩa, chạy trên TCP. TCP không biết gì về chúng.

**HELLO (bắt tay ứng dụng)**
Lệnh đầu tiên client gửi sau khi TCP đã kết nối xong. Không phải xin kết nối: kết nối đã có từ lúc server `accept`. HELLO để hai bên thống nhất phiên bản giao thức, và để server cho client biết phiên bản server, giờ server, số giây giữ ghế. Chưa HELLO thì các lệnh khác bị từ chối (mã 304). *Ví dụ:* khách vào nhà hàng, đã ngồi vào bàn (TCP), rồi chào và hỏi "nhà hàng còn dùng thực đơn bản 1 không?" (HELLO).

**Client cũ (client không khớp phiên bản giao thức)**
Bản chương trình client được build theo phiên bản giao thức đã bị thay đổi, nên gửi lệnh theo định dạng server không còn hiểu. *Ví dụ:* client cũ gửi `LOGIN` có 3 trường, server mới đòi 4 trường. Nếu cứ xử lý, server trả lỗi khó hiểu hoặc xử lý sai. Nhờ HELLO, server thấy phiên bản lạ ngay từ đầu và trả mã 304 rồi client dừng lại, không chạy tiếp.

**Phiên đăng nhập (session)**
Khoảng thời gian một kết nối TCP được server nhớ là "của người dùng X", từ lúc `LOGIN` thành công đến lúc `LOGOUT` hoặc đóng kết nối. Trong project, **một kết nối TCP là một phiên**: một người mở hai cửa sổ client, hoặc chạy client trên hai máy, thì có hai kết nối và hai phiên. Server nhớ phiên bằng trạng thái `AUTHENTICATED` của kết nối nên các lệnh sau không phải gửi kèm mật khẩu hay token. *Ví dụ:* khách đã báo tên với nhân viên lúc vào bàn, nên gọi món tiếp không cần báo lại.

**Nhiều phiên cho một tài khoản (multiple sessions per account)**
Cùng một tài khoản đăng nhập được từ nhiều kết nối cùng lúc (nhiều máy, nhiều cửa sổ), mỗi kết nối là một phiên riêng. Gmail và Facebook làm vậy, kèm màn hình "đăng xuất các thiết bị khác". Project **không** dùng cách này: mỗi tài khoản chỉ có một phiên (xem mục dưới). *Ví dụ:* một thẻ thành viên được nhiều người cầm cùng lúc vào nhà hàng.

**Phiên mới thắng (kick the old session)**
Quy tắc "mỗi tài khoản một phiên": khi tài khoản đang đăng nhập ở kết nối cũ mà có `LOGIN` mới từ kết nối khác, server giữ kết nối mới, gửi `PUSH|SESSION|KICKED` cho kết nối cũ rồi ngắt nó. Lý do không chọn "từ chối phiên mới": TCP không báo ngay khi client chết (mất mạng, hết pin), kết nối cũ có thể còn treo ở server hàng phút, và người dùng đăng nhập lại sẽ bị khóa ngoài tài khoản của chính mình. Nếu cùng một kết nối đã đăng nhập mà gửi `LOGIN` lần nữa thì vẫn bị từ chối (mã 307). *Ví dụ:* khách làm mất thẻ gửi xe rồi lấy thẻ mới: thẻ cũ bị vô hiệu, khách không bị giữ xe lại.

**Biến môi trường (environment variable)**
Cặp tên=giá trị mà hệ điều hành giao cho chương trình lúc chạy, đọc trong C bằng `getenv("TÊN")`. Project dùng cho cấu hình có thể đổi khi demo như `HOLD_SECONDS`, không cần biên dịch lại. Đặt giá trị trong `.env` rồi nạp bằng `set -a; . ./.env; set +a` trước khi chạy server.

**Bản tin (message)**
Một đơn vị thông tin trong giao thức tự định nghĩa: một lệnh, một phản hồi hoặc một thông báo.

**Ghép bản tin**
TCP có thể cắt một bản tin làm hai lần `recv`, hoặc gộp hai bản tin vào một lần. Vì vậy mỗi kết nối có bộ đệm nhận: dữ liệu nhận được cứ nối vào đó, chỉ khi thấy đủ một bản tin hoàn chỉnh (ví dụ gặp ký tự kết thúc) mới lấy ra xử lý.

**LF (Line Feed, ký tự xuống dòng)**
Một byte có mã 0x0A, viết trong C là `'\n'`. Trong giao thức của project, LF đánh dấu **hết một bản tin**: gặp LF là biết đã nhận đủ một dòng. Linux và macOS dùng một mình LF để xuống dòng.

**CR (Carriage Return, ký tự về đầu dòng)**
Một byte có mã 0x0D, viết trong C là `'\r'`. Tên gọi từ máy chữ: CR đẩy đầu in về lề trái, LF cuộn giấy lên một dòng. Windows, `telnet` và nhiều giao thức Internet (HTTP, SMTP) xuống dòng bằng **hai byte CR rồi LF** (viết tắt CRLF, `\r\n`).

*Vì sao project nhắc đến CR:* server chỉ gửi LF, nhưng khi bạn gõ tay bằng `telnet` hay `nc` thì dòng gửi đi có thể kết thúc bằng CRLF. Nếu không bỏ CR thì `PING|1\r` bị hiểu là có thêm ký tự lạ ở cuối. Vì vậy server **CÓ THỂ** bỏ một CR đứng ngay trước LF (protocol.md mục 2), còn client không cần vì server không bao giờ gửi CR. Trong `framer`, việc này do cờ `strip_cr` quyết định.

**Framer (bộ ghép dòng)**
Module `common/framer` nhận các mảng byte vụn từ `recv` và trả ra từng dòng trọn vẹn (kết thúc bằng LF). Là phần cài đặt của "Ghép bản tin". Xem common-modules.md mục 3.

**`recv()` / `send()`**
Hàm đọc và ghi dữ liệu trên socket. `send()` có thể chỉ gửi được một phần nên phải lặp đến hết dữ liệu.

**Request id (mã yêu cầu)**
Số định danh của một yêu cầu. Client gửi lệnh kèm request id, server trả lời kèm đúng request id đó, nhờ vậy client biết phản hồi nào ứng với lệnh nào.

**`PUSH|`**
Tiền tố của tin do server *chủ động* gửi, không phải trả lời một lệnh. *Ví dụ:* "chuyến bay VN123 bị hủy", "mã vé của bạn là ...".

**ngrok**
Dịch vụ tạo đường hầm từ một địa chỉ công khai trên Internet về máy của bạn. VNPAY ở ngoài Internet không thể gọi thẳng vào máy cá nhân, nên cần ngrok.

## 2. Thanh toán VNPAY

**VNPAY Sandbox**
Môi trường thử nghiệm của VNPAY: thanh toán thật về luồng nhưng chỉ dùng thẻ test, không mất tiền thật.

**IPN (Instant Payment Notification)**
Lời gọi VNPAY *tự động gửi vào server của bạn* để báo kết quả thanh toán. Đây là nguồn đáng tin nhất để xác nhận đơn đã trả tiền. *Ví dụ:* ngân hàng gọi điện báo nhà hàng "bàn 5 đã chuyển khoản".

**Return URL (địa chỉ trả về)**
Địa chỉ trên server của bạn mà VNPAY bảo *trình duyệt của người dùng* tự chuyển về sau khi thanh toán xong. Mục đích duy nhất là hiện trang "Thanh toán xong" cho người dùng thấy. *Ví dụ:* ngân hàng nói với khách "xong rồi, mời bạn quay lại shop", còn ngân hàng gọi điện cho chủ shop mới là IPN.

Vì sao không đáng tin bằng IPN: tin này đi qua người dùng, nên server không kiểm soát được.
- Người dùng có thể đóng trình duyệt hoặc mất mạng trước khi về, nên server không nhận được gì dù tiền đã bị trừ.
- Địa chỉ nằm trên thanh địa chỉ nên người dùng có thể tự gõ giả một địa chỉ "thành công".

Vì vậy server không cấp vé dựa vào Return URL; trang này chỉ để hiển thị và nhắc server hỏi lại VNPAY sớm hơn. Việc cấp vé, giữ hay nhả ghế dựa vào IPN và `querydr`. IPN do máy chủ VNPAY gọi thẳng vào server, người dùng không can thiệp được, và VNPAY còn gọi lại nếu chưa được trả lời.

**`querydr`**
API của VNPAY để *hỏi lại* trạng thái một giao dịch. Dùng khi IPN không đến hoặc chưa rõ kết quả.

**Đối soát đơn**
Việc server tự hỏi VNPAY kết quả thật của những đơn chưa rõ trạng thái (đơn `VERIFYING`) rồi cập nhật đơn cho khớp, bằng `querydr`. Khác IPN: IPN là VNPAY chủ động báo vào server (VNPAY "đẩy"), còn đối soát là server chủ động hỏi VNPAY (server "kéo"). *Ví dụ:* nhà hàng không nghe điện thoại báo chuyển khoản nên tự mở app ngân hàng kiểm tra xem bàn 5 đã trả chưa.

**`VERIFYING`**
Trạng thái đơn hàng: đã gửi sang VNPAY nhưng chưa biết kết quả. Luồng nền sẽ gọi `querydr` cho các đơn này.

**`vnp_TmnCode`, `vnp_HashSecret`**
Mã merchant và khóa bí mật do VNPAY cấp. Khóa bí mật dùng để ký (băm) dữ liệu, giúp xác nhận tin đúng do VNPAY gửi.

**Merchant**
Bên bán hàng đăng ký với VNPAY để nhận tiền, ở đây là ứng dụng đặt vé.

## 3. Luồng và đồng thời

**Tiến trình (process) / Luồng (thread)**
Tiến trình là một chương trình đang chạy, có bộ nhớ riêng. Luồng là một "người làm việc" bên trong tiến trình, các luồng dùng chung bộ nhớ.

**pthread**
Thư viện luồng chuẩn trên Linux/C. `pthread_create` tạo luồng mới. Chi tiết ở mục 10.

**Đồng thời (concurrency)**
Server phục vụ nhiều client cùng lúc. Với pthread, mỗi client một luồng nên chúng chạy xen kẽ hoặc song song.

**Luồng accept TCP**
Luồng chỉ làm một việc: đứng chờ ở cổng TCP, gọi `accept()` khi có client mới, rồi tạo luồng riêng cho client đó. *Ví dụ:* lễ tân ở cửa, đón khách rồi giao cho phục vụ bàn.

**Luồng accept HTTP**
Tương tự, nhưng chờ ở cổng HTTP để nhận lời gọi của VNPAY.

**Luồng client**
Luồng phục vụ đúng một client: lặp `recv` → xử lý → `conn_send`. Việc chậm (gửi email, gọi VNPAY) chạy ngay trong luồng này nên chỉ chặn client đó.

**Luồng xử lý IPN/Return**
Luồng ngắn do luồng accept HTTP tạo ra để xử lý một lời gọi từ VNPAY: kiểm tra chữ ký, cập nhật đơn, cấp vé, báo cho người dùng.

**Luồng nền (background thread)**
Luồng không gắn với client nào, chạy vòng lặp mỗi 1 giây để: nhả ghế giữ quá hạn, gọi `querydr` cho đơn `VERIFYING`, gửi lại email lỗi. *Ví dụ:* quản lý đi kiểm tra định kỳ.

**`pthread_detach`**
Cho luồng tự dọn dẹp khi kết thúc, không cần ai chờ nó (`join`).

**Mô hình "mỗi kết nối một luồng"**
Mỗi client được một luồng riêng. Dễ viết vì code tuần tự, nhưng phải khóa dữ liệu dùng chung.

**`select()`**
Cách khác: một luồng duy nhất theo dõi nhiều socket cùng lúc, socket nào có dữ liệu thì xử lý. Không cần khóa nhưng phải tự quản trạng thái từng kết nối.

**`fork` / đa tiến trình**
Mỗi client một tiến trình. Các tiến trình không dùng chung bộ nhớ nên khó đẩy thông báo cho client ở tiến trình khác.

**Non-blocking**
Chế độ socket không chờ: không có dữ liệu thì trả về ngay. Phải hỏi lặp đi lặp lại nên tốn CPU.

**`pipe()`**
Ống để các luồng/tiến trình gửi tin cho nhau, thường dùng để đánh thức vòng lặp `select()`.

## 4. Đồng bộ và khóa

**Race condition**
Lỗi xảy ra khi kết quả phụ thuộc thứ tự chạy của các luồng. *Ví dụ:* hai người cùng kiểm tra ghế 12A thấy trống rồi cùng giữ, một ghế bán hai lần.

**Mutex (khóa)**
Cái chìa khóa: chỉ một luồng được giữ tại một thời điểm, luồng khác phải chờ. Dùng để bảo vệ dữ liệu chung.

**Nguyên tử (atomic)**
Một nhóm thao tác chạy trọn gói, không ai chen vào giữa. *Ví dụ:* "kiểm tra ghế trống rồi giữ ghế".

**Deadlock**
Hai luồng giữ khóa của nhau và chờ khóa kia mãi, chương trình đứng. Tránh bằng cách luôn lấy khóa theo cùng một thứ tự.

**`send_mutex`**
Khóa riêng của mỗi kết nối (nằm trong `conn_t`, `server/core/conn.h`), giữ khi gửi dữ liệu để hai bản tin không chen nhau trên cùng một socket. *Ví dụ:* một micro dùng chung, ai cầm micro thì nói hết câu rồi mới chuyển cho người khác.

**`online_mutex`**
Khóa bảo vệ bảng "user nào đang dùng kết nối nào".

**`booking_mutex`**
Khóa bảo vệ thao tác đặt, giữ ghế, cấp vé, hủy, đổi vé.

**Thứ tự khóa**
Quy ước trong code: `sessions_lock` (khóa bảng phiên) → `send_mutex`. Luôn lấy theo thứ tự này, không bao giờ ngược lại.

**Bộ đếm tham chiếu (reference count)**
Số nơi đang dùng một kết nối. Chỉ giải phóng khi về 0, để không gửi tin vào kết nối vừa bị đóng.

**`conn_send()`**
Hàm luồng của client dùng để gửi `RES` và `ROW`: lấy `send_mutex`, lặp `send()` đến hết, nhả khóa.

**`conn_try_send()`**
Hàm luồng khác dùng để gửi tin `PUSH`: chờ `send_mutex` nhiều nhất 50 ms rồi gửi một lần, không chờ client chậm. Không gửi được thì bỏ tin; chỉ gửi được một phần thì ngắt kết nối.

**Bảng client online**
Bảng ánh xạ `user_id` → kết nối. Dùng để tìm đúng người nhận khi server đẩy `PUSH|`.

## 5. Dữ liệu

**SQLite**
Cơ sở dữ liệu lưu trong một file, không cần chạy server riêng. Dùng để lưu người dùng, chuyến bay, ghế, đơn, vé. Chi tiết ở mục 10.

**Transaction**
Nhóm thao tác ghi dữ liệu: hoặc thành công hết, hoặc hủy hết.

**`BEGIN IMMEDIATE`**
Bắt đầu transaction và giành quyền ghi ngay, nên không ai ghi chen vào giữa lúc đang kiểm tra ghế và giữ ghế.

**`busy_timeout`**
Thời gian chờ tối đa khi database đang bị luồng khác ghi, thay vì báo lỗi ngay.

**Mỗi luồng một connection**
Mỗi luồng tự mở một kết nối SQLite của mình, không dùng chung một kết nối giữa các luồng.

**IATA (International Air Transport Association, Hiệp hội Vận tải Hàng không Quốc tế)**
Tổ chức của các hãng hàng không trên thế giới. Điều liên quan đến project: IATA cấp **mã hãng 2 ký tự** (`VN`, `VJ`) và **mã sân bay 3 chữ** (`HAN`, `SGN`) dùng chung toàn cầu, nên mọi hãng và mọi hệ thống đặt vé hiểu giống nhau. *Công dụng:* dùng làm khóa của `airlines` và `airports`, và làm chuẩn cho trường `from`, `to` trong `SEARCH`. Cần phân biệt với **ICAO** (cơ quan hàng không dân dụng của Liên Hợp Quốc), cấp mã 4 chữ cho sân bay (`VVNB`); project dùng mã IATA, không dùng mã ICAO. *Ví dụ:* mã sân bay giống như mã bưu chính: mọi nơi đều gọi Nội Bài là `HAN`.

**Giữ ghế / nhả ghế**
Giữ ghế là đánh dấu ghế tạm thời có chủ trong lúc chờ thanh toán. Nhả ghế là trả về trống nếu quá hạn mà chưa trả tiền.

## 6. Client và giao diện

**Client dòng lệnh (CLI)**
Client chạy trong terminal, dùng để kiểm thử nghiệp vụ trước khi có giao diện.

**GTK**
Thư viện C làm giao diện đồ họa. Chi tiết ở mục 10.

**`client_core`**
Module mạng dùng chung cho cả client dòng lệnh và GTK.

**Luồng chính / luồng nhận (client)**
Luồng chính đọc bàn phím và gửi lệnh. Luồng nhận chỉ `recv()`, khớp phản hồi theo request id và in ngay tin `PUSH|`.

**`g_idle_add()`**
Hàm của GTK để luồng khác nhờ luồng giao diện làm việc. GTK chỉ an toàn khi giao diện do một luồng điều khiển, nên luồng nhận không được tự vẽ.

## 7. Khác

**SMTP (RFC 5321)**
Giao thức gửi email (Simple Mail Transfer Protocol), ra đời từ đầu thập niên 1980 để máy chủ thư chuyển thư cho nhau qua TCP; bản hiện hành là RFC 5321. *Bài toán:* các máy chủ thư của nhiều nhà cung cấp khác nhau cần một cách chung để chuyển thư. *Công dụng trong project:* server gửi mã vé điện tử qua email cho khách. *Ví dụ:* như bưu điện: bạn đưa thư cho bưu cục (máy chủ SMTP), bưu cục lo chuyển đến hộp thư người nhận. Ngoài ra project mượn từ SMTP kiểu giao thức văn bản theo dòng, mã phản hồi 3 chữ số phân nhóm theo chữ số đầu, và giới hạn độ dài dòng (xem mục 9).

**Log**
Ghi lại các bản tin server nhận và gửi (yêu cầu của đề, 1 điểm).

**Spike**
Thử nghiệm ngắn để kiểm tra một ý tưởng có làm được không, trước khi làm thật. *Ví dụ:* spike đường HTTPS công khai qua ngrok.

**Sandbox**
Môi trường thử nghiệm tách biệt khỏi môi trường thật.

## 8. Thiết kế hệ thống và kiến trúc

**System design (thiết kế hệ thống)**
Quyết định trước khi code: hệ thống gồm những phần nào, chúng nói chuyện với nhau ra sao, dữ liệu nằm ở đâu, xử lý nhiều người dùng cùng lúc thế nào. Trả lời câu hỏi "ghép các mảnh lại sao cho chạy đúng và ổn định".

**System architecture (kiến trúc hệ thống)**
Bản vẽ tổng thể kết quả của thiết kế: các thành phần, vai trò và đường đi dữ liệu giữa chúng. Mục 2 của project-plan chính là kiến trúc của project.

**Thành phần (component)**
Một khối có nhiệm vụ rõ ràng. *Ví dụ:* server TCP, listener HTTP, luồng nền, SQLite, client CLI, client GTK.

**Kiến trúc client–server**
Server giữ dữ liệu và luật nghiệp vụ, client chỉ gửi yêu cầu và hiển thị kết quả. Project dùng kiểu này.

**P2P (peer-to-peer)**
Các máy ngang hàng, không có server trung tâm. Project không dùng vì cần một nơi duy nhất quản lý ghế và đơn.

**Tầng (layer)**
Chia hệ thống thành các lớp, mỗi lớp chỉ biết lớp ngay dưới. *Ví dụ:* tầng mạng (socket, ghép bản tin) → tầng giao thức (`LOGIN|...`) → tầng nghiệp vụ (đặt vé, hủy vé) → tầng dữ liệu (SQLite). Sửa một tầng ít ảnh hưởng tầng khác.

**Tách module**
Chia code thành các phần độc lập. *Ví dụ:* `client_core` dùng chung cho CLI và GTK nên đổi giao diện không phải viết lại phần mạng.

**Dịch vụ bên ngoài (external service)**
Hệ thống không do bạn viết nhưng bạn phụ thuộc vào. *Ví dụ:* VNPAY, máy chủ email SMTP. Luôn phải tính trường hợp chúng chậm hoặc lỗi.

**Đồng bộ / bất đồng bộ (sync / async)**
Đồng bộ: gửi yêu cầu rồi chờ kết quả ngay. Bất đồng bộ: kết quả đến sau, bằng một đường khác. *Ví dụ:* thanh toán là bất đồng bộ, bạn gửi link rồi VNPAY báo kết quả sau qua IPN.

**Request–response**
Mẫu "hỏi một câu, trả lời một câu": client gửi lệnh, server trả lời, khớp bằng request id.

**Server push**
Server chủ động gửi tin cho client mà client không hỏi. *Ví dụ:* `PUSH|` thông báo hủy chuyến.

**Polling (hỏi liên tục)**
Hỏi định kỳ "có gì mới không?". Lãng phí hơn push. Luồng nền hỏi `querydr` là polling dự phòng khi IPN không đến.

**Trạng thái (state) / máy trạng thái**
Một đơn hàng đi qua các trạng thái, ví dụ: đang giữ ghế → `VERIFYING` → đã thanh toán / hết hạn / thất bại. Thiết kế rõ trạng thái và quy tắc chuyển giúp tránh lỗi như phát vé hai lần.

**Idempotent (lặp lại không gây hại)**
Xử lý cùng một yêu cầu nhiều lần cho kết quả như một lần. *Ví dụ:* VNPAY có thể gửi IPN lặp, server phải nhận ra đơn đã cấp vé rồi và không cấp thêm.

**Timeout / hết hạn**
Giới hạn thời gian chờ. *Ví dụ:* ghế giữ quá hạn thì nhả lại.

**Tính nhất quán (consistency)**
Dữ liệu luôn đúng và không mâu thuẫn. *Ví dụ:* một ghế không bao giờ thuộc hai người. Đạt được nhờ khóa và transaction.

**Xử lý lỗi và dự phòng (fault tolerance)**
Tính trước các sự cố: client rớt mạng, IPN không đến, SMTP lỗi. Lời giải: `querydr`, gửi lại email, không cấp vé chỉ vì Return URL về.

**Nguồn sự thật (source of truth)**
Nơi duy nhất được tin về một thông tin. *Ví dụ:* trạng thái thanh toán dựa vào IPN (và `querydr`), không dựa vào việc trình duyệt về trang Return.

**Khả năng mở rộng (scalability)**
Chịu được số người dùng tăng. Mô hình mỗi client một luồng đủ cho đồ án, nhưng sẽ khó mở rộng đến hàng chục nghìn client (lúc đó người ta dùng `epoll` hoặc nhiều máy).

**Đánh đổi (trade-off)**
Mọi lựa chọn đều được cái này mất cái kia. *Ví dụ:* pthread dễ viết nhưng phải khóa; `select()` không cần khóa nhưng khó viết. Phần "Lý do chọn" trong plan ghi lại các đánh đổi này.

**Sơ đồ kiến trúc / sơ đồ trình tự**
Sơ đồ kiến trúc (component diagram) cho thấy các khối và đường nối. Sơ đồ trình tự (sequence diagram) cho thấy thứ tự các bản tin theo thời gian trong một tình huống, ví dụ đặt vé và thanh toán.

**Bảo mật cơ bản**
Không lưu thẻ (người dùng nhập trên trang VNPAY), kiểm tra chữ ký tin từ VNPAY, chỉ phơi ra Internet đúng cổng cần thiết, không lưu mật khẩu dạng thô.

**Modular monolith (nguyên khối chia module)**
Một chương trình duy nhất nhưng bên trong chia thành các module có ranh giới rõ. Khác với microservices (mỗi phần là một chương trình chạy riêng, nói chuyện qua mạng).

**Module nền tảng (platform module, `core/`)**
Module chứa hạ tầng mọi tính năng đều cần (mạng, log, database, mật mã, cấu hình), không có luật nghiệp vụ. Quy tắc: module tính năng được gọi `core`, `core` không gọi ngược lên module tính năng.

**Module tính năng (feature module)**
Một tính năng trọn vẹn gồm cả xử lý lệnh, nghiệp vụ và truy vấn dữ liệu. Ví dụ: `booking`, `payment`.

**Handler / service / repo**
Ba lớp bên trong một module. Handler tách bản tin và đóng gói phản hồi (tầng giao thức). Service chứa luật nghiệp vụ. Repo (repository, kho dữ liệu) chứa câu SQL của các bảng module sở hữu.

**Tầng chứa module và module chứa tầng**
Hai cách chia code. Tầng chứa module (layer-first): chia theo kỹ thuật (mạng, nghiệp vụ, dữ liệu), mỗi tầng có nhiều tính năng. Module chứa tầng (feature-first, vertical slice): chia theo tính năng, mỗi tính năng tự có đủ các tầng. Project dùng bản lai: `core/` chia theo tầng, các module tính năng chia theo tính năng.

**Đối tượng yêu cầu (request context, `request_t`)**
Struct nhỏ gom các thông tin của *một* yêu cầu đang xử lý (request id và tên lệnh) rồi truyền tường minh cho handler, thay vì để trong biến toàn cục hay trạng thái chung của kết nối. Mẫu này quen thuộc trong các framework web, nơi handler nhận đối tượng `request`. *Bài toán:* phản hồi `RES` không mang tên lệnh, nhưng log cần biết lệnh để che đúng trường; lưu "lệnh hiện tại" trong `client_t` là trạng thái ngầm, sai âm thầm khi quên cập nhật hay khi phản hồi gửi trễ. *Công dụng:* mỗi phản hồi đi kèm yêu cầu của nó, quên truyền là lỗi biên dịch. *Ví dụ:* `send_response(client, request, REPLY_OK, "PONG", extra, 1)`. Xem ADR-014 ở decisions.md.

**Callback (hàm phản hồi)**
Một hàm được đưa cho nơi khác để nơi đó gọi lại khi có việc. Dùng để phá vòng phụ thuộc: `payment` không cần biết `booking`, chỉ gọi hàm `booking` đã đăng ký khi có kết quả thanh toán.

**Observer (người quan sát)**
Mẫu thiết kế: bên phát sự kiện không biết ai đang nghe, bên nghe tự đăng ký. Dùng cho "kết quả thanh toán" và "chuyến bay đổi lịch".

**Vòng phụ thuộc (circular dependency)**
Module A gọi B và B cũng gọi A. Làm code khó hiểu, khó test và khó chia việc; phá vòng bằng callback hoặc sự kiện.

**Dispatcher (chọn hàm xử lý theo lệnh)**
Đoạn code nhận tên lệnh và gọi đúng hàm xử lý. Dự án dùng chuỗi `if / else if` so sánh tên lệnh bằng `strcmp` vì đơn giản, ít lệnh. Cách khác là bảng tên lệnh → con trỏ hàm, mỗi module tự đăng ký; để dành nếu số lệnh tăng nhiều.

**Sở hữu dữ liệu (data ownership)**
Mỗi bảng thuộc một module; chỉ module đó được viết SQL vào bảng. Module khác muốn dữ liệu thì gọi hàm công khai của module chủ.

## 9. Đặc tả và quy chuẩn

**RFC (Request for Comments)**
Tài liệu chuẩn của Internet do IETF công bố, mỗi tài liệu có số hiệu. Ví dụ RFC 5321 là SMTP, RFC 3629 là UTF-8. Đặc tả giao thức của project dựa trên một số RFC (protocol.md mục 0).

**RFC 2119 và RFC 8174 (từ khóa mức yêu cầu)**
Quy ước dùng các từ MUST, MUST NOT, SHOULD, MAY với nghĩa chính xác. Tài liệu của project dịch thành **PHẢI**, **KHÔNG ĐƯỢC**, **NÊN**, **CÓ THỂ**. RFC 8174 bổ sung: chỉ khi viết in hoa mới mang nghĩa bắt buộc, còn "phải" viết thường chỉ là lời văn thường. *Công dụng:* hai người đọc cùng một câu "server PHẢI..." sẽ hiểu cùng một mức bắt buộc, khi kiểm tra code biết điều nào là lỗi, điều nào chỉ là khuyến nghị. *Ví dụ:* "PHẢI gửi trọn phản hồi nhiều dòng trong một lần `conn_send()`" là bắt buộc; "NÊN" thì làm khác được nếu có lý do.

**ABNF (Augmented Backus–Naur Form)**
Cách viết ngữ pháp chuẩn của các RFC (RFC 5234), dùng trong đặc tả HTTP, SMTP, URI và nhiều giao thức khác. Mỗi quy tắc có dạng `tên = định nghĩa`; `/` là "hoặc", `*` là "lặp 0 lần trở lên", `1*` là "lặp ít nhất 1 lần", `%x41-5A` là dải ký tự theo mã hex (`A` đến `Z`). *Bài toán:* mô tả bằng lời thì mỗi người hiểu một kiểu (có cho phép trường rỗng không? tối thiểu mấy trường?), còn ví dụ chỉ cho thấy vài trường hợp chứ không phủ hết. *Công dụng:* hai người viết client và server từ cùng một đặc tả sẽ kiểm tra bản tin giống hệt nhau, và có thể đối chiếu từng dòng code với từng quy tắc. *Ví dụ:* trong protocol.md mục 2, `request = command SEP request-id *(SEP field) LF` đọc là "một yêu cầu gồm tên lệnh, dấu `|`, request id, rồi 0 hoặc nhiều cặp dấu `|` kèm trường, kết thúc bằng LF"; còn `command = 1*(%x41-5A / "_")` là tên lệnh gồm ít nhất một chữ in hoa hoặc dấu gạch dưới.

**Percent-encoding (mã hóa phần trăm)**
Thay một byte bằng `%` và hai chữ số hex của byte đó, ví dụ `|` (0x7C) thành `%7C`. Xuất phát từ web: RFC 3986 mục 2.1 (chuẩn cú pháp URI) dùng nó để đưa ký tự tùy ý vào địa chỉ URL. *Bài toán:* một URL có ký tự mang nghĩa riêng (`/` ngăn đường dẫn, `?` mở truy vấn, `&` ngăn tham số). Nếu dữ liệu cũng chứa đúng các ký tự đó (tìm `Tom & Jerry`) thì bên nhận không biết đâu là dấu hiệu, đâu là dữ liệu; ngoài ra khoảng trắng và ký tự điều khiển có thể bị hệ thống trung gian làm hỏng. Cách giải: thoát ký tự thay vì cấm nó, và bên nhận đổi `%XX` về byte gốc nên không mất thông tin. *Dùng ở đâu:* địa chỉ URL, tham số truy vấn, form HTML, gọi API (ví dụ link VNPAY có `vnp_OrderInfo=Thanh%20toan`). *Trong project:* giao thức chỉ mã hóa 4 nhóm ký tự (`%`, `|`, CR/LF, ký tự điều khiển) để dữ liệu người dùng không làm vỡ ranh giới trường (`|`) hay ranh giới dòng (LF). Bên gửi thoát **từng trường trước khi** ghép bằng `|`, nên `|` thật và `|` dữ liệu không lẫn nhau; `%` cũng phải thoát (thành `%25`) vì nó là ký tự mở đầu của dạng thoát. Bên nhận **tách theo `|` trước, giải mã `%XX` sau**; làm ngược lại thì `%7C` biến thành `|` rồi bị tách nhầm. *Ví dụ:* lý do `Thời tiết xấu | bão số 9` gửi thành `Thời tiết xấu %7C bão số 9`.

**POP3 (Post Office Protocol, RFC 1939)**
Giao thức đọc thư, chạy trên TCP, mỗi bản tin một dòng văn bản: client gửi lệnh chữ in hoa, server trả `+OK` hoặc `-ERR`. Có máy trạng thái AUTHORIZATION (chưa đăng nhập) rồi TRANSACTION (đã đăng nhập). Project lấy hai ý: kiểu giao thức văn bản theo dòng, và ba trạng thái kết nối `CONNECTED`, `READY`, `AUTHENTICATED` (protocol.md mục 5). *Công dụng:* có thể tự gõ thử bằng `telnet`/`nc` và đọc log bằng mắt. *Ví dụ:* trong nhà hàng, khách chưa vào bàn thì chỉ được hỏi chỗ, vào bàn rồi mới được gọi món.

**IMAP4 (RFC 9051) và tag (nhãn lệnh)**
Giao thức đọc thư hiện đại hơn POP3. Mỗi lệnh client gửi mang một *tag*; phản hồi mang lại đúng tag đó, nên client gửi nhiều lệnh liền nhau vẫn biết phản hồi nào của lệnh nào. Phản hồi không có tag (bắt đầu bằng `*`) là tin server tự gửi. Project lấy nguyên ý này: **request id đóng vai trò tag**, còn tin `PUSH|` là phản hồi không có tag. *Công dụng:* phản hồi không bị nhầm với tin đẩy, và client gửi liên tiếp (pipelining) vẫn ghép đúng. *Ví dụ:* phiếu gọi món có số, bếp trả món kèm số phiếu; còn tiếng chuông "bàn 5 sắp đóng cửa" là tin không kèm số phiếu.

**Chương 4.3 lecture note IT4062 (giao thức chat)**
Ví dụ giao thức văn bản của chính môn học: mỗi bản tin một dòng, mã phản hồi 3 chữ số với ba nhóm 1xx thành công, 2xx lỗi nghiệp vụ, 9xx lỗi hệ thống. Project giữ ba nhóm này và thêm nhóm 3xx cho lỗi cú pháp và quyền. *Công dụng:* làm khuôn mẫu cho bài tập, để thiết kế của nhóm khớp với điều được dạy.

**UTF-8 (RFC 3629)**
Cách mã hóa chữ Unicode thành byte: chữ Latin không dấu chiếm 1 byte, chữ có dấu tiếng Việt thường 2 đến 3 byte. Trong giao thức, byte từ 0x80 trở lên giữ nguyên, **mọi giới hạn độ dài tính theo byte**, không theo số chữ. *Công dụng:* tên `Nguyễn Văn An` gửi đi đúng như viết; và buffer C đo bằng byte, nên tính theo chữ sẽ gây tràn. *Ví dụ:* ô ghi tên rộng 20 byte chỉ chứa được khoảng 10 chữ có dấu.

**ISO 8601 / RFC 3339 (định dạng ngày giờ)**
Chuẩn viết ngày giờ theo thứ tự từ lớn đến nhỏ: `2026-12-10` (năm-tháng-ngày). Project dùng cho ngày bay `YYYY-MM-DD` (theo giờ Việt Nam). Thời điểm chính xác thì dùng giờ Unix. *Công dụng:* không nhầm ngày/tháng (03/04 là 3 tháng 4 hay 4 tháng 3), và sắp xếp theo chữ cái cũng ra đúng thứ tự thời gian.

**Giới hạn độ dài dòng (RFC 5321 mục 4.5.3.1.6)**
SMTP quy định mỗi dòng tối đa 1000 byte. Project cũng đặt giới hạn cứng, tối đa 4096 byte mỗi dòng sau khi thoát ký tự, tính cả LF (`MAX_LINE_SIZE` trong `common/size_limits.h`). Dòng quá dài bị từ chối bằng mã 303. *Công dụng:* chống tràn bộ đệm, và chống kẻ gửi dòng vô tận không có LF làm server cạn bộ nhớ. *Ví dụ:* nhà hàng chỉ nhận phiếu gọi món dài tối đa một tờ giấy, phiếu dài hơn thì trả lại.

**OWASP Session Management Cheat Sheet**
Hướng dẫn của OWASP (tổ chức về bảo mật web) về quản lý phiên đăng nhập. Project áp dụng cho token `RESUME`: ngẫu nhiên ít nhất 128 bit lấy từ nguồn ngẫu nhiên mật mã (`RAND_bytes`), không đoán được, có hạn dùng (24 giờ), mất hiệu lực khi `LOGOUT`, và **không ghi vào log**. *Công dụng:* kẻ khác không đoán hay đánh cắp được phiên của người dùng. *Ví dụ:* token như thẻ gửi xe: số phải khó đoán, quá hạn thì vô hiệu, và không in ra bảng thông báo.

**RFC 9413 (nguyên tắc Postel và nghiêm ngặt khi nhận)**
Nguyên tắc cũ của Postel: "chặt khi gửi, dễ dãi khi nhận". RFC 9413 chỉ ra dễ dãi lâu ngày làm mỗi bên hiểu một kiểu, sinh lỗi và lỗ hổng bảo mật. Project theo hướng **server nghiêm ngặt**: sai cú pháp thì trả lỗi rõ ràng (nhóm 3xx), không đoán ý. Ngoại lệ có chủ đích duy nhất: server bỏ qua một CR đứng trước LF để gõ tay bằng `telnet` vẫn dùng được. *Công dụng:* lỗi lộ ra sớm ở chỗ gây ra nó, và dữ liệu mơ hồ không lọt vào nghiệp vụ.

**Pipelining (gửi liên tiếp)**
Client gửi yêu cầu mới khi chưa nhận phản hồi của yêu cầu trước. Phản hồi được khớp lại bằng request id. Kỹ thuật này có từ các giao thức văn bản như SMTP và IMAP4. *Bài toán:* mỗi cặp gửi rồi chờ tốn một vòng đi về trên mạng; gửi 10 lệnh thì chờ 10 vòng. *Công dụng:* gửi liền 10 lệnh rồi nhận 10 phản hồi, nhanh hơn nhiều khi mạng chậm; phản hồi không bị nhầm vì mang đúng request id. Hệ quả: framer phải xử lý một lần `recv` chứa nhiều dòng. *Ví dụ:* gọi 10 món liên tiếp mà không đứng chờ từng món ra.

**Mã phản hồi (reply code)**
Số 3 chữ số server trả về cho mỗi yêu cầu; chữ số đầu cho biết loại kết quả (1 thành công, 2 lỗi nghiệp vụ, 3 lỗi yêu cầu, 9 lỗi hệ thống). Xuất phát từ SMTP, FTP và HTTP, nơi cách này đã dùng từ lâu. *Bài toán:* câu chữ mô tả thay đổi theo ngôn ngữ hay cách viết, nên client không thể dựa vào đó để quyết định; còn máy cần một giá trị cố định để rẽ nhánh. *Công dụng:* client chỉ cần nhìn chữ số đầu để biết nên làm gì (3xx là sửa lại cách gửi, 9xx là báo lỗi tạm thời và thử lại sau), và dùng cả mã để hiện thông báo phù hợp. Trường `text` chỉ để người đọc. *Ví dụ:* `RES|5|203|Sai tên đăng nhập hoặc mật khẩu`: client xử lý theo `203`, không đọc chữ.

**SEI CERT C Coding Standard**
Bộ quy tắc lập trình C an toàn của Đại học Carnegie Mellon (viện SEI). Mỗi quy tắc có mã như `STR31-C` (bảo đảm buffer đủ chỗ cho chuỗi và ký tự kết thúc). Là nguồn chính của c-conventions.md. *Bài toán:* C không tự kiểm tra biên mảng hay giá trị trả về, nên lỗi nhỏ dễ thành lỗ hổng bảo mật; bộ quy tắc gom những kinh nghiệm đó thành danh sách có mã để tra cứu. *Công dụng:* khi review hoặc bị trình biên dịch/công cụ phân tích cảnh báo, dùng mã quy tắc để biết vì sao một cách viết bị coi là sai. *Ví dụ:* `ERR33-C` đòi kiểm tra giá trị trả về của `malloc`, `recv`, `send`; quên kiểm tra thì lỗi mạng bị bỏ qua và dữ liệu hỏng im lặng.

**CWE (Common Weakness Enumeration)**
Danh mục các loại lỗ hổng phần mềm của tổ chức MITRE, ví dụ CWE-120 tràn bộ đệm, CWE-416 dùng vùng nhớ sau khi giải phóng. *Bài toán:* mỗi nơi gọi cùng một loại lỗi bằng tên khác nhau nên khó trao đổi và tra cứu; CWE gán cho mỗi loại lỗi một số hiệu chung. *Công dụng:* báo cáo lỗi, kết quả công cụ quét (cppcheck, Valgrind, sanitizer) và c-conventions.md đều trích số CWE, nên nhìn số là biết loại lỗi và cách tránh. *Ví dụ:* CWE-209 là lộ thông tin qua thông báo lỗi, nên câu SQL hay `errno` chỉ ghi vào log server, không gửi cho client.

**CVE, CAPEC và cách đánh số của CWE**
Ba hệ thống do tổ chức phi lợi nhuận **MITRE** vận hành (phần lớn do chính phủ Mỹ tài trợ qua cơ quan CISA), dùng để các bên gọi cùng một thứ bằng cùng một tên. Không có tên chung chính thức; thường gọi gộp là "các danh mục tham chiếu bảo mật của MITRE". *CWE* (Common Weakness Enumeration) liệt kê **loại lỗi** trong phần mềm, tức nguyên nhân. *CAPEC* (Common Attack Pattern Enumeration and Classification) liệt kê **mẫu tấn công**, tức cách khai thác. *CVE* (Common Vulnerabilities and Exposures) đánh số **từng lỗ hổng cụ thể** của một sản phẩm cụ thể. *Bài toán:* mỗi hãng, mỗi công cụ quét gọi một lỗi bằng một tên riêng nên khó đối chiếu và vá. *Công dụng:* một số hiệu thống nhất để tra cứu, báo cáo và so khớp kết quả công cụ quét. *Cách đánh số:* con số **chỉ là số thứ tự cấp phát**, không mang ý nghĩa phân cấp hay mức nguy hiểm. CWE và CAPEC đánh số lần lượt theo thời điểm mục được tạo, nên mục cha có thể lớn hơn mục con (CWE-707 là cha của CWE-138, CWE-138 là cha của CWE-158). Quan hệ cha con nằm trong cây phân loại, không đọc được từ con số. CVE có dạng `CVE-<năm>-<số thứ tự>`: năm là năm số hiệu được cấp, phần sau chỉ là số thứ tự trong năm đó. Mức nguy hiểm là việc của hệ thống khác, **CVSS** (điểm 0–10 do tổ chức FIRST đặt ra), được kho **NVD** của viện NIST (Mỹ) gắn vào từng CVE. *Ví dụ:* CVE-2006-7243 là lỗ hổng byte rỗng của PHP, thuộc loại lỗi CWE-158, bị khai thác theo mẫu CAPEC-52.

**Tiêm byte rỗng (null byte injection, CWE-158)**
Tấn công đưa byte có giá trị 0 (ký tự NUL, viết `\0`, hoặc `%00` khi mã hóa phần trăm) vào dữ liệu đầu vào. Trong C, byte 0 đánh dấu hết chuỗi, nên mọi hàm như `strlen`, `strcmp`, `strcpy`, `printf("%s")` dừng tại đó và bỏ qua phần sau. Trong khi đó, nơi khác (kích thước đã đọc từ mạng, hàm kiểm tra viết bằng ngôn ngữ khác, tệp lưu trữ) vẫn thấy cả chuỗi dài. *Bài toán:* hai bước trong chương trình hiểu cùng một dữ liệu theo hai độ dài khác nhau, kẻ tấn công nhét thứ nguy hiểm vào phần "bị cắt" của một bước nhưng vẫn lọt qua bước kia. *Công dụng của việc chặn:* `decode_field` trong `common/codec.c` trả `STATUS_BAD_SYNTAX` khi gặp `%00`, nên trường dữ liệu nào đã qua giải mã thì chắc chắn không chứa byte 0 giữa chừng. *Ví dụ:* nếu server kiểm tra phần đuôi tên file là `.png` trên toàn bộ chuỗi nhận được `anh.php%00.png`, rồi mới giải mã và mở file `anh.php`, thì kiểm tra bị lách. Ca thật: PHP trước bản 5.3.4 (CVE-2006-7243) cho phép byte `\0` trong đường dẫn file, nên `anh.php%00.jpg` lọt kiểm tra đuôi ảnh rồi hệ điều hành mở `anh.php`. *Phân loại:* thuộc nhóm trung hòa sai ký tự đặc biệt (CWE-138, rộng hơn là CWE-707) và kiểm tra đầu vào sai (CWE-20); mẫu tấn công tương ứng là CAPEC-52. Với project này, ví dụ gần nhất là username `admin%00x`: sau giải mã chuỗi C chỉ còn `admin`, trong khi nơi khác vẫn tính theo độ dài `7`.

**Ép kiểu thu hẹp (narrowing conversion)**
Đổi một giá trị sang kiểu nhỏ hơn, ví dụ `long` (8 byte trên Linux 64-bit) sang `char` (1 byte), hay `int` sang `uint8_t`. Chỉ các byte thấp được giữ lại, byte cao bị bỏ. *Bài toán:* nếu giá trị không vừa kiểu đích thì kết quả sai âm thầm (`(char)300` thành 44, số dương lớn thành số âm khi đổi sang kiểu có dấu), và lỗi này thường dẫn tới kiểm tra độ dài sai hoặc tràn bộ đệm. *Công dụng của việc ép rõ ràng:* người đọc thấy tác giả đã biết đây là thu hẹp, và chỉ viết sau khi đã chứng minh giá trị nằm trong khoảng của kiểu đích. *Ví dụ:* trong `decode_field`, `(char)value` an toàn vì `value` chỉ là 0..255 (hai chữ số hex), còn `(size_t)bytes_recv` ở common-modules.md chỉ ép sau khi đã kiểm tra `bytes_recv >= 0`. *Phân loại:* thuộc mảng **an toàn số nguyên** (integer safety): CERT **INT31-C** (bảo đảm đổi kiểu số nguyên không mất hay hiểu sai dữ liệu), CWE-197 (cắt cụt số), CWE-190 (tràn số nguyên); cờ `-Wconversion` của gcc, đã bật trong decisions.md, cảnh báo các chỗ thu hẹp ngầm.

**Quyền sở hữu bộ nhớ (memory ownership)**
Quy ước ai chịu trách nhiệm giải phóng một vùng nhớ. "Mượn" (transfer none): chỉ đọc, không giải phóng. "Nhận sở hữu" (transfer full): phải giải phóng bằng hàm đã ghi trong comment.

**Bộ đếm tham chiếu (reference count)**
Số nơi đang giữ một đối tượng dùng chung; chỉ giải phóng khi về 0. Dùng cho struct kết nối mà nhiều luồng cùng giữ.

**Sanitizer**
Công cụ của trình biên dịch chèn thêm kiểm tra khi chạy: AddressSanitizer bắt lỗi bộ nhớ, ThreadSanitizer bắt tranh chấp giữa luồng, UndefinedBehaviorSanitizer bắt hành vi không xác định như tràn số.

**ADR (Architecture Decision Record)**
Cách ghi một quyết định kỹ thuật gồm bối cảnh, quyết định và hệ quả, để sau này biết vì sao đã chọn như vậy. Xem decisions.md.

**Giờ Unix (Unix time)**
Số giây tính từ 0 giờ ngày 1/1/1970 theo giờ UTC. Dùng trong giao thức và database vì so sánh, cộng trừ dễ, không phụ thuộc múi giờ. Ngày (không kèm giờ) dùng định dạng ISO 8601 như mục trên.

**Giá trần vé máy bay**
Mức giá tối đa Nhà nước cho phép thu với vé hạng phổ thông nội địa, theo cự ly (Thông tư 44/2024/TT-BGTVT). Dữ liệu mẫu dùng để giá sinh ra không vượt mức thật.

**Haversine**
Công thức tính khoảng cách giữa hai điểm trên mặt cầu từ vĩ độ và kinh độ. Dùng để tính cự ly đường bay trong dữ liệu mẫu.

## 10. Thư viện và công cụ build

Phần này chỉ nói về thư viện dùng trong project và công cụ build. Quy tắc "phần lập trình mạng chỉ dùng hàm có trong code mẫu" (plan, mục nguyên tắc kỹ thuật) áp dụng cho các hàm socket; các thư viện dưới đây dùng cho phần không phải socket.

### Thư viện

**libc (thư viện chuẩn C) và POSIX**
Nền tảng có sẵn: `stdio.h`, `stdlib.h`, `string.h`, và các hàm hệ thống kiểu POSIX (`socket`, `send`, `recv`, `signal`...). Không cần cài thêm. Chuẩn C project dùng là C11 kèm phần mở rộng POSIX của glibc (`-std=gnu11`).

**pthread (POSIX threads)**
Thư viện luồng của POSIX, nằm sẵn trong glibc. Dùng `pthread_create` để tạo luồng, `pthread_mutex_lock/unlock` để khóa. Khi biên dịch cần cờ `-pthread`. *Ví dụ trong project:* mỗi client một luồng, luồng nền chạy mỗi giây.

**SQLite (`libsqlite3`)**
Thư viện cơ sở dữ liệu SQL nhúng thẳng vào chương trình, dữ liệu nằm trong một file (`flight.db`), không có server riêng. Hàm chính: `sqlite3_open`, `sqlite3_prepare_v2` (chuẩn bị câu lệnh), `sqlite3_bind_*` (gán tham số, chống SQL injection), `sqlite3_step` (chạy), `sqlite3_finalize` (dọn). Gói cần cài: `libsqlite3-dev` (header và thư viện để biên dịch), `sqlite3` (công cụ dòng lệnh để xem database khi debug, không bắt buộc). Cờ link: `-lsqlite3`. *Ví dụ:* lưu chuyến bay, ghế, đơn, vé; transaction `BEGIN IMMEDIATE` để giữ ghế nguyên tử.

**OpenSSL (`libssl` và `libcrypto`)**
Thư viện mật mã và TLS (Transport Layer Security, giao thức mã hóa kênh truyền). Gồm hai phần:
- `libcrypto`: băm, ký, số ngẫu nhiên. Project dùng cho chữ ký HMAC của VNPAY, băm mật khẩu bằng PBKDF2, sinh token bằng `RAND_bytes`.
- `libssl`: bọc một socket TCP thành kết nối TLS. Project dùng cho HTTPS tới VNPAY và SMTP qua cổng 465 (`SSL_new`, `SSL_set_fd`, `SSL_connect`, `SSL_read`, `SSL_write`).
Gói cần cài: `libssl-dev`. Cờ link: `-lssl -lcrypto`.

**GTK 3 (GIMP Toolkit, `gtk+-3.0`)**
Thư viện C làm giao diện đồ họa: cửa sổ, nút, ô nhập, bảng danh sách. Dựa trên vòng lặp sự kiện (`gtk_main`), nên mọi thao tác giao diện phải chạy ở luồng chính; luồng khác muốn cập nhật giao diện phải nhờ `g_idle_add()`. Cũng có `GtkPrintOperation` để in ra máy in hoặc lưu PDF (dùng cho "in vé"). Gói cần cài: `libgtk-3-dev`. Cờ biên dịch lấy bằng `pkg-config`, vì dài và phụ thuộc máy.

**GLib**
Thư viện tiện ích mà GTK dựa vào: danh sách, bảng băm, chuỗi, vòng lặp sự kiện (`g_idle_add` nằm ở đây). Được cài kèm GTK. Quy ước "transfer full / transfer none" về quyền sở hữu bộ nhớ cũng xuất phát từ GLib.

### Công cụ build

**Trình biên dịch (`gcc`)**
Chương trình biến mã C thành chương trình chạy được. Các cờ dùng trong project: `-Wall -Wextra` (bật cảnh báo), `-g` (thêm thông tin debug), `-fsanitize=address,undefined` hoặc `-fsanitize=thread` (kiểm tra lỗi khi chạy, xem mục 9).

**Header và thư viện (khác nhau chỗ nào)**
File `.h` (header) khai báo hàm để code biên dịch được; file thư viện (`.so`, `.a`) chứa mã thật để link. Gói tên `-dev` trên Ubuntu mang header; thiếu gói này sẽ báo lỗi kiểu `sqlite3.h: No such file or directory`.

**Link (liên kết)**
Bước ghép các file đã biên dịch với thư viện (`-lsqlite3` nghĩa là ghép với `libsqlite3`) thành chương trình chạy được. Thiếu cờ `-l` sẽ báo `undefined reference`.

**GNU Make**
Công cụ build đọc file `Makefile` để biết file nào cần biên dịch lại. Chạy bằng lệnh `make`. Có sẵn trên Ubuntu, không cần cài thêm.

**CMake**
Công cụ tạo ra các file build (Makefile hoặc loại khác) từ file mô tả `CMakeLists.txt`. Mạnh hơn Make ở chỗ tự theo dõi file `.h`, build nhiều cấu hình song song (thường, AddressSanitizer, ThreadSanitizer), có `ctest` để chạy kiểm thử, và hỗ trợ IDE tốt. Gói cần cài: `cmake`.

**pkg-config**
Công cụ hỏi "để dùng thư viện X thì cần cờ biên dịch và link nào?". Ví dụ `pkg-config --cflags --libs gtk+-3.0` in ra danh sách cờ của GTK. Cả Make lẫn CMake đều gọi nó để tìm GTK. Gói cần cài: `pkg-config`.

**Cấu hình build (build type)**
Cách biên dịch cho mục đích khác nhau: bản gỡ lỗi (`-g -O0`, có thể bật sanitizer) và bản phát hành (có tối ưu, không sanitizer).

**ngrok**
Công cụ tạo đường hầm từ một địa chỉ HTTPS công khai về máy của bạn, để VNPAY gọi được vào server đang chạy ở máy cá nhân. Không phải thư viện của project; cài và đăng nhập riêng.

**Valgrind, cppcheck, clang-tidy**
Công cụ phân tích mã. Valgrind chạy chương trình để bắt rò bộ nhớ; cppcheck và clang-tidy đọc mã nguồn để bắt lỗi mà không cần chạy.

### Gói cần cài trên Ubuntu

```bash
sudo apt install build-essential pkg-config cmake libsqlite3-dev sqlite3 libssl-dev libgtk-3-dev
```

`build-essential` kéo theo `gcc`, `g++` và `make`. Valgrind, cppcheck và clang-tidy cài thêm khi cần: `sudo apt install valgrind cppcheck clang-tidy`.

