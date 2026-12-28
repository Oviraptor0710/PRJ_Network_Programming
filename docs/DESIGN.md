# DESIGN.md — Hệ thống thiết kế giao diện (Client GTK)

Quy chuẩn thiết kế thống nhất cho toàn bộ ứng dụng **Đặt vé máy bay** (`client/gtk/`).
Kiến trúc token ngữ nghĩa và quy tắc bố cục lấy cảm hứng từ **Kiwi.com Orbit** (giấy phép MIT — chuyên cho đặt vé máy bay), giữ nguyên bảng màu thương hiệu **Xanh dương – Navy** của hệ thống (tương đồng **Skyscanner Backpack / AeroPulse**).

Mọi màn hình mới hoặc chỉnh sửa giao diện đều bám theo tài liệu này và dùng đúng token `@define-color` trong `client/gtk/assets/style.css`, không viết mã màu rời rạc.

---

## 1. Bảng màu ngữ nghĩa (Design Tokens)

Tất cả được khai báo tập trung ở đầu `client/gtk/assets/style.css`:

### Trung tính (Surface, Border & Ink)
| Token | Giá trị | Vai trò |
|---|---|---|
| `@surface` | `#ffffff` | Nền thẻ nội dung, thanh điều hướng, ô nhập |
| `@canvas` | `#f8fafc` | Nền trang chính, khung phụ `.facts`, `.cabin` |
| `@soft` | `#f1f5f9` | Nền pill trung tính, segmented bar, badge đếm chưa chọn |
| `@line` | `#e2e8f0` | Viền thẻ, đường kẻ ngang, đường xé vé |
| `@line-strong` | `#cbd5e1` | Viền ô nhập, nút `.plain`, trạng thái hover/chưa đọc |
| `@ink` | `#0f172a` | Chữ chính, tiêu đề, mã sân bay, giá tiền |
| `@body` | `#334155` | Chữ thân nút `.plain`, thông tin phụ rõ nét |
| `@muted` | `#64748b` | Chú thích, thời gian, tab chưa chọn, icon trung tính |

### Thương hiệu (Brand)
| Token | Giá trị | Vai trò |
|---|---|---|
| `@blue` | `#2563eb` | Màu nhấn chính: tab đang chọn, viền thẻ đang chọn, chấm chưa đọc, liên kết |
| `@blue-dark` | `#1d4ed8` | Chữ thương hiệu, nút hover, chữ trên nền xanh nhạt |
| `@blue-soft` | `#eff6ff` | Nền hover nhẹ cho danh sách chọn, nút tròn, thanh thông tin `.strip` |
| `@blue-tint` | `#dbeafe` | Nền badge đếm đang chọn, hover nút `.link` |
| `@blue-border` | `#bfdbfe` | Viền phụ cho khung thông tin phương thức thanh toán, chip PNR đang chọn |
| `@indigo` | `#4f46e5` | Điểm cuối gradient cho nút `.primary`, logo và đầu vé điện tử |

### Trạng thái (Semantic)
| Nhóm | Chữ (`@*`) | Nền (`@*-soft`) | Viền (`@*-border`) | Ý nghĩa |
|---|---|---|---|---|
| **Thành công** | `@success` (`#047857`) | `@success-soft` (`#d1fae5`) | — | Đã thanh toán, vé còn hiệu lực, bước đã qua |
| **Cảnh báo / Chờ** | `@warning` (`#b45309`) | `@warning-soft` (`#fef3c7`) | `@warning-border` (`#fde68a`) | Chờ thanh toán, chờ VNPAY xác nhận, đếm ngược, trễ chuyến |
| **Lỗi / Nguy hiểm** | `@critical` (`#dc2626`) | `@critical-soft` (`#fee2e2`) | `@critical-border` (`#fecaca`) | Hết hạn giữ ghế, thanh toán thất bại, nút Hủy vé |

---

## 2. Kiểu chữ (Typography)

