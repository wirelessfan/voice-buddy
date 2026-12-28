# Composition of the P5 guest self-test (VB_APP=p5): Flash/NV/OTA/PM port +
# the shared PM/OTA state machines + the p5_main self-test app. No network or
# audio stack: the QEMU fixture is an 8 MiB flash image with the frozen OTA
# geometry (qemu/tools/make_ota_fixture.py).
VB_PORT := $(VB_ROOT)/products/xr-buddy/port
VB_COMMON := $(VB_ROOT)/sdk/common
INCLUDE_PATHS += -I$(VB_COMMON)/include -I$(VB_PORT) -I$(VB_ROOT)/products/xr-buddy/config
INCLUDE_PATHS += -I$(VB_ROOT)/products/xr-buddy/app
SRCS += $(VB_COMMON)/src/vb_platform $(VB_COMMON)/src/vb_log
SRCS += $(VB_COMMON)/src/vb_pm_sm $(VB_COMMON)/src/vb_ota_sm
SRCS += $(VB_PORT)/xr872_osal $(VB_PORT)/xr872_flash $(VB_PORT)/xr872_ota $(VB_PORT)/xr872_pm
SRCS += $(VB_ROOT)/products/xr-buddy/app/p5_main

PRJ_EXTRA_SYMBOLS += -DVB_XR872_QEMU=1
