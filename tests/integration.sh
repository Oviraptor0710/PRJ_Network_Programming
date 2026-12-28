#!/usr/bin/env bash
# Kiểm thử tích hợp nhiều client (docs/project-plan.md commit #18 và #31): chạy server thật và nhiều client dòng lệnh
# qua socket, cùng một database mẫu. Phủ: đăng ký/đăng nhập, nhiều client tranh một ghế,
# thanh toán qua IPN (đúng, lặp, sai chữ ký, đơn của người khác), tin PUSH, vé và email, hủy vé và yêu cầu hoàn tiền, báo đổi giờ bay,
# khách tự hủy đơn chưa trả tiền.
#
#   bash tests/integration.sh          chạy với build/server
#   bash tests/integration.sh --tsan   chạy với build/server_tsan (ThreadSanitizer) và báo cả cảnh báo race
#
# Cần: gcc, sqlite3, curl, openssl. Chạy từ thư mục gốc của dự án. VNPAY được giả bằng cách tự ký IPN bằng khóa thử.

set -u
cd "$(dirname "$0")/.."

MODE=normal
[ "${1:-}" = "--tsan" ] && MODE=tsan

WORK=build/integration
SECRET=test-secret
TMN=TESTCODE
PORT=$((20000 + RANDOM % 10000))
HTTP_PORT=$((PORT + 1))
PASS=0
FAIL=0
SERVER_PID=
declare -A FDS

pass() { PASS=$((PASS + 1)); echo "  ok   $1"; }
fail() { FAIL=$((FAIL + 1)); echo "  FAIL $1"; }
check() { if eval "$2"; then pass "$1"; else fail "$1 ($2)"; fi; }

cleanup() {
    for name in "${!FDS[@]}"; do eval "exec ${FDS[$name]}>&-" 2>/dev/null; done
    [ -n "$SERVER_PID" ] && kill "$SERVER_PID" 2>/dev/null
    wait 2>/dev/null
}
trap cleanup EXIT

db() { sqlite3 -cmd ".timeout 5000" "$WORK/flight.db" "$1"; }

# ---------- Chuẩn bị ----------

if [ "$MODE" = tsan ]; then
    make tsan >/dev/null 2>&1 || { echo "make tsan lỗi"; exit 1; }
    # Nhân Linux mới (kể cả WSL2) đặt vùng nhớ ngẫu nhiên làm ThreadSanitizer thoát với "unexpected memory mapping":
    # tắt ASLR cho riêng tiến trình server bằng setarch -R
    SERVER="setarch $(uname -m) -R build/server_tsan"
else
    make build/server >/dev/null 2>&1 || { echo "make build/server lỗi"; exit 1; }
    SERVER=build/server
fi
make build/client >/dev/null 2>&1 || { echo "make build/client lỗi"; exit 1; }
rm -rf "${WORK:?}"
mkdir -p "$WORK"
cat db/schema.sql db/seed.sql | sqlite3 "$WORK/flight.db" >/dev/null || { echo "tạo database lỗi"; exit 1; }

export DB_PATH="$WORK/flight.db" LOG_FILE="$WORK/server.log" HTTP_PORT
# Cổng SMTP đóng: thư không gửi được nhưng nằm trong email_outbox, mã xác thực đọc từ đó
export SMTP_HOST=127.0.0.1 SMTP_PORT=1 SMTP_FROM=noreply@x.vn
export VNPAY_TMN_CODE=$TMN VNPAY_HASH_SECRET=$SECRET VNPAY_RETURN_URL="http://localhost:$HTTP_PORT/vnpay/return"
export VNPAY_REFUND_URL="http://127.0.0.1:1/refund" VNPAY_QUERY_URL="http://127.0.0.1:1/query"   # cổng đóng: lỗi mạng ngay
export TSAN_OPTIONS="log_path=$WORK/tsan halt_on_error=0"
$SERVER $PORT >"$WORK/server.out" 2>&1 &
SERVER_PID=$!
for _ in $(seq 1 50); do
    grep -q "Server chạy ở cổng" "$WORK/server.log" 2>/dev/null && break
    sleep 0.2
done

# ---------- Công cụ client ----------

