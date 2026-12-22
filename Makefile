CC = gcc
CFLAGS = -std=gnu11 -Wall -Wextra -Wpedantic -Wshadow -g -O0 -pthread -Icommon -Iserver -Iserver/core -Iserver/modules/auth -Iserver/modules/flight -Iserver/modules/booking -Iserver/modules/payment -Iserver/modules/notify -Iserver/modules/push -Iserver/modules/admin -Iserver/modules/mailer
LDLIBS = -lsqlite3 -lssl -lcrypto

SRC = server/main.c server/client.c server/core/config.c server/core/dispatch.c server/core/log.c server/core/net.c server/core/db.c server/core/https.c server/core/scheduler.c server/core/tls_conn.c server/core/http.c server/core/discovery.c server/modules/auth/auth.c server/modules/flight/flight.c server/modules/booking/booking_create.c server/modules/booking/booking_expire.c server/modules/booking/booking_manage.c server/modules/booking/booking_order.c server/modules/booking/booking_paid.c server/modules/payment/payment.c server/modules/payment/payment_query.c server/modules/payment/payment_reconcile.c server/modules/payment/payment_ipn.c server/modules/payment/payment_refund.c server/modules/mailer/mailer.c server/modules/mailer/mailer_outbox.c server/modules/notify/notify.c server/modules/push/push.c server/modules/admin/admin.c common/framer.c common/codec.c
HDR = common/codec.h common/framer.h common/protocol.h common/size_limits.h common/status.h server/core/config.h server/core/dispatch.h server/core/log.h server/core/net.h server/core/db.h server/core/https.h server/core/scheduler.h server/core/tls_conn.h server/core/http.h server/core/discovery.h server/modules/auth/auth.h server/modules/flight/flight.h server/modules/booking/booking.h server/modules/booking/booking_internal.h server/modules/payment/payment.h server/modules/payment/payment_internal.h server/modules/notify/notify.h server/modules/push/push.h server/modules/admin/admin.h server/modules/mailer/mailer.h

build/server: $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(CFLAGS) $(SRC) -o build/server $(LDLIBS)

tsan: $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(CFLAGS) -fsanitize=thread $(SRC) -o build/server_tsan $(LDLIBS)

CLIENT_CORE = client/client_core/client_core.c client/client_core/client_discovery.c client/client_core/client_format.c common/codec.c common/framer.c
CLIENT_CFLAGS = -std=gnu11 -Wall -Wextra -Wpedantic -Wshadow -g -O0 -pthread -Icommon -Iclient/client_core

CLIENT_CORE = client/client_core/client_core.c client/client_core/client_discovery.c client/client_core/client_format.c common/codec.c common/framer.c
CLIENT_CFLAGS = -std=gnu11 -Wall -Wextra -Wpedantic -Wshadow -g -O0 -pthread -Icommon -Iclient/client_core

# Client dòng lệnh (dùng client_core, cùng lõi với client GTK)
build/client: client/cli/main.c $(CLIENT_CORE) client/client_core/client_core.h
	mkdir -p build
	$(CC) $(CLIENT_CFLAGS) client/cli/main.c $(CLIENT_CORE) -o build/client

# Client GTK 3 (cần libgtk-3-dev; xem README)
GTK_SRC = client/gtk/main.c client/gtk/util.c client/gtk/login.c client/gtk/search.c client/gtk/tickets.c client/gtk/notify.c client/gtk/admin.c

build/client_gtk: $(GTK_SRC) client/gtk/app.h $(CLIENT_CORE) client/client_core/client_core.h
	mkdir -p build
	$(CC) $(CLIENT_CFLAGS) $(GTK_SRC) $(CLIENT_CORE) -Iclient/gtk -o build/client_gtk `pkg-config --cflags --libs gtk+-3.0`

# Kiểm thử tích hợp nhiều client; --tsan chạy server dựng bằng ThreadSanitizer
integration:
	bash tests/integration.sh
	bash tests/integration.sh --tsan

.PHONY: db test tsan clean client gtk integration
gtk: build/client_gtk
client: build/client

# Tạo database từ db/schema.sql rồi nạp dữ liệu chuyến bay mẫu db/seed.sql (xóa file cũ)
db:
	mkdir -p build
	rm -f build/flight.db
	sqlite3 build/flight.db < db/schema.sql
	sqlite3 build/flight.db < db/seed.sql

