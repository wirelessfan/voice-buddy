#
# voice-buddy xr-buddy QEMU bring-up firmware: options that override the
# SDK defaults in config.mk for the QEMU run.
#
# The SDK libraries must be built with the same options: after changing
# anything here run `make sdk-libs-clean sdk-libs` before `make`.
#

# Everything runs from SRAM: the QEMU machine takes the application image
# directly, so there is no flash XIP window for it (and no XIP image bias).
export __CONFIG_XIP := n

# OTA: mkimage -O writes the OTA geometry (priv[0] flash/size, priv[1] OTA
# address) into the boot section header. Without it image_init()/ota_init()
# see ota_addr == IMAGE_INVALID_ADDR and the port refuses begin().
export __CONFIG_OTA := y

# PM tickless-idle gate (product builds only): the FreeRTOS tickless-idle
# hook (libfreertos.a port.c) is weak; the port defines a strong
# vPortSuppressTicksAndSleep() gate in xr872_pm.c so idle never enters WFI
# behind vb_pm_sm's back. That needs the SDK FreeRTOS sources built into
# libfreertos.a instead of the ROM symbol table (rom_symbol.ld omits the
# FreeRTOS block when __CONFIG_ROM_FREERTOS is not y; project.mk then links
# -lfreertos). Hardware builds set VB_BOARD_DEFINE (board profile); their
# isolated SDK libraries must be built with __CONFIG_ROM_FREERTOS=n
# (see firmware/BOARD_BRINGUP.md and docs/xr872-rtos-hal-porting-validation.md).
# QEMU builds keep the ROM FreeRTOS: they do not run real suspend and their
# 456 KiB SRAM budget has no room for the ~18 KiB of kernel code.
ifneq ($(VB_BOARD_DEFINE),)
export __CONFIG_ROM_FREERTOS := n
endif

ifeq ($(NETWORK_ONLY),y)

# Current newlib already declares the GCC 32-bit types consistently. The old
# SDK override redefines compiler builtins and conflicts with modern sys/types.
export __CONFIG_LIBC_REDEFINE_GCC_INT32_TYPE := n

# The xpack/newlib headers expose a host-style fd_set through sys/types.h.
# lwIP 1.4.1 owns fd_set on the XR872 target and intentionally replaces the
# FD_* macros, so hide newlib's declaration for every SDK library compile.
CONFIG_SYMBOLS += -D_WINSOCKAPI_

# GCC 10 diagnoses several legacy SDK constructs as errors.  Keep the SDK's
# original -Werror policy while downgrading only these known compatibility
# warnings.  They are symbols here because each library makefile appends its
# own CC_FLAGS and must retain those per-library options.
CONFIG_SYMBOLS += -Wno-error=stringop-truncation
CONFIG_SYMBOLS += -Wno-error=address-of-packed-member
CONFIG_SYMBOLS += -Wno-error=misleading-indentation

endif