# start NAME: chạy một client nền; gửi lệnh bằng `say NAME "lệnh"`, đầu ra ở $WORK/NAME.out
start() {
    local name=$1
    rm -f "${WORK:?}/${name:?}.fifo"
    mkfifo "$WORK/$name.fifo"
    build/client 127.0.0.1 $PORT <"$WORK/$name.fifo" >"$WORK/$name.out" 2>&1 &
    exec {fd}>"$WORK/$name.fifo"
    FDS[$name]=$fd
}
say() { echo "$2" >&"${FDS[$1]}"; }
# until_match NAME REGEX [giây]: chờ đến khi đầu ra của client khớp; trả 1 nếu quá hạn
until_match() {
    local name=$1 pattern=$2 limit=${3:-10}
    for _ in $(seq 1 $((limit * 10))); do
        grep -qE "$pattern" "$WORK/$name.out" && return 0
        sleep 0.1
    done
    return 1
}
# Client ngắn: đọc lệnh từ stdin rồi thoát
oneshot() { build/client 127.0.0.1 $PORT 2>&1; }

# signed_query TXN_REF SỐ_TIỀN_VND MÃ_PHẢN_HỒI TRẠNG_THÁI [bad: ký sai]: tham số đã ký như VNPAY gửi
signed_query() {
    local ref=$1 amount=$(($2 * 100)) code=$3 status=$4 bad=${5:-}
    local signed="vnp_Amount=$amount&vnp_BankCode=NCB&vnp_CardType=ATM&vnp_OrderInfo=Thanh+toan&vnp_PayDate=20261222101010&vnp_ResponseCode=$code&vnp_TmnCode=$TMN&vnp_TransactionNo=14000001&vnp_TransactionStatus=$status&vnp_TxnRef=$ref"
    local hash
    hash=$(printf %s "$signed" | openssl dgst -sha512 -hmac "$SECRET" | awk '{print $NF}')
    [ -n "$bad" ] && hash="$(printf %s "${hash:0:1}" | tr '0-9a-f' '1-9a-f0')${hash:1}"
    echo "$signed&vnp_SecureHash=$hash&vnp_SecureHashType=HmacSHA512"
}
ipn() { curl -s "http://127.0.0.1:$HTTP_PORT/vnpay/ipn?$(signed_query "$@")"; }
browser_return() { curl -s "http://127.0.0.1:$HTTP_PORT/vnpay/return?$(signed_query "$@")"; }

echo "== Chế độ: $MODE (TCP $PORT, HTTP $HTTP_PORT)"

# ---------- 0. Byte rỗng trong dòng ----------
echo "-- Byte rỗng"
# Gửi thẳng qua socket vì client dòng lệnh không gửi được byte 0; QUIT ở cuối để server đóng kết nối và cat dừng
exec {RAW_FD}<>"/dev/tcp/127.0.0.1/$PORT"
printf 'HELLO|1|1|test\nPING|2\0rac\nPING|3%%00rac\nPING|4\nQUIT|5\n' >&"$RAW_FD"
OUT=$(timeout 5 cat <&"$RAW_FD")
exec {RAW_FD}>&-
check "byte 0 thô và %00 đều bị từ chối (300)" '[ "$(echo "$OUT" | grep -c "^RES|0|300|")" = 2 ]'
check "dòng có byte 0 không bị xử lý như lệnh đã cắt cụt" '! echo "$OUT" | grep -qE "^RES\|[23]\|"'
check "kết nối vẫn dùng được sau dòng lỗi" 'echo "$OUT" | grep -q "^RES|4|100|PONG|"'

