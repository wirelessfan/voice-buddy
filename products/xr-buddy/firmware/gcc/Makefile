# Same application, OSAL and sockets as QEMU; only board and RF backend change.
#
#   make -C products/xr-buddy/firmware/gcc ROOT_PATH=<sdk> CC_DIR=<gcc bin> \
#        VB_BOARD=dbg|prod|evb [VB_APP=network|bringup] [__CONFIG_ROM=y] [__CONFIG_XIP=y]
#
# VB_BOARD selects the board profile (products/xr-buddy/config/board_<name>.mk):
#   dbg   XR-BUDDY-DBG, EVT V2 (40 MHz HOSC, PA15, SWD off)  -> firmware/board/xr_buddy
#   prod  XR-BUDDY-PROD (not frozen yet: board_prod.h #errors) -> firmware/board/xr_buddy
#   evb   XR872_EVB_AI reference (24 MHz HOSC)                -> SDK xr872_evb_ai
# The default is the target board profile, not the SDK EVB.
#
# VB_APP selects the shared application:
#   network  Wi-Fi/lwIP health probe on the board (default; output vb_network.axf)
#   bringup  board self-test: LED/keys/PA/TEST_PD/reset source (output vb_bringup.axf)
#
# Flash boot (XIP) needs the SDK libraries built with the same __CONFIG_XIP=y:
#   make ... __CONFIG_XIP=y sdk-libs-clean sdk-libs
#   make ... VB_BOARD=dbg VB_APP=bringup __CONFIG_ROM=y __CONFIG_XIP=y all image
# The image goal is written with the absolute SDK path, but the SDK's defaults
# (IMAGE_TOOL := ../$(ROOT_PATH)/tools/..., IMAGE_CFG_PATH) assume a relative
# ROOT_PATH; pass the overrides below when ROOT_PATH is absolute.
VB_ROOT := $(abspath ../../../..)
VB_NET_BACKEND := hw
NETWORK_ONLY := y
VB_BOARD ?= dbg
include $(VB_ROOT)/products/xr-buddy/config/board_$(VB_BOARD).mk
override PRJ_BOARD = $(VB_BOARD_DIR)
PRJ_EXTRA_SYMBOLS += -D$(VB_BOARD_DEFINE)
# The SDK clock init (board_common.c) compiles against __CONFIG_HOSC_TYPE; the
# board profile owns the crystal value. Set before gcc.mk includes .config so
# the SDK's `?=` default cannot override it.
__CONFIG_HOSC_TYPE := $(VB_BOARD_HOSC_TYPE)
ifneq ($(filter image image_xz,$(MAKECMDGOALS)),)
# override: project.mk assigns both unconditionally (`IMAGE_TOOL := ../$(ROOT_PATH)/...`)
override IMAGE_TOOL := $(abspath $(ROOT_PATH))/tools/mkimage
override IMAGE_CFG_PATH := $(abspath $(ROOT_PATH))/project/image_cfg
endif
include $(VB_ROOT)/products/xr-buddy/qemu/fw/gcc/Makefile
