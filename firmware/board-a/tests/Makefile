# Host tests (no hardware). Run: make -C tests
CC ?= gcc
CFLAGS = -std=c11 -O2 -Wall -Wextra -Wdouble-promotion -I../src/core -I../src/hw -I../src/app -fsanitize=address,undefined -g
CORE = ../src/core/channels.c ../src/core/curve.c ../src/core/fade.c ../src/core/frame.c \
       ../src/core/ledmodel.c ../src/core/params.c
HDRS = $(wildcard ../src/core/*.h ../src/app/*.h ../src/hw/*.h)

test: test_core test_link test_control
	./test_core
	./test_link
	./test_control

test_core: test_core.c $(CORE) $(HDRS)
	$(CC) $(CFLAGS) -o $@ test_core.c $(CORE) -lm

test_control: test_control.c sim_board.h ../src/app/control.c $(CORE) $(HDRS)
	$(CC) $(CFLAGS) -o $@ test_control.c ../src/app/control.c $(CORE) -lm

test_link: test_link.c ../src/app/link.c $(CORE) $(HDRS)
	$(CC) $(CFLAGS) -o $@ test_link.c ../src/app/link.c $(CORE) -lm

clean:
	rm -f test_core test_link test_control
.PHONY: test clean
