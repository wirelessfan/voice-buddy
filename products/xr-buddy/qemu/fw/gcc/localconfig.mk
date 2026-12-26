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
