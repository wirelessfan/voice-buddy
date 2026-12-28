# Include after the SDK project defines SRCS, before deriving OBJS.
# Composition of the voice app (VB_APP=voice): Wi-Fi/lwIP network port +
# audio port (snd_pcm/codec) + cloud port (HTTP/TLS) + the shared voice app.
# HW and QEMU share every source; only the WLAN backend differs (below).
VB_NET_BACKEND ?= qemu
# Transport select: VB_VOICE_TRANSPORT=ws|http (default http = P0 baseline).
# ws compiles vb_cloud_ws + vb_ws, shrinks voice_app's ADPCM buffer to 4 KiB,
# enables vb_pipe_set_stream() 200 ms chunks, runtime mode/bargein commands and
# the joint WSS/HTTPS + PM + Flash/OTA image (VB_VOICE_STORAGE=1).
VB_VOICE_TRANSPORT ?= http
ifeq ($(VB_VOICE_TRANSPORT),ws)
VB_VOICE_TRANSPORT_WS := 1
else ifeq ($(VB_VOICE_TRANSPORT),http)
VB_VOICE_TRANSPORT_WS := 0
else
$(error VB_VOICE_TRANSPORT must be http or ws)
endif

VB_PORT := $(VB_ROOT)/products/xr-buddy/port
VB_COMMON := $(VB_ROOT)/sdk/common
INCLUDE_PATHS += -I$(VB_COMMON)/include -I$(VB_PORT) -I$(VB_ROOT)/products/xr-buddy/config
INCLUDE_PATHS += -I$(VB_ROOT)/products/xr-buddy/app
SRCS += $(VB_COMMON)/src/vb_platform $(VB_COMMON)/src/vb_log
SRCS += $(VB_COMMON)/src/vb_ringbuf
SRCS += $(VB_COMMON)/src/vb_wifi_sm
SRCS += $(VB_COMMON)/src/vb_pipe $(VB_COMMON)/src/vb_vad $(VB_COMMON)/src/vb_adpcm
SRCS += $(VB_COMMON)/src/vb_cloud_proto $(VB_COMMON)/src/vb_session
SRCS += $(VB_COMMON)/src/vb_http $(VB_COMMON)/src/vb_cloud_http
SRCS += $(VB_COMMON)/src/vb_cloud_client
SRCS += $(VB_PORT)/xr872_port $(VB_PORT)/xr872_osal
SRCS += $(VB_PORT)/xr872_wifi $(VB_PORT)/xr872_net_lwip $(VB_PORT)/xr872_network
SRCS += $(VB_PORT)/xr872_audio $(VB_PORT)/xr872_tls $(VB_PORT)/xr872_cloud
SRCS += $(VB_ROOT)/products/xr-buddy/app/voice_app $(VB_ROOT)/products/xr-buddy/app/voice_main
ifeq ($(VB_NET_BACKEND),qemu)
INCLUDE_PATHS += -I$(VB_PORT)/qemu
SRCS += $(VB_PORT)/xr872_wifi_qemu $(VB_PORT)/xr872_backend_qemu $(VB_PORT)/qemu/wific
else ifeq ($(VB_NET_BACKEND),hw)
SRCS += $(VB_PORT)/xr872_wifi_hw $(VB_PORT)/xr872_backend_hw
SRCS += $(VB_PORT)/xr872_board
else
$(error VB_NET_BACKEND must be hw or qemu)
endif
# P5 PM integration: hardware profiles always; QEMU builds only when
# VB_VOICE_IDLE_SLEEP_MS is non-zero or in the WS streaming build (the freed
# 60 KiB ADPCM buffer buys the SRAM for the joint WSS/HTTPS + PM + OTA image).
# xr872_pm.c defines the tickless-idle gate only in hardware builds.
ifneq ($(VB_BOARD_DEFINE),)
SRCS += $(VB_PORT)/xr872_pm $(VB_COMMON)/src/vb_pm_sm
else ifeq ($(VB_VOICE_TRANSPORT_WS),1)
SRCS += $(VB_PORT)/xr872_pm $(VB_COMMON)/src/vb_pm_sm
else ifneq ($(filter-out 0,$(VB_VOICE_IDLE_SLEEP_MS)),)
SRCS += $(VB_PORT)/xr872_pm $(VB_COMMON)/src/vb_pm_sm
endif

