CC      ?= gcc
CFLAGS  ?= -O2
CFLAGS  += -std=c11 -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -Wall -Wextra -pthread \
           $(shell pkg-config --cflags libqrencode 2>/dev/null)
LDLIBS  = $(shell pkg-config --libs libqrencode 2>/dev/null || echo "-lqrencode") -pthread

SRC = src/main.c src/server.c src/net.c src/qr.c src/firewall.c
OBJ = $(SRC:.c=.o)
BIN = snowfox-share

all: $(BIN)

$(BIN): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

%.o: %.c src/share.h
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(OBJ) $(BIN)

.PHONY: all clean
