CC ?= cc
CFLAGS ?= -std=c99 -Wall -Wextra -Werror
OUT ?= /tmp/voice-buddy-xr872-port-tests
.PHONY: test
test:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -I../../../sdk/common/include -I../port test_wifi_port.c ../port/xr872_wifi.c -o $(OUT)/test_wifi_port
	$(OUT)/test_wifi_port
