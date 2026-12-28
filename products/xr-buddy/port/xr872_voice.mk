# Include after the SDK project defines SRCS, before deriving OBJS.
# Composition of the voice app (VB_APP=voice): Wi-Fi/lwIP network port +
# audio port (snd_pcm/codec) + cloud port (HTTP/TLS) + the shared voice app.
# HW and QEMU share every source; only the WLAN backend differs (below).
VB_NET_BACKEND ?= qemu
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
# VB_VOICE_IDLE_SLEEP_MS is non-zero (the 456 KiB SRAM image needs every KiB
# for the TLS handshake). xr872_pm.c defines the tickless-idle gate only in
# hardware builds.
ifneq ($(VB_BOARD_DEFINE),)
SRCS += $(VB_PORT)/xr872_pm $(VB_COMMON)/src/vb_pm_sm
else ifneq ($(filter-out 0,$(VB_VOICE_IDLE_SLEEP_MS)),)
SRCS += $(VB_PORT)/xr872_pm $(VB_COMMON)/src/vb_pm_sm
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
