# products/host-buddy — M1 host 参考平台：mock OSAL / 音频 / AEC + 端到端单测
# 用法（测试机）：make -C products/host-buddy test
CC       ?= cc
CFLAGS   ?= -std=c99 -Wall -Wextra -Werror -O2
CPPFLAGS ?= -I../../sdk/common/include -Iconfig -Iport
LDLIBS   ?= -lm

SDK_DIR  := ../../sdk/common
SDK_SRC  := $(SDK_DIR)/src/vb_platform.c $(SDK_DIR)/src/vb_log.c $(SDK_DIR)/src/vb_ringbuf.c
PORT_SRC := port/platform_mock.c port/osal_mock.c port/audio_mock.c port/aec_mock.c
OBJ      := $(SDK_SRC:.c=.o) $(PORT_SRC:.c=.o)

ifeq ($(OS),Windows_NT)
BIN := tests/test_m1.exe
else
BIN := tests/test_m1
endif

.PHONY: all test clean

all: $(BIN)

$(BIN): $(OBJ) tests/test_m1.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_m1.c $(OBJ) -o $@ $(LDLIBS)

$(SDK_DIR)/src/%.o: $(SDK_DIR)/src/%.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

port/%.o: port/%.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

test: $(BIN)
	@mkdir -p build
	./$(BIN)

clean:
	rm -rf build $(OBJ) tests/test_m1 tests/test_m1.exe