- **Phông chữ duy nhất:** `Be Vietnam Pro 10` (nạp qua Fontconfig trong `style.c`).
- **Thang kích thước:**
  - `.headline`: `42px` bold — chỉ dùng cho tiêu đề ảnh bìa trang chủ & đăng nhập.
  - `.page-hero-title`: `28px` bold — tiêu đề đầu trang của các trang con (*Đơn của tôi*, *Thông báo*...).
  - `.airport` / `.total` / `.code`: `28–30px` bold — mã sân bay lớn trên vé, tổng tiền, mã đặt chỗ.
  - `.h1`: `24px` bold — tiêu đề khu vực chính.
  - `.h2` / `.price` / `.clock`: `19–22px` bold — tiêu đề khối, giá vé, giờ bay.
  - Nội dung chính: `14px` (mặc định GTK `10pt`), `.strong` dùng `font-weight: 600`.
  - `.small` / `.caption`: `12px` (`caption` thêm `font-weight: 600; color: @muted`).
- **Quy tắc chữ:** không dùng IN HOA toàn bộ cho nhãn nhỏ; viết câu ngắn, chủ động, rõ hành động (*"Đánh dấu đã đọc"*, *"Xem đơn A8VLCP"*).

---

## 3. Khoảng cách, bo góc và độ nổi (Spacing, Radius, Elevation)

- **Lưới khoảng cách (bội số của 4px):** `4px`, `8px`, `12px`, `16px`, `20px`, `24px`.
  - Khoảng cách nội bộ trong thẻ: `16–20px`; lề trang `.padded`: `24px`.
  - Bề rộng tối đa nội dung (`clamp_new`): `1188px` (trang chủ, Đơn của tôi), `960–1000px` (Thông báo, Thanh toán), `1240px` (Đặt vé).
- **Bo góc theo phân cấp:**
  - `8–10px`: chip nhỏ (`.pnr-chip`, `.airline-logo`, nút ngày lịch).
  - `12px`: nút bấm, ô nhập, pill trạng thái, ô icon.
  - `16px`: thẻ nội dung (`.card`, `.booking-item`, `.notif-card`, thẻ điểm đến).
  - `20–24px`: khung nổi bật cấp trang (`.detail-banner`, `.ticket`, `.search-card`).
- **3 mức đổ bóng (Elevation):**
  - **Nghỉ (Flat/Resting):** `0 1px 2px rgba(15,23,42,0.04)` — thẻ mặc định.
  - **Nổi / Đang chọn (Raised):** `0 6px 18px rgba(15,23,42,0.08)` — thẻ đang chọn, vé điện tử, hộp thanh toán.
  - **Nổi trên ảnh (Overlay):** `0 18px 40px rgba(15,23,42,0.28)` — khung tìm kiếm `.search-card`.

---

## 4. Quy tắc thành phần (Component Rules — Kiềm chế màu nền)

1. **Thẻ đang chọn (Selected Card):** giữ nền **trắng `@surface`**, nhấn bằng **viền `2px solid @blue` + bóng Raised**. Không dùng vạch màu dày bên trái hay phủ nền xanh nhạt toàn thẻ.
2. **Thông báo chưa đọc (Unread Row):** giữ nền **trắng `@surface`**, viền `@line-strong` + bóng nhẹ; phân biệt bằng **tiêu đề đậm + chấm tròn xanh `.unread-dot`**.
3. **Đầu trang (Page Header):**
   - Trang gốc có ảnh bìa (`.hero`, `.page-hero`): dùng **lớp phủ tối trung tính** (`rgba(2,6,23,...)`), không pha gradient tím lên ảnh chụp thật; nút quay lại dùng `.hero-btn`.
   - Trang nền sáng (Đặt vé, Thanh toán, Quản trị): dùng `page_back()`, nút kiểu `.back-btn`.
   - **Nút quay lại luôn ở một chỗ:** góc trên bên trái cửa sổ, thẳng logo (`24px` từ mép trái, `20px` dưới thanh điều hướng), một hàng riêng phía trên tên trang. Không đặt cạnh tên trang hay giữa trang. Trang chủ không có nút này.
   - **Về trang chủ:** bấm logo, hoặc bấm *Tìm chuyến bay* khi đang ở trang kết quả.
