CC = gcc
CFLAGS = -std=gnu11 -Wall -Wextra -Wpedantic -Wshadow -g -O0 -pthread -Icommon -Iserver -Iserver/core

SRC = server/main.c server/client.c server/core/config.c server/core/dispatch.c server/core/log.c server/core/net.c common/framer.c common/codec.c
HDR = common/codec.h common/framer.h common/protocol.h common/size_limits.h common/status.h server/core/config.h server/core/dispatch.h server/core/log.h server/core/net.h

build/server: $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(CFLAGS) $(SRC) -o build/server

tsan: $(SRC) $(HDR)
	mkdir -p build
	$(CC) $(CFLAGS) -fsanitize=thread $(SRC) -o build/server_tsan

test: build/test_log
	./build/test_log

build/test_log: tests/test_log.c server/core/log.c server/core/log.h common/size_limits.h
	mkdir -p build
	$(CC) $(CFLAGS) tests/test_log.c server/core/log.c -o build/test_log

clean:
	rm -rf build