# ---------- 1. Tài khoản ----------
echo "-- Tài khoản"
# email_code EMAIL: mã 6 chữ số trong thư mới nhất gửi tới email đó
email_code() { db "SELECT substr(body, instr(body, 'email: ') + 7, 6) FROM email_outbox WHERE to_email='$1' ORDER BY id DESC LIMIT 1"; }
OUT=$(printf 'REGISTER nguoi1 u1@x.vn matkhau123 - 000000\nVERIFY_EMAIL u1@x.vn\nVERIFY_EMAIL khac@x.vn\nVERIFY_EMAIL u2@x.vn\nVERIFY_EMAIL ad@x.vn\nVERIFY_EMAIL u8@x.vn\nquit\n' | oneshot)
check "chưa xác thực email thì không đăng ký được (206)" 'echo "$OUT" | grep -q "^ERR 206"'
check "mã xác thực được gửi tới từng email" '[ "$(db "SELECT COUNT(DISTINCT to_email) FROM email_outbox")" -eq 5 ]'
OUT=$(printf 'REGISTER nguoi1 u1@x.vn matkhau123 - %s\nREGISTER nguoi1 khac@x.vn matkhau123 - %s\nREGISTER nguoi2 u2@x.vn matkhau123 - %s\nREGISTER quantri ad@x.vn matkhau123 - %s\nLOGIN nguoi1 saimatkhau\nquit\n' \
    "$(email_code u1@x.vn)" "$(email_code khac@x.vn)" "$(email_code u2@x.vn)" "$(email_code ad@x.vn)" | oneshot)
check "đăng ký thành công" 'echo "$OUT" | grep -q "^OK  100 OK : 1$"'
check "đăng ký trùng bị từ chối (201)" 'echo "$OUT" | grep -q "^ERR 201"'
check "sai mật khẩu bị từ chối (203)" 'echo "$OUT" | grep -q "^ERR 203"'
check "email đã có tài khoản không xin được mã (202)" 'printf "VERIFY_EMAIL u1@x.vn\nquit\n" | oneshot | grep -q "^ERR 202"'
# Đã xin mã ở trên chưa đầy 60 giây nên lệnh register không gửi thư mới, mã cũ vẫn dùng được
check "register hỏi lại khi gõ nhầm mã" 'printf "register\nnguoi8\nu8@x.vn\n\nmatkhau123\nmatkhau123\nsaimaa\n%s\nLOGIN nguoi8 matkhau123\nquit\n" "$(email_code u8@x.vn)" | oneshot | grep -q "^OK  100 OK : .*nguoi8"'
check "đổi email phải có mã (206)" 'printf "LOGIN nguoi8 matkhau123\nUPDATE_PROFILE moi8@x.vn||||||\nquit\n" | oneshot | grep -q "^ERR 206"'
check "quên mật khẩu gửi mã tới email" 'printf "FORGOT_PASSWORD u1@x.vn\nquit\n" | oneshot | grep -q "^OK  100" && [ "$(db "SELECT COUNT(*) FROM email_outbox WHERE subject LIKE \"%mật khẩu%\"")" -eq 1 ]'
check "đặt lại mật khẩu với mã sai (206)" 'printf "RESET_PASSWORD u1@x.vn 000000 matkhaumoi\nquit\n" | oneshot | grep -q "^ERR 206"'
check "đăng ký hỏi mật khẩu hai lần" 'printf "register\nnguoi9\nu9@x.vn\n\nmatkhau123\nmatkhau124\nquit\n" | oneshot | grep -q "không giống nhau"'
check "lệnh cần đăng nhập bị chặn trước khi LOGIN (305)" 'printf "BOOKINGS\nquit\n" | oneshot | grep -q "^ERR 305"'
check "PROFILE, UPDATE_PROFILE, CHANGE_PASSWORD qua socket" '
    OUT_P=$(printf "LOGIN nguoi1 matkhau123\nPROFILE\nUPDATE_PROFILE u1@x.vn|0911222333|MR|Nguyen Van Mot|2000-01-01|001204000111|\nPROFILE\nCHANGE_PASSWORD matkhau123 matkhaumoi9\nLOGOUT\nLOGIN nguoi1 matkhaumoi9\nCHANGE_PASSWORD matkhaumoi9 matkhau123\nQUIT\n" | oneshot)
    echo "$OUT_P" | grep -q "0911222333 | MR | Nguyen Van Mot | 2000-01-01 | 001204000111" &&
    [ "$(echo "$OUT_P" | grep -c "^OK  100 OK")" -ge 8 ]
'
check "log server không chứa mật khẩu đổi và số giấy tờ hồ sơ" '! grep -qE "matkhaumoi9|001204000111" "$WORK/server.log"'
check "log server che mã xác thực" '! grep "RECV REGISTER" "$WORK/server.log" | grep -qv "|\*\*\*$"'
db "UPDATE users SET is_admin = 1 WHERE username = 'quantri'"

