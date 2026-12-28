/* xr872_flash.h — XR872 Flash identification, frozen 8 MB layout, NV config and scratch.
 *
 * The layout below is frozen against the real board Flash (W25Q64JVSSIQ,
 * 64 Mbit = 8 MB, JEDEC 0xEF4017, 4 KiB minimum erase block; see
 * config/board_resources.h and config/FLASH_LAYOUT.md).  The vendor SDK chip
 * table does not list 0xEF4017 and falls back to its default 128 MB entry, so
 * every write path in this port bounds itself with the frozen board capacity
 * and the ranges below; the SDK values are reported for diagnostics only.
 *
 * Regions (Flash offset, bytes):
 *   0x000000  0x008000  32 KiB  bootloader (boot_XXM.bin + section header)
 *   0x008000  0x0F7000  988 KiB image slot 0 body (OTA area max_size 1020 KiB - 32 KiB)
 *   0x0FF000  0x001000    4 KiB sysinfo (PRJCONF_SYSINFO_ADDR, SDK fdcm)
 *   0x100000  0x001000    4 KiB OTA boot metadata (image_cfg_t, SDK fdcm; OTA addr 1024K)
 *   0x101000  0x0F7000  988 KiB image slot 1 body (non-running download slot / ping-pong)
 *   0x200000  0x010000   64 KiB scratch (bring-up / factory write tests only)
 *   0x210000  0x002000    8 KiB NV device config: two 4 KiB sectors, ping-pong
 *   0x220000  0x1E0000 1920 KiB golden image body (product recovery copy; see xr872_ota.h)
 *   ---------------------------------------------------------------
 *   0x400000             end of the frozen software map (rest of the 8 MB unused)
 *
 * Writes are only opened when the probe says so: the Flash capacity derived
 * from the board table is large enough and the JEDEC id is either the board
 * chip or the QEMU model's all-zero id (QEMU flashc does not answer RDID).
 * A different non-zero JEDEC id (wrong chip) is never written.
 */
#ifndef VB_XR872_FLASH_H
#define VB_XR872_FLASH_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_XR872_FLASH_DEV                 0u

#define VB_XR872_FLASH_BOOT_SIZE           0x00008000u  /* 32 KiB bootloader */
#define VB_XR872_FLASH_SLOT_BODY_SIZE      (988u * 1024u) /* image.cfg max_size 1020K - boot */
#define VB_XR872_FLASH_SYSINFO_ADDR        0x000FF000u
#define VB_XR872_FLASH_SYSINFO_SIZE        0x00001000u
#define VB_XR872_FLASH_OTA_ADDR            0x00100000u
#define VB_XR872_FLASH_OTA_SIZE            0x00001000u
#define VB_XR872_FLASH_IMAGE0_ADDR         0x00000000u
#define VB_XR872_FLASH_IMAGE0_BODY         0x00008000u
#define VB_XR872_FLASH_IMAGE1_ADDR         0x00101000u
#define VB_XR872_FLASH_IMAGE1_END          (VB_XR872_FLASH_IMAGE1_ADDR + VB_XR872_FLASH_SLOT_BODY_SIZE)
#define VB_XR872_FLASH_SCRATCH_ADDR        0x00200000u
#define VB_XR872_FLASH_SCRATCH_SIZE        0x00010000u  /* 64 KiB */
#define VB_XR872_FLASH_NV_ADDR             0x00210000u
#define VB_XR872_FLASH_NV_SIZE             0x00002000u  /* two 4 KiB sectors */
#define VB_XR872_FLASH_NV_SECTOR_SIZE      0x00001000u
#define VB_XR872_FLASH_GOLDEN_ADDR         0x00220000u
#define VB_XR872_FLASH_GOLDEN_SIZE         0x001E0000u  /* 1.875 MiB */
#define VB_XR872_FLASH_MAP_END             0x00400000u

#define VB_XR872_FLASH_NV_PAYLOAD_MAX      256u

/* JEDEC RDID value as stored by the SDK (low byte = manufacturer first byte):
 * W25Q64JV returns EF 40 17 -> 0x001740EF.  board_resources.h keeps the usual
 * 0xEF4017 spelling; both denote the same chip. */
#define VB_XR872_FLASH_JEDEC_W25Q64JV 0x001740EFu

typedef struct vb_xr872_flash_info {
    uint32_t jedec_id;       /* RDID bytes as the SDK stores them (0 = no answer) */
    uint32_t sdk_size;       /* dev->chip->cfg.mSize as reported by the SDK chip table */
    uint32_t capacity;       /* min(sdk_size, board 8 MB): the only size this port trusts */
    uint32_t erase_size;     /* smallest erase block in bytes (0 = not reported) */
    uint8_t jedec_matched;   /* jedec_id == VB_XR872_FLASH_JEDEC_W25Q64JV */
    uint8_t sdk_chip_matched;/* SDK table matched the chip (mJedec != 0) */
    uint8_t writable;        /* 1 when the frozen map below may be written */
} vb_xr872_flash_info_t;

/* Read the chip identification and the frozen layout capability. Does not
 * modify Flash. Returns VB_OK or a negative status when no Flash device is
 * attached (VB_ERR_NOT_READY). */
int vb_xr872_flash_probe(vb_xr872_flash_info_t *out);

/* CRC32 (IEEE 802.3, reflected 0xEDB88320), incremental: pass the previous
 * return value to continue; seed 0 starts a new CRC. */
uint32_t vb_xr872_crc32(uint32_t crc, const uint8_t *data, uint32_t len);

/* Raw bounded Flash access (device 0). Reads may go anywhere below the
 * trusted capacity; erase/program only inside the frozen map (up to
 * VB_XR872_FLASH_MAP_END) and only when probe says writable. All functions
 * run on the calling task and block for Flash operations. */
int vb_xr872_flash_read(uint32_t addr, void *buf, uint32_t len);
int vb_xr872_flash_erase(uint32_t addr, uint32_t len); /* addr/len 4 KiB aligned */
int vb_xr872_flash_program(uint32_t addr, const uint8_t *buf, uint32_t len);
/* Erase then program a range inside one frozen region (see the offsets above);
 * verifies by reading back. */
int vb_xr872_flash_write_region(uint32_t region_addr, uint32_t region_size,
                                uint32_t addr, const uint8_t *buf, uint32_t len);

/* Scratch region: bring-up/factory write test target only. scratch_erase
 * erases the entire 64 KiB region; scratch_write only programs (the range
 * must be erased first). */
int vb_xr872_flash_scratch_erase(void);
int vb_xr872_flash_scratch_write(uint32_t offset, const void *buf, uint32_t len);
int vb_xr872_flash_scratch_read(uint32_t offset, void *buf, uint32_t len);

/* NV device config: small power-loss-tolerant record in the two-sector
 * ping-pong area. Writes erase the inactive sector, program header+payload
 * and verify by read-back; a power loss leaves either the previous record or
 * the new complete record. read returns VB_ERR_NOT_READY when neither
 * sector holds a valid record. payload len 1..VB_XR872_FLASH_NV_PAYLOAD_MAX. */
int vb_xr872_flash_nv_read(void *buf, uint32_t cap, uint32_t *len);
int vb_xr872_flash_nv_write(const void *buf, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* VB_XR872_FLASH_H */
