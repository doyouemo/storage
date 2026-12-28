CC      ?= cc
CFLAGS  ?= -std=c11 -Wall -Wextra -O2 -g

all: test_ota ota_crash_test

test_ota: flash.o ota.o test_ota.o
	$(CC) $(CFLAGS) -o $@ $^

ota_crash_test: flash.o ota.o ota_crash_test.o
	$(CC) $(CFLAGS) -o $@ $^

flash.o: flash.c flash.h
ota.o: ota.c ota.h flash.h
test_ota.o: test_ota.c ota.h flash.h
ota_crash_test.o: ota_crash_test.c ota.h flash.h

clean:
	rm -f *.o test_ota ota_crash_test ota.img ota_crash.img

.PHONY: all clean
