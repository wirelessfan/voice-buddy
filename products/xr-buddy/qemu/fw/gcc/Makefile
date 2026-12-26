#
# voice-buddy xr-buddy QEMU bring-up firmware: build rules.
#
# This is an xradio SDK project that lives outside the SDK tree:
#
#   make ROOT_PATH=<xradio-skylark-sdk> CC_DIR=<dir with arm-none-eabi-gcc> -j8
#
# The SDK needs a POSIX shell (find, od): build from an MSYS2 or Linux shell.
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

# ----------------------------------------------------------------------------
# project local config
# ----------------------------------------------------------------------------
include localconfig.mk

# parallel jobs for the SDK library build
SDK_LIB_JOBS ?= 8

# ----------------------------------------------------------------------------
# common rules
# ----------------------------------------------------------------------------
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
