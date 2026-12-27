CC ?= cc
CFLAGS ?= -std=c99 -Wall -Wextra -Werror
OUT ?= /tmp/voice-buddy-xr872-port-tests
COMMON := -I../../../sdk/common/include -I../port -I../config
.PHONY: test
test:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(COMMON) test_wifi_port.c ../port/xr872_wifi.c -o $(OUT)/test_wifi_port
	$(OUT)/test_wifi_port
	# OSAL port against the host fake of the vendor OS_* calls (tests/shim stands
	# in for the SDK's kernel/os/os.h; the firmware never compiles it).
	$(CC) $(CFLAGS) $(COMMON) -Ishim -I. test_osal_port.c ../port/xr872_osal.c fake_sdk_os.c -o $(OUT)/test_osal_port
	$(OUT)/test_osal_port
