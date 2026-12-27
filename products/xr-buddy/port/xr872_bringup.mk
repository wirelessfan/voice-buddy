# Include after the SDK project defines SRCS, before deriving OBJS.
# Composition of the board bring-up app (VB_APP=bringup): the board helpers,
# the OSAL port and the common log, without the network stack.
VB_PORT := $(VB_ROOT)/products/xr-buddy/port
INCLUDE_PATHS += -I$(VB_ROOT)/sdk/common/include -I$(VB_PORT) -I$(VB_ROOT)/products/xr-buddy/config
INCLUDE_PATHS += -I$(VB_ROOT)/products/xr-buddy/app
SRCS += $(VB_ROOT)/sdk/common/src/vb_platform $(VB_ROOT)/sdk/common/src/vb_log
SRCS += $(VB_PORT)/xr872_osal $(VB_PORT)/xr872_board
SRCS += $(VB_ROOT)/products/xr-buddy/app/bringup_probe
