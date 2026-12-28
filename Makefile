CC = gcc
CFLAGS = -std=gnu11 -Wall -Wextra -Wpedantic -Wshadow -g -O0 -pthread -Icommon -Iserver -Iserver/core -Iserver/modules/auth -Iserver/modules/session -Iserver/modules/flight -Iserver/modules/booking -Iserver/modules/payment -Iserver/modules/notify -Iserver/modules/push -Iserver/modules/flight_operations -Iserver/modules/mailer
LDLIBS = -lsqlite3 -lssl -lcrypto

SRC = server/main.c server/client.c server/dispatch.c server/response.c server/core/config.c server/core/log.c server/core/net.c server/core/conn.c server/core/db.c server/core/scheduler.c server/core/tls_conn.c server/core/https.c server/core/http.c server/modules/auth/auth.c server/modules/auth/auth_code.c server/modules/auth/auth_handler.c server/modules/auth/auth_repo.c server/modules/session/session.c server/modules/flight/flight.c server/modules/flight/flight_handler.c server/modules/flight/flight_repo.c server/modules/booking/booking_create.c server/modules/booking/booking_expire.c server/modules/booking/booking_manage.c server/modules/booking/booking_order.c server/modules/booking/booking_paid.c server/modules/booking/booking_handler.c server/modules/booking/booking_repo.c server/modules/payment/payment.c server/modules/payment/payment_ipn.c server/modules/payment/payment_query.c server/modules/payment/payment_reconcile.c server/modules/payment/payment_refund.c server/modules/payment/payment_handler.c server/modules/payment/payment_repo.c server/modules/mailer/mailer.c server/modules/mailer/mailer_outbox.c server/modules/mailer/mailer_repo.c server/modules/notify/notify.c server/modules/notify/notify_handler.c server/modules/notify/notify_repo.c server/modules/push/push.c server/modules/flight_operations/flight_operations.c server/modules/flight_operations/flight_operations_handler.c common/framer.c common/codec.c
HDR = common/codec.h common/framer.h common/protocol.h common/size_limits.h common/status.h server/dispatch.h server/response.h server/core/config.h server/core/log.h server/core/net.h server/core/conn.h server/core/db.h server/core/scheduler.h server/core/tls_conn.h server/core/https.h server/core/http.h server/modules/auth/auth.h server/modules/auth/auth_code.h server/modules/auth/auth_handler.h server/modules/auth/auth_repo.h server/modules/session/session.h server/modules/flight/flight.h server/modules/flight/flight_handler.h server/modules/flight/flight_repo.h server/modules/booking/booking.h server/modules/booking/booking_handler.h server/modules/booking/booking_repo.h server/modules/booking/booking_internal.h server/modules/payment/payment.h server/modules/payment/payment_internal.h server/modules/payment/payment_handler.h server/modules/payment/payment_repo.h server/modules/notify/notify.h server/modules/notify/notify_handler.h server/modules/notify/notify_repo.h server/modules/push/push.h server/modules/flight_operations/flight_operations.h server/modules/flight_operations/flight_operations_handler.h server/modules/mailer/mailer.h server/modules/mailer/mailer_repo.h

# Nghiệp vụ và repo, không có tầng giao thức: các file kiểm thử gọi thẳng hàm nghiệp vụ
TEST_SRC = $(filter-out server/main.c server/client.c server/dispatch.c server/response.c %_handler.c server/core/net.c common/framer.c,$(SRC))

build/server: $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(CFLAGS) $(SRC) -o build/server $(LDLIBS)

# Nạp .env thành biến môi trường rồi chạy server (server không tự đọc .env)
run: build/server
	set -a; . ./.env; ./build/server "$$SERVER_PORT"

# Bản server để đo tải: cùng mã nguồn, khác ở tối ưu -O2 và có ghi thời gian chờ khóa ghi vào log
build/server_load: $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(CFLAGS) -O2 -DDB_MEASURE_LOCK_WAIT $(SRC) -o build/server_load $(LDLIBS)

# Kiểm thử chịu tải trên database riêng; ví dụ: make load ARGS="--clients 64,500 --repeat 3"
load:
	python3 tests/load_test.py $(ARGS)

# Chạy mọi test đơn vị, đo độ phủ và lưu báo cáo vào build/unit_test/ (docs/unit-test-plan.md)
coverage:
	python3 tests/unit_report.py

tsan: $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(CFLAGS) -fsanitize=thread $(SRC) -o build/server_tsan $(LDLIBS)

CLIENT_CORE = client/client_core/client_core.c client/client_core/client_format.c common/codec.c common/framer.c
CLIENT_CFLAGS = -std=gnu11 -Wall -Wextra -Wpedantic -Wshadow -g -O0 -pthread -Icommon -Iclient/client_core

CLIENT_CORE = client/client_core/client_core.c client/client_core/client_format.c common/codec.c common/framer.c
CLIENT_CFLAGS = -std=gnu11 -Wall -Wextra -Wpedantic -Wshadow -g -O0 -pthread -Icommon -Iclient/client_core