4. **Thanh lọc (Filter Tabs):** dùng **tab gạch chân mảnh** `.filter-bar` trải ngang theo đường kẻ `@line`, mục đang chọn đổi chữ sang `@ink` và gạch chân `2px solid @blue` (không bọc thêm khung trắng lồng ngoài).
5. **Phân cấp nút:** mỗi thẻ chỉ có tối đa **1 nút `.primary`** (hành động chính như *Thanh toán*, *Tìm chuyến bay*); hành động phụ dùng `.plain` hoặc `.link`; hành động phá hủy (*Hủy vé*) dùng `.danger`. Nút xóa nhỏ trên đầu thẻ (*Xóa* hành khách) dùng `.remove`: chữ xám, di chuột mới hiện nền đỏ nhạt.
6. **Trạng thái trống (Empty State):** luôn có biểu tượng Phosphor Duotone (`48px`), tiêu đề rõ ràng, gợi ý ngắn và **1 nút hành động tiếp theo** (ví dụ *Tìm chuyến bay mới* hoặc *Xem tất cả thông báo*).
7. **Hộp thoại (Dialog):** luôn tạo bằng `dialog_new()` và `confirm()`, không dùng `gtk_message_dialog_new` (biểu tượng và khung của hệ thống lệch với giao diện).
   - Tiêu đề nêu đúng việc (*Hủy vé 0785…?*), nút ghi đúng hành động (*Hủy vé*), không ghi *Đồng ý*. Nút phụ bên trái, nút chính bên phải.
   - Việc không hoàn tác được: nút `.danger-fill`, phím Enter là *Quay lại*.
   - Dùng cho việc ngắn một bước (sửa liên hệ, xác nhận). Việc nhiều bước hoặc nhiều ô nhập thì làm thành trang. Nhập sai thì báo ngay trong hộp thoại và giữ nguyên chữ đã gõ.

---

## 5. Biểu tượng và hình ảnh

- **Biểu tượng (`client/gtk/assets/icons/`):** dùng thống nhất 1 bộ **Phosphor Icons** (MIT):
  - **Regular / Fill** cho thanh điều hướng, nút bấm, ô nhập (`16–20px`).
  - **Duotone** cho thông báo (`28px`), trạng thái thanh toán (`40px`) và trạng thái trống (`48px`).
  - Luôn nạp qua `svg_icon()` / `svg_icon_set()` để render ở độ phân giải **HiDPI 2x** (`scale = 2`).
- **Logo hãng bay (`client/gtk/assets/airlines/`):** dùng vector `.svg` (hoặc PNG gốc đã cắt sát viền) qua `airline_badge()` với HiDPI 2x, nằm trong khung trắng `.airline-logo` cố định. Hãng chưa có logo (Bamboo Airways, Sun PhuQuoc Airways) hiện mã hãng trên nền màu.
- **Ảnh địa danh (`city-*.jpg`):** có cho 10 trong 22 sân bay (`960px`, JPEG), sân bay khác dùng ảnh bìa chung, luôn có lớp phủ tối phía dưới để chữ trắng đạt độ tương phản cao.

---

## 6. Lưu ý giới hạn của GTK 3 CSS

GTK 3 không hỗ trợ `gap`, `transform`, `text-transform`, `backdrop-filter`, `display: grid` hay `:focus-visible`.
- Khoảng cách giữa các phần tử dùng tham số `spacing` của `GtkBox` / `GtkGrid`.
- Bo viền focus dùng `-gtk-outline-radius` bằng `border-radius - 1px`.
- Tắt `outline: none` cho các nút tab điều hướng/lọc (`.nav`, `.filter-tab`, `.booking-item`) đã có dấu hiệu trạng thái rõ ràng để tránh khung vuông xanh khi bấm chuột.