# ---------- 2. Tìm kiếm và so sánh ----------
echo "-- Tìm kiếm"
# Chuyến bay sau ít nhất 3 ngày để vé phổ thông còn được hủy (cần còn >= 24 giờ trước giờ bay)
FLIGHT=$(db "SELECT id FROM flights WHERE origin='HAN' AND destination='SGN' AND airline_code='VJ' AND depart_at > strftime('%s','now') + 259200 ORDER BY depart_at LIMIT 1")
DAY=$(db "SELECT date(depart_at, 'unixepoch', '+7 hours') FROM flights WHERE id = $FLIGHT")
OUT=$(printf "SEARCH HAN SGN $DAY - 1 ECONOMY PRICE -\nCOMPARE HAN SGN $DAY 1 ECONOMY\nquit\n" | oneshot)
check "tìm kiếm trả nhiều chuyến" 'echo "$OUT" | grep -qE "^OK  101 OK : [1-9]"'
check "so sánh có đủ ba hãng" '[ "$(echo "$OUT" | grep -cE "^  (VN|VJ|VU) \|")" -ge 3 ]'

# ---------- 3. Nhiều client tranh một ghế ----------
echo "-- Tranh ghế"
start r1
start r2
say r1 "LOGIN nguoi1 matkhau123"
say r2 "LOGIN nguoi2 matkhau123"
until_match r1 "^OK  100 OK : 1 \| nguoi1" && until_match r2 "^OK  100 OK : 2 \| nguoi2"
check "hai client đăng nhập đồng thời" '[ $? -eq 0 ]'
check "LOGIN trả email tài khoản để client điền sẵn" 'grep -q "^OK  100 OK : 1 | nguoi1 | 0 | .* | u1@x.vn" "$WORK/r1.out"'
# Thông tin hành khách sai hoặc thiếu: bị từ chối, không giữ ghế
say r1 "BOOK ECONOMY|u1@x.vn||$FLIGHT||1|MR|Khach Mot|2000-01-01|001204000111|10A|"
say r1 "BOOK ECONOMY|u1@x.vn|0912345678|$FLIGHT||1||Khach Mot|2000-01-01|001204000111|10A|"
say r1 "BOOK ECONOMY|u1@x.vn|0912345678|$FLIGHT||1|MR|Khach Mot||001204000111|10A|"
say r1 "BOOK ECONOMY|u1@x.vn|0912345678|$FLIGHT||1|MR|Khach Mot|2999-01-01|001204000111|10A|"
sleep 1
check "thiếu điện thoại, danh xưng, ngày sinh hoặc ngày sinh ở tương lai bị từ chối (200)" '[ "$(grep -c "^ERR 200" "$WORK/r1.out")" -eq 4 ]'
# Cùng lúc đặt ghế 10A của một chuyến
say r1 "BOOK ECONOMY|u1@x.vn|0912345678|$FLIGHT||1|MR|Khach Mot|2000-01-01|001204000111|10A|"
say r2 "BOOK ECONOMY|u2@x.vn|0912345678|$FLIGHT||1|MR|Khach Hai|2000-01-01|001204000222|10A|"
sleep 1.5
WON=$(cat "$WORK"/r1.out "$WORK"/r2.out | grep -c "^OK  101 OK : 1 |")
LOST=$(cat "$WORK"/r1.out "$WORK"/r2.out | grep -c "^ERR 220")
check "đúng một client giữ được ghế" '[ "$WON" -eq 1 ]'
check "client còn lại nhận 220 (ghế đã có người)" '[ "$LOST" -eq 1 ]'
check "database chỉ có một ghế 10A bị giữ" '[ "$(db "SELECT COUNT(*) FROM seats WHERE flight_id=$FLIGHT AND seat_no=\"10A\" AND status=\"HELD\"")" -eq 1 ]'

check "database lưu điện thoại, danh xưng và ngày sinh" '[ "$(db "SELECT b.contact_phone || p.title || p.birth_date FROM bookings b JOIN passengers p ON p.booking_id = b.id")" = 0912345678MR2000-01-01 ]'

