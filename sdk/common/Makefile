CC ?= cc
AR ?= ar
CFLAGS ?= -std=c99 -Wall -Wextra -Werror
CPPFLAGS ?= -Iinclude

SRC := src/vb_platform.c src/vb_log.c
OBJ := $(SRC:.c=.o)
LIB := libvbcommon.a

.PHONY: all test clean

all: $(LIB)

$(LIB): $(OBJ)
	$(AR) rcs $@ $^

%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

tests/test_common: tests/test_common.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

test: tests/test_common
	./tests/test_common

clean:
	rm -f $(OBJ) $(LIB) tests/test_common tests/test_common.exe
