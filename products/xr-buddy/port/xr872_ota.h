/* xr872_ota.h — vb_ota_ops_t on the XR872 ping-pong image slots + golden copy.
 *
 * Contract mapping (see sdk/common/docs/ota_port_mapping.md):
 *   begin             ota_push_init() + ota_push_start() (erases the non-running
 *                     slot at 0x101000 or 0x8000; boot metadata untouched)
 *   write             ota_push_data() (the SDK skips the 32 KiB bootloader part
 *                     of the image; port bounds the total to the slot size)
 *   verify_and_switch ota_push_finish(): image_check_sections() (header/data
 *                     checksum of every section) + verify data if the image
 *                     carries the 0x0055AAFF trailer (xr_system.img does not ->
 *                     OTA_VERIFY_NONE) -> image_set_cfg({seq, VERIFIED}) makes
 *                     the switch permanent at once; ota_push_stop() always runs
 *   confirm           idempotent VB_OK (XR872 has no trial/confirm state)
 *   rollback          not provided (NULL); rollback_supported is always false
 *   abort             ota_push_stop() (ota_deinit); boot metadata untouched
 *   get_info          state = IDLE, rollback_supported = false,
 *                     image_size = image_get_size(), version = ""
 *
 * Integrity is the SDK's section checksum validation; there is no signature
 * and no "unconfirmed rollback": once verify_and_switch succeeds the new slot
 * is the boot target and a later crash does not fall back. See
 * products/xr-buddy/config/FLASH_LAYOUT.md for the recovery plan (golden copy
 * + SDK bootloader fallback + UART download mode), which is NOT A/B rollback.
 *
 * OTA-capable builds must be linked with a boot header that carries the OTA
 * area (build the image with __CONFIG_OTA=y so mkimage -O writes priv[0]/[1]);
 * without it the port refuses begin() with VB_ERR_NOT_SUPPORTED. The frozen
 * geometry is checked against xr872_flash.h (OTA 4 KiB @ 0x100000, slots at
 * 0x8000 and 0x101000, 988 KiB body each).
 *
 * The SDK OTA functions use one global context (ota_priv, static in libota):
 * only one vb_xr872_ota_t may run an upgrade at a time. The context is owned
 * by the caller (firmware lifetime) and all calls are made from one task.
 */
#ifndef VB_XR872_OTA_H
#define VB_XR872_OTA_H

#include "vb_ota.h"
#include "xr872_flash.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Port-specific error offsets (all below VB_ERR_OTA_BASE). */
#define VB_XR872_OTA_ERR_VERIFY (VB_ERR_OTA_BASE - 1) /* section/verify failure */
#define VB_XR872_OTA_ERR_STATE  (VB_ERR_OTA_BASE - 2) /* internal state mismatch */
#define VB_XR872_OTA_ERR_IO     (VB_ERR_OTA_BASE - 3) /* flash/SDK IO failure */
#define VB_XR872_OTA_ERR_SPACE  (VB_ERR_OTA_BASE - 4) /* image larger than slot */
#define VB_XR872_OTA_ERR_GOLDEN (VB_ERR_OTA_BASE - 5) /* golden copy invalid */

#define VB_XR872_OTA_GOLDEN_HDR_SIZE 32u

typedef struct vb_xr872_ota_golden_info {
    uint32_t len;       /* stored image length in bytes */
    uint32_t crc;       /* CRC32 (vb_xr872_crc32) of the stored image */
    uint8_t valid;      /* 1 when a complete golden image passes its CRC */
} vb_xr872_ota_golden_info_t;

typedef struct vb_xr872_ota_stats {
    uint32_t begins;
    uint32_t begin_failures;
    uint32_t bytes_written;
    uint32_t verifies;
    uint32_t verify_failures;
    uint32_t switches;   /* verify_and_switch success (boot target changed) */
    uint32_t aborts;
    uint32_t golden_restores;
} vb_xr872_ota_stats_t;

typedef struct vb_xr872_ota {
    uint8_t in_progress;   /* begin succeeded, abort() not yet called */
    uint8_t layout_ok;     /* boot header carries the frozen slot geometry */
    uint8_t target_seq;    /* non-running slot being written */
    uint8_t switched;      /* last verify_and_switch changed the boot target */
    uint32_t expected_size;
    uint32_t written;
    uint32_t target_addr;
    uint32_t target_size;  /* bytes of image body accepted by the slot */
    vb_xr872_ota_stats_t stats;
} vb_xr872_ota_t;

/* Context reset (no SDK calls). The caller initialises the struct once. */
void vb_xr872_ota_init(vb_xr872_ota_t *ctx);
/* The vb_ota_ops_t view over this context (register as hooks.ota). */
const vb_ota_ops_t *vb_xr872_ota_ops(void);
void vb_xr872_ota_stats(const vb_xr872_ota_t *ctx, vb_xr872_ota_stats_t *stats);

/* Check the boot header's slot geometry against the frozen layout; returns
 * VB_OK when begin() is possible or VB_ERR_NOT_SUPPORTED. */
int vb_xr872_ota_layout_check(void);

/* ---- golden image copy (recovery, not automatic rollback) ---- */
/* Save an image (same bytes as xr_system.img) into the golden region, erasing
 * and verifying by CRC read-back. Returns VB_OK / VB_ERR_NOT_READY /
 * VB_ERR_INVALID_ARG. */
int vb_xr872_ota_golden_store(const uint8_t *img, uint32_t len);
/* Read and validate the golden header + CRC (reads the whole image once). */
int vb_xr872_ota_golden_info(vb_xr872_ota_golden_info_t *out);
/* Install the golden image into the non-running slot through the same
 * begin/write/verify_and_switch path (the switch takes effect on the next
 * boot). Does not reboot. Returns VB_OK or a negative status. */
int vb_xr872_ota_golden_restore(vb_xr872_ota_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* VB_XR872_OTA_H */
