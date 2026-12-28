CC ?= cc
AR ?= ar
CFLAGS ?= -std=c99 -Wall -Wextra -Werror
CPPFLAGS ?= -Iinclude

SRC := src/vb_platform.c src/vb_log.c src/vb_ringbuf.c src/vb_wifi_sm.c src/vb_ota_sm.c src/vb_pm_sm.c src/vb_cloud_proto.c src/vb_session.c src/vb_adpcm.c src/vb_vad.c src/vb_pipe.c src/vb_http.c src/vb_cloud_http.c src/vb_cloud_client.c src/vb_ws.c src/vb_cloud_ws.c
OBJ := $(SRC:.c=.o)
LIB := libvbcommon.a
TESTS := tests/test_common tests/test_ringbuf tests/test_cloud_proto tests/test_session tests/test_adpcm tests/test_pipe tests/test_http tests/test_cloud_http tests/test_cloud_client tests/test_ws tests/test_cloud_ws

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

tests/test_cloud_proto: tests/test_cloud_proto.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

tests/test_session: tests/test_session.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

tests/test_adpcm: tests/test_adpcm.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

tests/test_pipe: tests/test_pipe.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

tests/test_http: tests/test_http.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

tests/test_cloud_http: tests/test_cloud_http.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

tests/test_cloud_client: tests/test_cloud_client.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

tests/test_ws: tests/test_ws.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

tests/test_cloud_ws: tests/test_cloud_ws.c $(LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(LIB) -o $@

test: $(TESTS)
	./tests/test_common
	./tests/test_ringbuf
	./tests/test_cloud_proto
	./tests/test_session
	./tests/test_adpcm
	./tests/test_pipe
	./tests/test_http
	./tests/test_cloud_http
	./tests/test_cloud_client
	./tests/test_ws
	./tests/test_cloud_ws

clean:
	rm -f $(OBJ) $(LIB) $(TESTS) tests/*.exe
