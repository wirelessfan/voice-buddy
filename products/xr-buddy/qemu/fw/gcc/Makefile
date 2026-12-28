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
.DEFAULT_GOAL := all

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
ifeq ($(NETWORK_ONLY),y)
  # Shared-app composition (VB_APP): network = Wi-Fi/lwIP bring-up probe,
  # bringup = board self-test (LED/keys/reset reason/WDG) with no network,
  # voice = the full voice conversation app (audio -> pipe -> session ->
  # cloud /v1/audio -> voice_result), HW and QEMU sharing every source.
  VB_APP ?= network
  ifeq ($(VB_APP),bringup)
    PROJECT := vb_bringup
  else ifeq ($(VB_APP),network)
    PROJECT := vb_network
  else ifeq ($(VB_APP),voice)
    PROJECT := vb_voice
  else ifeq ($(VB_APP),p5)
    PROJECT := vb_p5
  else
    $(error VB_APP must be network, bringup, voice or p5)
  endif
endif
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
DIRS_IGNORE += $(PRJ_ROOT_PATH)/board/%
DIRS_IGNORE += $(ROOT_PATH)/project/common/board/%

DIRS_ALL := $(shell find $(PRJ_ROOT_PATH) $(ROOT_PATH)/project/common -type d)
DIRS := $(filter-out $(DIRS_IGNORE),$(DIRS_ALL))
DIRS += $(PRJ_BOARD)

