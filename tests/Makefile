CC      ?= gcc
CFLAGS  ?= -O2 -g -Wall -Wextra -std=gnu11
LDFLAGS += -pthread

all: sbtest

sbtest: sbtest.c
	$(CC) $(CFLAGS) -pthread -o $@ $< $(LDFLAGS)

clean:
	rm -f sbtest

.PHONY: all clean