# ---------- 4. Thanh toán qua IPN ----------
echo "-- Thanh toán"
if grep -q "^OK  101 OK : 1 |" "$WORK/r1.out"; then BUYER=r1 LOSER=r2; else BUYER=r2 LOSER=r1; fi
ORDER=$(db "SELECT id FROM orders ORDER BY id LIMIT 1")
say $LOSER "PAY $ORDER"
check "không trả được đơn của người khác (223)" 'until_match $LOSER "^ERR 223" 5'
check "đơn vẫn HOLD" '[ "$(db "SELECT status FROM orders WHERE id=$ORDER")" = HOLD ]'
BOOKING=$(db "SELECT b.code FROM bookings b JOIN orders o ON o.booking_id=b.id WHERE o.id=$ORDER")
say $LOSER "UPDATE_CONTACT $BOOKING hack@x.vn 0999888777"
check "không sửa được liên hệ đặt chỗ của người khác (240)" 'until_match $LOSER "^ERR 240" 5'
say $BUYER "UPDATE_CONTACT $BOOKING buyer.new@x.vn 0988777666"
check "chủ đặt chỗ cập nhật liên hệ thành công" 'until_match $BUYER "^OK  100 OK$" 5 && [ "$(db "SELECT contact_email || \"|\" || contact_phone FROM bookings WHERE code=\"$BOOKING\"")" = "buyer.new@x.vn|0988777666" ]'
say $BUYER "PAY $ORDER"
check "PAY trả link VNPAY có chữ ký" 'until_match $BUYER "vnp_TxnRef=.*vnp_SecureHash=" 5'
TXN=$(db "SELECT txn_ref FROM payments WHERE order_id=$ORDER")
AMOUNT=$(db "SELECT amount FROM orders WHERE id=$ORDER")
check "đơn sang PENDING_PAYMENT" '[ "$(db "SELECT status FROM orders WHERE id=$ORDER")" = PENDING_PAYMENT ]'
check "log server không chứa link thanh toán" '! grep -q "vnp_SecureHash" "$WORK/server.log"'
check "IPN sai chữ ký bị từ chối (97)" 'ipn "$TXN" "$AMOUNT" 00 00 bad | grep -q "\"RspCode\":\"97\""'
check "IPN sai số tiền (04)" 'ipn "$TXN" $((AMOUNT + 1)) 00 00 | grep -q "\"RspCode\":\"04\""'
check "đơn vẫn chưa PAID sau IPN sai" '[ "$(db "SELECT status FROM orders WHERE id=$ORDER")" = PENDING_PAYMENT ]'
check "Return URL không tin trang thiếu chữ ký" 'curl -s "http://127.0.0.1:$HTTP_PORT/vnpay/return?vnp_ResponseCode=00" | grep -q "Không xác minh"'
check "Return URL đúng chữ ký" 'browser_return "$TXN" "$AMOUNT" 00 00 | grep -q "Đã nhận thanh toán"'
check "Return chỉ đưa đơn sang VERIFYING, chưa cấp vé" '[ "$(db "SELECT status || (SELECT COUNT(*) FROM tickets) FROM orders WHERE id=$ORDER")" = VERIFYING0 ]'
say $BUYER "PAY $ORDER"
check "PAY khi đang xác minh bị từ chối (225)" 'until_match $BUYER "^ERR 225" 5'
check "IPN đúng được xác nhận (00)" 'ipn "$TXN" "$AMOUNT" 00 00 | grep -q "\"RspCode\":\"00\""'
check "đơn sang PAID" '[ "$(db "SELECT status FROM orders WHERE id=$ORDER")" = PAID ]'
check "IPN lặp trả 02" 'ipn "$TXN" "$AMOUNT" 00 00 | grep -q "\"RspCode\":\"02\""'
check "client online nhận PUSH TICKET ngay" 'until_match $BUYER "^<< PUSH TICKET:" 5'
check "client online nhận PUSH ORDER PAID" 'until_match $BUYER "^<< PUSH ORDER: .*PAID" 5'
check "chỉ một vé được cấp dù IPN lặp" '[ "$(db "SELECT COUNT(*) FROM tickets")" -eq 1 ]'
check "ghế thành SOLD" '[ "$(db "SELECT COUNT(*) FROM seats WHERE status=\"SOLD\"")" -eq 1 ]'
check "email vé nằm trong hàng đợi" '[ "$(db "SELECT COUNT(*) FROM email_outbox WHERE subject NOT LIKE \"Mã %\"")" -eq 1 ]'