# Client dòng lệnh (dùng client_core, cùng lõi với client GTK)
build/client: client/cli/main.c $(CLIENT_CORE) client/client_core/client_core.h common/protocol.h
	mkdir -p build
	$(CC) $(CLIENT_CFLAGS) client/cli/main.c $(CLIENT_CORE) -o build/client

# Client GTK 3 (cần libgtk-3-dev; xem README)
GTK_SRC = client/gtk/main.c client/gtk/style.c client/gtk/widgets.c client/gtk/format.c client/gtk/flight_card.c client/gtk/request.c client/gtk/reply.c client/gtk/datepicker.c client/gtk/login.c client/gtk/profile.c client/gtk/search.c client/gtk/booking.c client/gtk/payment.c client/gtk/tickets.c client/gtk/ticket_card.c client/gtk/ticket_change.c client/gtk/notify.c client/gtk/flight_operations.c

# Ảnh và bảng kiểu được nhúng vào file chạy (glib-compile-resources đi kèm libgtk-3-dev)
GTK_ASSETS = client/gtk/assets
build/gtk_assets.c: $(GTK_ASSETS)/assets.gresource.xml $(GTK_ASSETS)/style.css $(wildcard $(GTK_ASSETS)/*.jpg) $(wildcard $(GTK_ASSETS)/icons/*.svg) $(wildcard $(GTK_ASSETS)/airlines/*)
	mkdir -p build
	glib-compile-resources --sourcedir=$(GTK_ASSETS) --generate-source --target=build/gtk_assets.c $(GTK_ASSETS)/assets.gresource.xml

build/gtk_assets.o: build/gtk_assets.c
	$(CC) -c build/gtk_assets.c -o build/gtk_assets.o `pkg-config --cflags gio-2.0`

build/client_gtk: $(GTK_SRC) build/gtk_assets.o client/gtk/app.h client/gtk/reply.h client/gtk/tickets_internal.h $(CLIENT_CORE) client/client_core/client_core.h common/protocol.h
	mkdir -p build
	$(CC) $(CLIENT_CFLAGS) $(GTK_SRC) build/gtk_assets.o $(CLIENT_CORE) -Iclient/gtk -o build/client_gtk `pkg-config --cflags --libs gtk+-3.0 fontconfig`

# Kiểm thử tích hợp nhiều client; --tsan chạy server dựng bằng ThreadSanitizer
integration:
	bash tests/integration.sh
	bash tests/integration.sh --tsan

.PHONY: db sample-data demo-data run test tsan clean client gtk integration load coverage
gtk: build/client_gtk
client: build/client

# Sinh lại data/*.csv và db/seed.sql (docs/sample-data.md); chỉ tải mạng khi data/raw/ còn thiếu file
sample-data:
	python3 scripts/sample_data/fetch_sources.py
	python3 scripts/sample_data/extract_routes.py
	python3 scripts/sample_data/make_schedule.py
	python3 scripts/sample_data/build_seed.py

# Tạo database từ db/schema.sql rồi nạp dữ liệu chuyến bay mẫu db/seed.sql (xóa file cũ)
db:
	mkdir -p build
	rm -f build/flight.db build/flight.db-wal build/flight.db-shm
	sqlite3 build/flight.db < db/schema.sql
	sqlite3 build/flight.db < db/seed.sql

# Thêm người dùng mẫu và lịch sử đặt vé vào build/flight.db (không xóa gì, tự sao lưu trước); tắt server trước khi chạy
demo-data:
	python3 scripts/sample_data/make_demo_users.py $(ARGS)

# Chạy hết mọi test đơn vị rồi mới tổng kết test nào sai
TESTS = build/test_log build/test_framer build/test_codec build/test_flight build/test_booking build/test_cancel build/test_auth build/test_tickets build/test_payment build/test_notify build/test_conn build/test_push build/test_flight_operations build/test_expire build/test_tls build/test_https build/test_settle build/test_query build/test_ipn build/test_refund build/test_mailer build/test_client_core build/test_reply
test: $(TESTS)
	@bash tests/run_all.sh $(TESTS)

build/test_log: tests/test_log.c server/core/log.c server/core/log.h common/size_limits.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_log.c server/core/log.c -o build/test_log

clean:
	rm -rf build

# Kiểm thử tách dòng và mã hóa trường theo giá trị biên; hàm thuần, không cần database
build/test_framer: tests/test_framer.c tests/cases.h common/framer.c common/framer.h common/size_limits.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_framer.c common/framer.c -o build/test_framer

build/test_codec: tests/test_codec.c tests/cases.h common/codec.c common/codec.h common/size_limits.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_codec.c common/codec.c -o build/test_codec

# Kiểm thử ngày, chuyến còn bán, đặt vé và hủy vé theo giá trị biên trên database thật; chạy từ thư mục gốc dự án
build/test_flight build/test_booking build/test_cancel: build/%: tests/%.c tests/cases.h tests/fixture.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) $< $(TEST_SRC) -o $@ $(LDLIBS)

# Kiểm thử đặt lại mật khẩu trên database thật; chạy từ thư mục gốc dự án
build/test_auth: tests/test_auth.c tests/register_user.h tests/cases.h tests/fixture.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_auth.c $(TEST_SRC) -o build/test_auth $(LDLIBS)

# Kiểm thử quản lý vé trên database thật tạo từ db/schema.sql; chạy từ thư mục gốc dự án
build/test_tickets: tests/test_tickets.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_tickets.c $(TEST_SRC) -o build/test_tickets $(LDLIBS)

# Kiểm thử ORDER và PAY trên database thật; chạy từ thư mục gốc dự án
build/test_payment: tests/test_payment.c tests/fixture.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_payment.c $(TEST_SRC) -o build/test_payment $(LDLIBS)

# Kiểm thử NOTIFICATIONS và MARK_READ trên database thật; chạy từ thư mục gốc dự án
build/test_notify: tests/test_notify.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_notify.c $(TEST_SRC) -o build/test_notify $(LDLIBS)

# Kiểm thử khóa gửi: phản hồi nhiều dòng và tin PUSH từ hai luồng không chen nhau
build/test_conn: tests/test_conn.c server/core/conn.c server/core/conn.h server/core/log.c server/core/log.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_conn.c server/core/conn.c server/core/log.c -o build/test_conn

# Kiểm thử các tin PUSH trên socket thật và database tạo từ db/schema.sql; chạy từ thư mục gốc dự án
build/test_push: tests/test_push.c tests/register_user.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_push.c $(TEST_SRC) -o build/test_push $(LDLIBS)

# Kiểm thử SET_FLIGHT_STATUS (đổi chuyến, thông báo, email, tin PUSH|FLIGHT) trên database thật; chạy từ thư mục gốc dự án
build/test_flight_operations: tests/test_flight_operations.c tests/register_user.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_flight_operations.c $(TEST_SRC) -o build/test_flight_operations $(LDLIBS)

# Kiểm thử việc nền hết hạn đơn và nhả ghế trên database thật; chạy từ thư mục gốc dự án
build/test_expire: tests/test_expire.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_expire.c $(TEST_SRC) -o build/test_expire $(LDLIBS)

# Kiểm thử việc kiểm tra chứng chỉ TLS với máy chủ giả; chạy từ thư mục gốc dự án
build/test_tls: tests/test_tls.c server/core/tls_conn.c server/core/tls_conn.h server/core/log.c server/core/log.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_tls.c server/core/tls_conn.c server/core/log.c -o build/test_tls $(LDLIBS)

# Kiểm thử chốt đơn PAID, FAILED, EXPIRED trên database thật; chạy từ thư mục gốc dự án
build/test_settle: tests/test_settle.c $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_settle.c $(TEST_SRC) -o build/test_settle $(LDLIBS)

# Kiểm thử máy khách HTTPS với máy chủ giả (HTTP thường và TLS); chạy từ thư mục gốc dự án
build/test_https: tests/test_https.c tests/mock_server.h $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_https.c $(TEST_SRC) -o build/test_https $(LDLIBS)

# Kiểm thử request, phản hồi querydr và việc nền đối soát với máy chủ VNPAY giả; chạy từ thư mục gốc dự án
build/test_query: tests/test_query.c tests/mock_server.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_query.c $(TEST_SRC) -o build/test_query $(LDLIBS)

# Kiểm thử IPN, Return URL của VNPAY và việc tách request-line HTTP; chạy từ thư mục gốc dự án
build/test_ipn: tests/test_ipn.c tests/fixture.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_ipn.c $(TEST_SRC) -o build/test_ipn $(LDLIBS)

# Kiểm thử hoàn tiền qua API refund với máy chủ VNPAY giả; chạy từ thư mục gốc dự án
build/test_refund: tests/test_refund.c tests/fixture.h tests/mock_server.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_refund.c $(TEST_SRC) -o build/test_refund $(LDLIBS)

# Kiểm thử gửi email qua SMTP giả và hàng đợi email_outbox; chạy từ thư mục gốc dự án
build/test_mailer: tests/test_mailer.c tests/fixture.h $(SRC) $(HDR) db/schema.sql
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_mailer.c $(TEST_SRC) -o build/test_mailer $(LDLIBS)

# Kiểm thử client_core (định dạng, vé HTML, tự kết nối lại); chạy từ thư mục gốc dự án
build/test_client_core: tests/test_client_core.c $(CLIENT_CORE) client/client_core/client_core.h common/protocol.h
	mkdir -p build
	$(CC) $(CLIENT_CFLAGS) tests/test_client_core.c $(CLIENT_CORE) -o build/test_client_core

# Kiểm thử việc đổi phản hồi thành struct của client GTK (không cần GTK); chạy từ thư mục gốc dự án
build/test_reply: tests/test_reply.c client/gtk/reply.c client/gtk/reply.h $(CLIENT_CORE) client/client_core/client_core.h common/protocol.h
	mkdir -p build
	$(CC) $(CLIENT_CFLAGS) -Iclient/gtk tests/test_reply.c client/gtk/reply.c $(CLIENT_CORE) -o build/test_reply
