# products/host-buddy — host 参考平台：mock OSAL / 音频 / AEC / WiFi / OTA + 端到端单测
# 用法（测试机）：make -C products/host-buddy test
CC       ?= cc
CFLAGS   ?= -std=c99 -Wall -Wextra -Werror -O2
CPPFLAGS ?= -I../../sdk/common/include -Iconfig -Iport
LDLIBS   ?= -lm

SDK_DIR  := ../../sdk/common
SDK_SRC  := $(SDK_DIR)/src/vb_platform.c $(SDK_DIR)/src/vb_log.c $(SDK_DIR)/src/vb_ringbuf.c $(SDK_DIR)/src/vb_wifi_sm.c $(SDK_DIR)/src/vb_ota_sm.c $(SDK_DIR)/src/vb_pm_sm.c
PORT_SRC := port/platform_mock.c port/osal_mock.c port/audio_mock.c port/aec_mock.c port/wifi_mock.c port/ota_mock.c port/pm_mock.c
OBJ      := $(SDK_SRC:.c=.o) $(PORT_SRC:.c=.o)

ifeq ($(OS),Windows_NT)
BIN_M1   := tests/test_m1.exe
BIN_WIFI := tests/test_wifi_sm.exe
BIN_OTA  := tests/test_ota_sm.exe
BIN_PM   := tests/test_pm_sm.exe
else
BIN_M1   := tests/test_m1
BIN_WIFI := tests/test_wifi_sm
BIN_OTA  := tests/test_ota_sm
BIN_PM   := tests/test_pm_sm
endif

.PHONY: all test clean

all: $(BIN_M1) $(BIN_WIFI) $(BIN_OTA) $(BIN_PM)

$(BIN_M1): $(OBJ) tests/test_m1.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_m1.c $(OBJ) -o $@ $(LDLIBS)

$(BIN_WIFI): $(OBJ) tests/test_wifi_sm.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_wifi_sm.c $(OBJ) -o $@ $(LDLIBS)

$(BIN_OTA): $(OBJ) tests/test_ota_sm.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_ota_sm.c $(OBJ) -o $@ $(LDLIBS)

$(BIN_PM): $(OBJ) tests/test_pm_sm.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_pm_sm.c $(OBJ) -o $@ $(LDLIBS)

$(SDK_DIR)/src/%.o: $(SDK_DIR)/src/%.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

port/%.o: port/%.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

test: $(BIN_M1) $(BIN_WIFI) $(BIN_OTA) $(BIN_PM)
	@mkdir -p build
	./$(BIN_M1)
	./$(BIN_WIFI)
	./$(BIN_OTA)
	./$(BIN_PM)

clean:
	rm -rf build $(OBJ) tests/test_m1 tests/test_m1.exe tests/test_wifi_sm tests/test_wifi_sm.exe tests/test_ota_sm tests/test_ota_sm.exe tests/test_pm_sm tests/test_pm_sm.exe