# WS streaming build: vb_ws + vb_cloud_ws, Flash/NV/OTA port and the QEMU
# all-zero-JEDEC writable gate (same source as the P5 self-test).
ifeq ($(VB_VOICE_TRANSPORT_WS),1)
SRCS += $(VB_COMMON)/src/vb_ws $(VB_COMMON)/src/vb_cloud_ws
SRCS += $(VB_PORT)/xr872_flash $(VB_PORT)/xr872_ota
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_TRANSPORT_WS_BUILD=1
ifeq ($(VB_NET_BACKEND),qemu)
# QEMU flashc answers RDID with all zeros: the port accepts that as the
# generic NOR model (hardware builds still require the W25Q64JV JEDEC id).
PRJ_EXTRA_SYMBOLS += -DVB_XR872_QEMU=1
endif
ifeq ($(VB_VOICE_STORAGE_SELFTEST),1)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_STORAGE_SELFTEST=1
endif
endif

PRJ_EXTRA_SYMBOLS += -DVB_APP_VOICE=1
# The TLS port (port/xr872_tls.c) is compiled with the custom mbed TLS config
# header in port/ (the rebuilt library objects use the same define).
PRJ_EXTRA_SYMBOLS += -DMBEDTLS_CONFIG_FILE=\"xr872_mbedtls_config.h\"

# Voice app overrides (see app/voice_config.h, qemu/fw/voice_config.h,
# firmware/voice_config.h):
#   VB_VOICE_ROUNDS        stop after N answers (0 = run forever; 100 for QEMU)
#   VB_VOICE_TOKEN         device bearer token (never committed)
#   VB_VOICE_URL           gateway base URL override
#   VB_VOICE_CANCEL_EVERY  cancel every Nth accepted upload (fault injection)
#   VB_VOICE_CA_FILE       PEM bundle -> generated header in the build dir
#                          (gcc/Makefile turns it into voice_ca_gen.h)
#   VB_VOICE_TRANSPORT     http (default P0 baseline) | ws (streaming /v1/ws)
ifneq ($(VB_VOICE_ROUNDS),)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_TARGET_ANSWERS=$(VB_VOICE_ROUNDS)
endif
ifneq ($(VB_VOICE_TOKEN),)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_DEVICE_TOKEN=\"$(VB_VOICE_TOKEN)\"
endif
ifneq ($(VB_VOICE_URL),)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_GATEWAY_URL=\"$(VB_VOICE_URL)\"
endif
ifneq ($(VB_VOICE_CANCEL_EVERY),)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_CANCEL_EVERY=$(VB_VOICE_CANCEL_EVERY)
endif
ifneq ($(VB_VOICE_SERVER_NAME),)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_SERVER_NAME=\"$(VB_VOICE_SERVER_NAME)\"
endif
ifneq ($(VB_VOICE_NTP_SERVER),)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_NTP_SERVER=\"$(VB_VOICE_NTP_SERVER)\"
endif
ifneq ($(VB_VOICE_IDLE_SLEEP_MS),)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_IDLE_SLEEP_MS=$(VB_VOICE_IDLE_SLEEP_MS)u
endif
ifneq ($(VB_VOICE_TRIGGER_GAP_MS),)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_TRIGGER_GAP_MS=$(VB_VOICE_TRIGGER_GAP_MS)u
endif
ifneq ($(VB_VOICE_WS_REPLY_TIMEOUT_MS),)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_WS_REPLY_TIMEOUT_MS=$(VB_VOICE_WS_REPLY_TIMEOUT_MS)u
endif
ifneq ($(VB_VOICE_TIMEOUT_MS),)
PRJ_EXTRA_SYMBOLS += -DVB_VOICE_TIMEOUT_MS=$(VB_VOICE_TIMEOUT_MS)u
endif