test: build/test_log build/test_tickets build/test_payment build/test_notify build/test_push build/test_admin build/test_expire build/test_https build/test_settle build/test_query build/test_ipn build/test_refund build/test_mailer build/test_discovery build/test_client_core
	./build/test_log
	./build/test_tickets
	./build/test_payment
	./build/test_notify
	./build/test_push
	./build/test_admin
	./build/test_expire
	./build/test_https
	./build/test_settle
	./build/test_query
	./build/test_ipn
	./build/test_refund
	./build/test_mailer
	./build/test_discovery
	./build/test_client_core

build/test_log: tests/test_log.c server/core/log.c server/core/log.h common/size_limits.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_log.c server/core/log.c -o build/test_log

clean:
	rm -rf build

# Kiểm thử quản lý vé trên database thật tạo từ db/schema.sql; chạy từ thư mục gốc dự án
build/test_tickets: tests/test_tickets.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_tickets.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_tickets $(LDLIBS)

# Kiểm thử ORDER và PAY trên database thật; chạy từ thư mục gốc dự án
build/test_payment: tests/test_payment.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_payment.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_payment $(LDLIBS)

# Kiểm thử NOTIFICATIONS và NOTIFY_READ trên database thật; chạy từ thư mục gốc dự án
build/test_notify: tests/test_notify.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_notify.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_notify $(LDLIBS)

# Kiểm thử các tin PUSH trên socket thật và database tạo từ db/schema.sql; chạy từ thư mục gốc dự án
build/test_push: tests/test_push.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_push.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_push $(LDLIBS)

# Kiểm thử ADMIN_FLIGHT (đổi chuyến, thông báo, email, tin PUSH|FLIGHT) trên database thật; chạy từ thư mục gốc dự án
build/test_admin: tests/test_admin.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_admin.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_admin $(LDLIBS)

# Kiểm thử việc nền hết hạn đơn và nhả ghế trên database thật; chạy từ thư mục gốc dự án
build/test_expire: tests/test_expire.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_expire.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_expire $(LDLIBS)

# Kiểm thử máy khách HTTPS với máy chủ giả (HTTP thường và TLS); chạy từ thư mục gốc dự án
build/test_https: tests/test_https.c tests/mock_server.h $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_https.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_https $(LDLIBS)

# Kiểm thử chốt đơn PAID, FAILED, EXPIRED trên database thật; chạy từ thư mục gốc dự án
build/test_settle: tests/test_settle.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_settle.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_settle $(LDLIBS)

# Kiểm thử request, phản hồi querydr và việc nền đối soát với máy chủ VNPAY giả; chạy từ thư mục gốc dự án
build/test_query: tests/test_query.c tests/mock_server.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_query.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_query $(LDLIBS)

# Kiểm thử IPN, Return URL của VNPAY và việc tách request-line HTTP; chạy từ thư mục gốc dự án
build/test_ipn: tests/test_ipn.c tests/fixture.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_ipn.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_ipn $(LDLIBS)

# Kiểm thử hoàn tiền qua API refund với máy chủ VNPAY giả; chạy từ thư mục gốc dự án
build/test_refund: tests/test_refund.c tests/fixture.h tests/mock_server.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_refund.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_refund $(LDLIBS)

# Kiểm thử gửi email qua SMTP giả và hàng đợi email_outbox; chạy từ thư mục gốc dự án
build/test_mailer: tests/test_mailer.c tests/fixture.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_mailer.c $(filter-out server/main.c server/client.c server/core/dispatch.c server/core/net.c common/framer.c,$(SRC)) -o build/test_mailer $(LDLIBS)

# Kiểm thử trả lời tin tìm server bằng UDP; chạy từ thư mục gốc dự án
build/test_discovery: tests/test_discovery.c server/core/discovery.c server/core/log.c server/core/discovery.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_discovery.c server/core/discovery.c server/core/log.c -o build/test_discovery

# Kiểm thử client_core (định dạng, vé HTML, tìm server qua UDP loopback); chạy từ thư mục gốc dự án
build/test_client_core: tests/test_client_core.c $(CLIENT_CORE) server/core/discovery.c server/core/log.c client/client_core/client_core.h server/core/discovery.h
	mkdir -p build
	$(CC) $(CLIENT_CFLAGS) -Iserver/core tests/test_client_core.c $(CLIENT_CORE) server/core/discovery.c server/core/log.c -o build/test_client_core
