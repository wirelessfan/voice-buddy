#
# voice-buddy xr-buddy QEMU bring-up firmware: build rules.
#
# This is an xradio SDK project that lives outside the SDK tree:
#
#   make ROOT_PATH=<xradio-skylark-sdk> CC_DIR=<dir with arm-none-eabi-gcc> -j8
#
# The SDK needs a POSIX shell (find, od, make): build from an MSYS2 shell whose
# own bin directory comes first on PATH, e.g.
#
#   /c/msys64/usr/bin/bash.exe -l
#
# A native Windows make runs `$(shell find ...)` through cmd.exe and picks
# Windows' find.exe, which silently yields an empty source list.
# Before the first build the SDK needs its chip configuration:
#
#   printf '__CONFIG_CHIP_TYPE ?= xr872\n__CONFIG_HOSC_TYPE ?= 24\n' > $(ROOT_PATH)/.config
#
# Output: vb_qemu.axf, loaded with `qemu-system-arm -M xr872 -kernel vb_qemu.axf`.
#
# The SDK libraries in $(ROOT_PATH)/lib have to be built with this project's
# options (localconfig.mk):
#
#   make ROOT_PATH=... CC_DIR=... sdk-libs-clean sdk-libs
#   make ROOT_PATH=... CC_DIR=... -j8
#
# VB_NET_PORT / VB_NET_DEVICE_TOKEN configure the gateway the network self-test
# talks to (qtest_net.c). The default is where run-qtest.* start mock_ai.py; the
# VPS regression uses the gateway's loopback port:
#
#   make ... VB_NET_PORT=18082
#   make ... VB_NET_PORT=18082 VB_NET_DEVICE_TOKEN=secret
#

# ----------------------------------------------------------------------------
# project local config
# ----------------------------------------------------------------------------
include localconfig.mk

# parallel jobs for the SDK library build
SDK_LIB_JOBS ?= 8

# ----------------------------------------------------------------------------
# common rules
# ----------------------------------------------------------------------------
# The bundled toolchain is xpack GCC 10.3.1: hand the SDK mirror its opt-in
# compatibility switches in this make and in every recursive one
# (docs/xr872-sdk-gcc10-inheritance.md). Without them lwip/sockets.h and the
# C library both define fd_set and the SDK's ota component fails to compile.
export XR872_GCC10_COMPAT ?= y
ifeq ($(ROOT_PATH),)
$(error ROOT_PATH=<path to xradio-skylark-sdk> is required)
endif

include $(ROOT_PATH)/gcc.mk

# ----------------------------------------------------------------------------
# project name and project root path
# ----------------------------------------------------------------------------
PROJECT := vb_qemu
PRJ_ROOT_PATH := $(abspath ..)

# ----------------------------------------------------------------------------
# board path, including board_config.c and board_config.h
# ----------------------------------------------------------------------------
PRJ_BOARD := $(PRJ_ROOT_PATH)/board

# ----------------------------------------------------------------------------
# objects
# ----------------------------------------------------------------------------
INCLUDE_PATHS += -I$(PRJ_ROOT_PATH)

# gateway connection of the network self-test (see the file header)
VB_NET_PORT ?= 18080
VB_NET_DEVICE_TOKEN ?=
PRJ_EXTRA_SYMBOLS += -DVB_NET_SERVER_PORT=$(VB_NET_PORT)
ifneq ($(VB_NET_DEVICE_TOKEN),)
PRJ_EXTRA_SYMBOLS += -DVB_NET_HAVE_TOKEN=1 -DVB_NET_DEVICE_TOKEN=\"$(VB_NET_DEVICE_TOKEN)\"
endif

DIRS_IGNORE := $(PRJ_ROOT_PATH)/gcc%
DIRS_IGNORE += $(PRJ_ROOT_PATH)/board
DIRS_IGNORE += $(ROOT_PATH)/project/common/board/%

DIRS_ALL := $(shell find $(PRJ_ROOT_PATH) $(ROOT_PATH)/project/common -type d)
DIRS := $(filter-out $(DIRS_IGNORE),$(DIRS_ALL))
DIRS += $(PRJ_BOARD)

SRCS := $(basename $(foreach dir,$(DIRS),$(wildcard $(dir)/*.[csS])))

OBJS := $(addsuffix .o,$(SRCS))

# ----------------------------------------------------------------------------
# project make rules
# ----------------------------------------------------------------------------
include $(PRJ_MAKE_RULES)

# project.mk's "size" goal has no prerequisite, which breaks "make -j all"
size: $(PROJECT).$(ELF_EXT)

# qtest_net.o bakes the gateway settings in and make only looks at file times,
# so a changed value would not rebuild it. The recipe below runs on every build
# (FORCE) but only replaces the stamp when a value changed, so qtest_net.o is
# rebuilt exactly then. OBJS names the objects by their absolute path
# (PRJ_ROOT_PATH); the rules sit below the include so that project.mk's "all"
# stays the default goal.
VB_NET_OBJ := $(filter %/qtest_net.o,$(OBJS))
.PHONY: FORCE
FORCE:
vb_net_config.stamp: FORCE
	@printf '%s|%s\n' '$(VB_NET_PORT)' '$(VB_NET_DEVICE_TOKEN)' > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv -f $@.tmp $@; fi
$(VB_NET_OBJ): vb_net_config.stamp

# ----------------------------------------------------------------------------
# SDK libraries with this project's options (the goals run in this order,
# so never mix them with -j on the command line)
# ----------------------------------------------------------------------------
.PHONY: sdk-libs sdk-libs-clean

sdk-libs-clean:
	$(Q)$(MAKE) $(S) lib_clean
	$(Q)$(MAKE) $(S) lib_install_clean

sdk-libs:
	$(Q)$(MAKE) $(S) -j$(SDK_LIB_JOBS) lib
