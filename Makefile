CC = gcc
CFLAGS = -Wall -Wextra -pthread -Icommon

SRC = server/main.c
HDR = common/framer.h

server: $(SRC) $(HDR)
	$(CC) $(CFLAGS) $(SRC) -o server

tsan: $(SRC) $(HDR)
	$(CC) $(CFLAGS) -fsanitize=thread $(SRC) -o server_tsan

clean:
	rm -f server server_tsan