SRCS := $(basename $(foreach dir,$(DIRS),$(wildcard $(dir)/*.[csS])))

VB_ROOT ?= $(abspath $(PRJ_ROOT_PATH)/../../../..)
ifneq ($(NETWORK_ONLY),y)
  # Preserve the shipped full peripheral/audio/voice P0 QEMU test path.
  # The OSAL self-test (qtest_osal.c) links the real XR872 OSAL port
  # (port/xr872_osal.c) on top of the SDK FreeRTOS primitives; the audio-port
  # self-test (qtest_audio_port.c) links port/xr872_audio.c and the common
  # pipe (vb_pipe/vb_vad/vb_adpcm) on the real codec.
  # Cross-tree sources are compiled into the build-local object directory: the
  # same sdk/common sources also host-compile (x86 .o) in sdk/common/.
  INCLUDE_PATHS += -I$(VB_ROOT)/products/xr-buddy/port -I$(VB_ROOT)/products/xr-buddy/config
  INCLUDE_PATHS += -I$(VB_ROOT)/sdk/common/include
  VB_XSRCS := $(VB_ROOT)/products/xr-buddy/port/xr872_osal
  VB_XSRCS += $(VB_ROOT)/products/xr-buddy/port/xr872_audio
  VB_XSRCS += $(VB_ROOT)/sdk/common/src/vb_pipe $(VB_ROOT)/sdk/common/src/vb_vad
  VB_XSRCS += $(VB_ROOT)/sdk/common/src/vb_adpcm
else
  VB_XSRCS :=
  ifeq ($(VB_APP),bringup)
    include $(VB_ROOT)/products/xr-buddy/port/xr872_bringup.mk
    SRCS += $(VB_ROOT)/products/xr-buddy/app/bringup_main
    PRJ_EXTRA_SYMBOLS += -DVB_APP_BRINGUP=1
  else ifeq ($(VB_APP),voice)
    include $(VB_ROOT)/products/xr-buddy/port/xr872_voice.mk
  else ifeq ($(VB_APP),p5)
    # P5 guest self-test: Flash/NV/OTA/PM port on the 8 MiB flash fixture
    include $(VB_ROOT)/products/xr-buddy/port/xr872_p5.mk
  else
    include $(VB_ROOT)/products/xr-buddy/port/xr872_network.mk
    SRCS += $(VB_ROOT)/products/xr-buddy/app/network_main
  endif
  SRCS := $(filter-out $(PRJ_ROOT_PATH)/main $(PRJ_ROOT_PATH)/qtest%,$(SRCS))
  SRCS := $(filter-out $(PRJ_ROOT_PATH)/wific,$(SRCS))
  SRCS := $(filter-out $(ROOT_PATH)/project/common/apps/%,$(SRCS))
  SRCS := $(filter-out $(ROOT_PATH)/project/common/cmd/%,$(SRCS))
  SRCS := $(filter-out $(ROOT_PATH)/project/common/framework/sc_assistant_port,$(SRCS))
endif

# Use build-local object paths: the same SDK can be built by the Windows QEMU
# kit CI and Linux/WSL port builds without clobbering vendor/source objects.
# The directory is keyed by backend, app and board profile: switching
# VB_BOARD/VB_APP must recompile (the shared app/ and board sources differ per
# profile), and a stale object from another profile must not be linked.
ifeq ($(NETWORK_ONLY),y)
VB_BUILD_DIR ?= .build-$(VB_NET_BACKEND)-$(VB_APP)-$(if $(VB_BOARD_DEFINE),$(patsubst VB_BOARD_%,%,$(VB_BOARD_DEFINE)),qemu)$(if $(filter ws,$(VB_VOICE_TRANSPORT)),-ws,)$(if $(filter 1,$(VB_VOICE_STORAGE_SELFTEST)),-storage,)
vb_object = $(VB_BUILD_DIR)/$(subst /,_,$(subst :,_,$(1))).o
OBJS := $(foreach src,$(SRCS),$(call vb_object,$(src)))
define vb_compile
$(call vb_object,$(1)): $(firstword $(wildcard $(1).c $(1).S $(1).s))
	@mkdir -p $$(dir $$@)
	$$(Q)$$(CC) $$(CC_FLAGS) $$(CC_SYMBOLS) $(if $(filter $(ROOT_PATH)/% $(PRJ_BOARD)/% $(VB_ROOT)/sdk/common/%,$(1)),-Wno-error=format -Wno-error=unused-const-variable,) -std=gnu99 $$(INCLUDE_PATHS) -MMD -MP -o $$@ $$<
endef
$(foreach src,$(SRCS),$(eval $(call vb_compile,$(src))))
else
# qtest build: project objects live next to their sources (SDK convention); the
# cross-tree sources declared in VB_XSRCS (port/audio/common) are compiled into
# the build-local directory so they never collide with host builds.
VB_BUILD_DIR ?= .build-qtest
vb_object = $(VB_BUILD_DIR)/$(subst /,_,$(subst :,_,$(1))).o
VB_XOBJS := $(foreach src,$(VB_XSRCS),$(call vb_object,$(src)))
define vb_xcompile
$(call vb_object,$(1)): $(firstword $(wildcard $(1).c $(1).S $(1).s))
	@mkdir -p $$(dir $$@)
	$$(Q)$$(CC) $$(CC_FLAGS) $$(CC_SYMBOLS) -std=gnu99 $$(INCLUDE_PATHS) -MMD -MP -o $$@ $$<
endef
$(foreach src,$(VB_XSRCS),$(eval $(call vb_xcompile,$(src))))
OBJS := $(addsuffix .o,$(SRCS)) $(VB_XOBJS)
VB_NET_OBJ := $(filter %/qtest_net.o,$(OBJS))
endif

# ----------------------------------------------------------------------------
# voice app: mbed TLS rebuilt with ECDHE + the optional CA bundle header
# ----------------------------------------------------------------------------
ifeq ($(VB_APP),voice)
# The SDK's prebuilt libmbedtls.a only has RSA key exchange; the voice cloud
# port needs ECDHE for current HTTPS servers. Rebuild the SDK's own mbedtls
# 2.16.0 sources with port/xr872_mbedtls_config.h into a build-local archive
# (linked before -lmbedtls so the SDK archive is not pulled for these).
VB_MBEDTLS_DIR := $(ROOT_PATH)/src/net/mbedtls-2.16.0/library
VB_MBEDTLS_BUILD := $(VB_BUILD_DIR)/mbedtls
VB_MBEDTLS_LIB := $(VB_BUILD_DIR)/libvbmbedtls.a
VB_MBEDTLS_OBJS := $(patsubst %.c,$(VB_MBEDTLS_BUILD)/%.o,$(notdir $(wildcard $(VB_MBEDTLS_DIR)/*.c)))
PRJ_EXTRA_LIBS += $(VB_MBEDTLS_LIB)
$(VB_MBEDTLS_LIB): $(VB_MBEDTLS_OBJS)
	$(Q)rm -f $@ && $(AR) -crs $@ $^
$(VB_MBEDTLS_BUILD)/%.o: $(VB_MBEDTLS_DIR)/%.c $(VB_ROOT)/products/xr-buddy/port/xr872_mbedtls_config.h
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(CPU) -c $(DBG_FLAG) -fno-common -ffunction-sections -fdata-sections -fomit-frame-pointer -Os -DNDEBUG -Wall -Wno-error -std=gnu99 $(INCLUDE_PATHS) -DMBEDTLS_CONFIG_FILE=\"xr872_mbedtls_config.h\" -o $@ $<
ifneq ($(VB_VOICE_CA_FILE),)
# VB_VOICE_CA_FILE: PEM bundle turned into a C string header in the build
# directory (voice_main.c includes it via -DVB_VOICE_CA_HEADER).
VB_VOICE_CA_HDR := $(VB_BUILD_DIR)/voice_ca_gen.h
CC_SYMBOLS += -DVB_VOICE_CA_HEADER=\"voice_ca_gen.h\"
INCLUDE_PATHS += -I$(VB_BUILD_DIR)
$(VB_VOICE_CA_HDR): $(VB_VOICE_CA_FILE)
	@mkdir -p $(dir $@)
	@{ echo 'static const char vb_voice_ca_pem[] ='; sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/^/"/' -e 's/$$/\\n"/' $(VB_VOICE_CA_FILE); echo ';'; echo '#define VB_VOICE_CA_PEM vb_voice_ca_pem'; echo '#define VB_VOICE_CA_LEN (sizeof(vb_voice_ca_pem))'; } > $@
$(call vb_object,$(VB_ROOT)/products/xr-buddy/app/voice_main): $(VB_VOICE_CA_HDR)
endif
endif

# ----------------------------------------------------------------------------
# project make rules
# ----------------------------------------------------------------------------
include $(PRJ_MAKE_RULES)

# Use isolated SDK archives when building the port outside the vendor tree
# (both the qtest and the NETWORK_ONLY link rules use project.mk's
# LIBRARY_PATHS; the isolated dir must come first so its libfreertos.a /
# libpm.a are found when the default SDK lib dir was built differently).
ifneq ($(VB_SDK_LIB_DIR),)
  LIBRARY_PATHS := $(foreach dir,$(VB_SDK_LIB_DIR),-L$(dir)) $(LIBRARY_PATHS)
endif
ifeq ($(NETWORK_ONLY),y)
  ifneq ($(NETWORK_HOLD_MS),)
    CC_SYMBOLS += -DVB_NETWORK_HOLD_MS=$(NETWORK_HOLD_MS)u
  endif
  $(PROJECT).$(ELF_EXT): $(OBJS) $(if $(VB_MBEDTLS_LIB),$(VB_MBEDTLS_LIB))
	$(Q)$(CC) -E -P -CC $(CC_SYMBOLS) -o $(PROJECT_LD) - < $(LINKER_SCRIPT)
	$(Q)$(CC) -E -P -CC $(CC_SYMBOLS) -o rom_symbol.ld - < $(ROM_SYMBOL_FILE)
	$(file >$(PROJECT).link.rsp,$(OBJS) $(LIBRARIES))
	$(Q)$(CC) $(LD_FLAGS) -T$(PROJECT_LD) $(LIBRARY_PATHS) -o $@ @$(PROJECT).link.rsp
endif

# project.mk's "size" goal has no prerequisite, which breaks "make -j all"
size: $(PROJECT).$(ELF_EXT)

# qtest_net.o bakes the gateway settings in and make only looks at file times,
# so a changed value would not rebuild it. The recipe below runs on every build
# (FORCE) but only replaces the stamp when a value changed, so qtest_net.o is
# rebuilt exactly then. OBJS names the objects by their absolute path
# (PRJ_ROOT_PATH); the rules sit below the include so that project.mk's "all"
# stays the default goal.
ifneq ($(NETWORK_ONLY),y)
.PHONY: FORCE
FORCE:
vb_net_config.stamp: FORCE
	@printf '%s|%s\n' '$(VB_NET_PORT)' '$(VB_NET_DEVICE_TOKEN)' > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv -f $@.tmp $@; fi
$(VB_NET_OBJ): vb_net_config.stamp
endif

# voice_main.o bakes VB_VOICE_* build values (URL, token, rounds, cancel hook,
# CA header) and make only looks at file times: the stamp rule rebuilds it
# only when one of the values changed (same idea as vb_net_config.stamp).
ifeq ($(VB_APP),voice)
.PHONY: FORCE
FORCE:
vb_voice_config.stamp: FORCE
	@printf '%s|%s|%s|%s|%s|%s|%s|%s|%s|%s|%s|%s|%s|%s\n' '$(VB_VOICE_URL)' '$(VB_VOICE_TOKEN)' \
	  '$(VB_VOICE_ROUNDS)' '$(VB_VOICE_CANCEL_EVERY)' '$(VB_VOICE_SERVER_NAME)' \
	  '$(VB_VOICE_NTP_SERVER)' '$(VB_VOICE_CA_FILE)' '$(VB_VOICE_ROUNDS)' \
	  '$(VB_VOICE_IDLE_SLEEP_MS)' '$(VB_VOICE_TRIGGER_GAP_MS)' \
	  '$(VB_VOICE_TRANSPORT)' '$(VB_VOICE_STORAGE_SELFTEST)' \
	  '$(VB_VOICE_WS_REPLY_TIMEOUT_MS)' '$(VB_VOICE_TIMEOUT_MS)' > $@.tmp
	@if cmp -s $@.tmp $@; then rm -f $@.tmp; else mv -f $@.tmp $@; fi
$(call vb_object,$(VB_ROOT)/products/xr-buddy/app/voice_main): vb_voice_config.stamp
endif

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