# ---------- 5. Vé, hủy vé và hoàn tiền ----------
echo "-- Quản lý vé"
TICKET=$(db "SELECT ticket_no FROM tickets LIMIT 1")
say $BUYER "LIST_TICKETS $BOOKING"
until_match $BUYER "$TICKET" 5
check "LIST_TICKETS liệt kê vé ISSUED" 'grep -q "$TICKET.*ISSUED" "$WORK/$BUYER.out"'
say $BUYER "EXPORT $TICKET $WORK/ve.html"
until_match $BUYER "Đã ghi vé ra" 5
check "xuất vé ra HTML có số vé" 'grep -q "$TICKET" "$WORK/ve.html"'
say $BUYER "CANCEL_QUOTE $TICKET"
until_match $BUYER "^OK  100 OK : 500000" 5
check "báo giá hủy: phí 500.000 đ" 'grep -q "^OK  100 OK : 500000" "$WORK/$BUYER.out"'
say $BUYER "CANCEL_TICKET $TICKET"
check "hủy vé: CANCEL_REQUESTED" 'until_match $BUYER "^OK  100 OK : CANCEL_REQUESTED" 5'
check "ghế được nhả ngay" '[ "$(db "SELECT COUNT(*) FROM seats WHERE status=\"SOLD\"")" -eq 0 ]'
sleep 7   # việc nền hoàn tiền chạy mỗi 5 giây; VNPAY (cổng đóng) lỗi mạng nên yêu cầu ở lại hàng đợi
check "yêu cầu hoàn tiền còn REQUESTED khi VNPAY không trả lời" '[ "$(db "SELECT status FROM refunds LIMIT 1")" = REQUESTED ]'
check "vé quay lại CANCEL_REQUESTED, không kẹt ở REFUNDING" '[ "$(db "SELECT status FROM tickets LIMIT 1")" = CANCEL_REQUESTED ]'

# ---------- 6. Hãng đổi lịch bay -> PUSH|FLIGHT ----------
echo "-- Thông báo chuyến bay"
FLIGHT2=$(db "SELECT id FROM flights WHERE origin='SGN' AND destination='DAD' ORDER BY depart_at LIMIT 1 OFFSET 3")
start admin
say admin "LOGIN quantri matkhau123"
until_match admin "^OK  100 OK : 3 \| quantri \| 1"
LAST_ORDER=$(db "SELECT MAX(id) FROM orders")
say $BUYER "BOOK ECONOMY|u1@x.vn|0912345678|$FLIGHT2||1|MR|Khach Ba|2000-01-01|001204000333||"
# Chờ đơn mới trong database: đầu ra của client đã có sẵn dòng "OK 101" của lần đặt trước nên không dùng để chờ được
for _ in $(seq 1 50); do
    ORDER2=$(db "SELECT MAX(id) FROM orders")
    [ "$ORDER2" -gt "$LAST_ORDER" ] && break
    sleep 0.1
done
say $BUYER "PAY $ORDER2"
sleep 1
ipn "$(db "SELECT txn_ref FROM payments WHERE order_id=$ORDER2")" "$(db "SELECT amount FROM orders WHERE id=$ORDER2")" 00 00 >/dev/null
sleep 1
NEWTIME=$(db "SELECT depart_at + 14400 FROM flights WHERE id=$FLIGHT2")
say admin "SET_FLIGHT_STATUS $FLIGHT2|DELAY|$NEWTIME|Thoi tiet xau"
check "người có vé nhận PUSH FLIGHT khi online" 'until_match $BUYER "^<< PUSH FLIGHT:" 5'
say $BUYER "SET_FLIGHT_STATUS $FLIGHT2|CANCEL||x"
check "người thường không dùng được lệnh điều hành bay (306)" 'until_match $BUYER "^ERR 306" 5'
check "thông báo FLIGHT được lưu cho người offline" '[ "$(db "SELECT COUNT(*) FROM notifications WHERE kind=\"FLIGHT\"")" -ge 1 ]'

