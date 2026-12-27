# board_prod.mk — make fragment for VB_BOARD=prod (XR-BUDDY-PROD).
# The PROD PCB is not designed yet (hw_design/workflow/07): board_prod.h stops
# the build until the interface table is frozen. The core facts (HOSC 40 MHz,
# board dir) are the same as DBG.
VB_BOARD_NAME := XR-BUDDY-PROD
VB_BOARD_DEFINE := VB_BOARD_PROD
VB_BOARD_HOSC_TYPE := 40
VB_BOARD_DIR := $(VB_ROOT)/products/xr-buddy/firmware/board/xr_buddy
