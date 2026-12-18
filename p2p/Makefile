CC = gcc
CFLAGS = -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -O2
CPPFLAGS = -Iinclude
LDLIBS = -lpthread

.PHONY: all clean
all: tracker peer

tracker: src/tracker.c src/common.c src/sha256.c include/common.h include/sha256.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ src/tracker.c src/common.c src/sha256.c $(LDLIBS)

peer: src/peer.c src/common.c src/sha256.c include/common.h include/sha256.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ src/peer.c src/common.c src/sha256.c $(LDLIBS)

sha256.o: src/sha256.c include/sha256.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ src/sha256.c

clean:
	rm -f tracker peer sha256.o