# Đổi lên hạng thương gia luôn phải trả thêm chênh lệch giá, kể cả khi hãng đổi giờ nên miễn phí đổi
TICKET2=$(db "SELECT t.ticket_no FROM tickets t JOIN order_items i ON i.id = t.order_item_id WHERE i.order_id=$ORDER2")
FLIGHT3=$(db "SELECT id FROM flights WHERE origin='SGN' AND destination='DAD' AND depart_at > strftime('%s','now') + 259200 AND id <> $FLIGHT2 ORDER BY depart_at LIMIT 1")
say $BUYER "CHANGE_TICKET $TICKET2|$FLIGHT3|BUSINESS|"
check "đổi vé phải trả thêm tiền nhận 102 kèm order id" 'until_match $BUYER "^OK  102 PAYMENT_REQUIRED : [0-9]+ \|" 5'
check "đơn CHANGE chờ thanh toán, vé cũ giữ nguyên" '[ "$(db "SELECT o.kind || o.status || t.status FROM orders o, tickets t WHERE o.id = (SELECT MAX(id) FROM orders) AND t.ticket_no = \"$TICKET2\"")" = CHANGEHOLDISSUED ]'

# ---------- 7. Khách tự hủy đơn chưa trả tiền ----------
echo "-- Hủy giữ ghế"
CHANGE_ORDER=$(db "SELECT MAX(id) FROM orders")
say $LOSER "CANCEL_ORDER $CHANGE_ORDER"
check "không hủy được đơn của người khác" '! until_match $LOSER "^OK  100 OK$" 2 && [ "$(db "SELECT status FROM orders WHERE id=$CHANGE_ORDER")" = HOLD ]'
say $BUYER "CANCEL_ORDER $CHANGE_ORDER"
sleep 1
check "hủy đơn đổi vé: đơn đóng, vé cũ giữ nguyên" '[ "$(db "SELECT o.status || t.status FROM orders o, tickets t WHERE o.id = $CHANGE_ORDER AND t.ticket_no = \"$TICKET2\"")" = EXPIREDISSUED ]'
check "hủy đơn đổi vé: không còn ghế nào bị giữ" '[ "$(db "SELECT COUNT(*) FROM seats WHERE status=\"HELD\"")" -eq 0 ]'
say $BUYER "BOOK ECONOMY|u1@x.vn|0912345678|$FLIGHT3||1|MR|Khach Ba|2000-01-01|001204000333||"
for _ in $(seq 1 50); do
    ORDER3=$(db "SELECT MAX(id) FROM orders")
    [ "$ORDER3" -gt "$CHANGE_ORDER" ] && break
    sleep 0.1
done
say $BUYER "PAY $ORDER3"
sleep 1
say $BUYER "CANCEL_ORDER $ORDER3"
sleep 1
check "hủy đơn đã có link: nhả ghế, còn hỏi VNPAY" '[ "$(db "SELECT status || (verify_deadline > hold_expires_at) || (SELECT COUNT(*) FROM seats WHERE status=\"HELD\") FROM orders WHERE id=$ORDER3")" = EXPIRED10 ]'
TICKET_COUNT=$(db "SELECT COUNT(*) FROM tickets")
ipn "$(db "SELECT txn_ref FROM payments WHERE order_id=$ORDER3")" "$(db "SELECT amount FROM orders WHERE id=$ORDER3")" 00 00 >/dev/null
sleep 1
check "trả tiền sau khi hủy: không cấp vé, tạo yêu cầu hoàn tiền" '[ "$(db "SELECT ((SELECT COUNT(*) FROM tickets) - $TICKET_COUNT) || \"|\" || COUNT(*) FROM refunds WHERE reason=\"LATE_PAYMENT\"")" = "0|1" ]'

# ---------- 8. Kết quả ----------
for name in "${!FDS[@]}"; do say "$name" "QUIT"; done
sleep 0.5
echo
if [ "$MODE" = tsan ]; then
    if grep -l "WARNING: ThreadSanitizer" "$WORK"/tsan.* >/dev/null 2>&1; then
        fail "ThreadSanitizer báo race (xem $WORK/tsan.*)"
    else
        pass "ThreadSanitizer không báo cảnh báo nào"
    fi
fi
check "server vẫn sống sau toàn bộ kịch bản" 'kill -0 $SERVER_PID 2>/dev/null'
echo "Kết quả: $PASS đạt, $FAIL lỗi"
[ "$FAIL" -eq 0 ]
