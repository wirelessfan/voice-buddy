# Include after the SDK project defines SRCS, before deriving OBJS.
# VB_ROOT must be absolute. Both builds use identical SDK OS/lwIP/app sources.
VB_NET_BACKEND ?= qemu
VB_PORT := $(VB_ROOT)/products/xr-buddy/port
INCLUDE_PATHS += -I$(VB_ROOT)/sdk/common/include -I$(VB_PORT) -I$(VB_ROOT)/products/xr-buddy/config
INCLUDE_PATHS += -I$(VB_ROOT)/products/xr-buddy/app
SRCS += $(VB_ROOT)/sdk/common/src/vb_platform $(VB_ROOT)/sdk/common/src/vb_log
SRCS += $(VB_ROOT)/sdk/common/src/vb_wifi_sm
SRCS += $(VB_PORT)/xr872_port $(VB_PORT)/xr872_osal
SRCS += $(VB_PORT)/xr872_wifi $(VB_PORT)/xr872_net_lwip $(VB_PORT)/xr872_network
SRCS += $(VB_ROOT)/products/xr-buddy/app/network_probe
ifeq ($(VB_NET_BACKEND),qemu)
INCLUDE_PATHS += -I$(VB_PORT)/qemu
SRCS += $(VB_PORT)/xr872_wifi_qemu $(VB_PORT)/xr872_backend_qemu $(VB_PORT)/qemu/wific
else ifeq ($(VB_NET_BACKEND),hw)
SRCS += $(VB_PORT)/xr872_wifi_hw $(VB_PORT)/xr872_backend_hw
else
$(error VB_NET_BACKEND must be hw or qemu)
endif
