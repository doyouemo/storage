CC      ?= cc
CFLAGS  ?= -std=c11 -Wall -Wextra -O2 -g

all: test_kv crash_test wear_test

test_kv: flash.o kv.o test_kv.o
	$(CC) $(CFLAGS) -o $@ $^

crash_test: flash.o kv.o crash_test.o
	$(CC) $(CFLAGS) -o $@ $^

wear_test: flash.o kv.o wear_test.o
	$(CC) $(CFLAGS) -o $@ $^

flash.o: flash.c flash.h
kv.o: kv.c kv.h flash.h
test_kv.o: test_kv.c kv.h
crash_test.o: crash_test.c kv.h
wear_test.o: wear_test.c kv.h flash.h

clean:
	rm -f *.o test_kv crash_test wear_test kv.img crash.img wear.img

.PHONY: all clean
