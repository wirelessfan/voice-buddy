# board_dbg.mk — make fragment for VB_BOARD=dbg (XR-BUDDY-DBG, EVT V2).
# Board facts live in board_resources.h / board_dbg.h; this fragment holds the
# two values the build tooling needs before C compilation and mirrors them
# (board_config.c #errors when __CONFIG_HOSC_TYPE and VB_BOARD_HOSC_TYPE differ).
VB_BOARD_NAME := XR-BUDDY-DBG
VB_BOARD_DEFINE := VB_BOARD_DBG
VB_BOARD_HOSC_TYPE := 40
VB_BOARD_DIR := $(VB_ROOT)/products/xr-buddy/firmware/board/xr_buddy
