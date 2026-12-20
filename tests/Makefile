CC      ?= gcc
CFLAGS  ?= -O2 -g
CFLAGS  += -std=gnu11 -Wall -Wextra -Werror -pthread

SRCS := $(wildcard t_*.c) $(wildcard stress.c)
BINS := $(patsubst %.c,bin/%,$(SRCS))

all: $(BINS)

bin/%: %.c sbtest.h | bin
	$(CC) $(CFLAGS) -o $@ $<

bin:
	mkdir -p bin

clean:
	rm -rf bin

.PHONY: all clean
