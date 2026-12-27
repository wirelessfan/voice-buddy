# Same application, OSAL and sockets as QEMU; only board and RF backend change.
VB_ROOT := $(abspath ../../../..)
VB_NET_BACKEND := hw
NETWORK_ONLY := y
override PRJ_BOARD = $(ROOT_PATH)/project/common/board/xr872_evb_ai
include $(VB_ROOT)/products/xr-buddy/qemu/fw/gcc/Makefile
