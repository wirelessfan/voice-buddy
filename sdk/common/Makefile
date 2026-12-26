CC ?= cc
AR ?= ar
CFLAGS ?= -std=c99 -Wall -Wextra -Werror
CPPFLAGS ?= -Iinclude

SRC := src/vb_platform.c src/vb_log.c src/vb_ringbuf.c src/vb_wifi_sm.c src/vb_ota_sm.c src/vb_pm_sm.c
OBJ := $(SRC:.c=.o)
LIB := libvbcommon.a
TESTS := tests/test_common tests/test_ringbuf

.PHONY: all test clean

all: $(LIB)

$(LIB): $(OBJ)
	$(AR) rcs $@ $^

%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

tests/test_common: tests/test_common.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

tests/test_ringbuf: tests/test_ringbuf.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

test: $(TESTS)
	./tests/test_common
	./tests/test_ringbuf

clean:
	rm -f $(OBJ) $(LIB) $(TESTS) tests/*.exe
