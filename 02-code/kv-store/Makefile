CC      ?= cc
CFLAGS  ?= -std=c11 -Wall -Wextra -O2 -g

all: test_kv

test_kv: flash.o kv.o test_kv.o
	$(CC) $(CFLAGS) -o $@ $^

flash.o: flash.c flash.h
kv.o: kv.c kv.h flash.h
test_kv.o: test_kv.c kv.h

clean:
	rm -f *.o test_kv kv.img

.PHONY: all clean
