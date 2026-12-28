/* xr872_flash.c — XR872 Flash probe, bounded access, scratch and NV config.
 *
 * See xr872_flash.h for the frozen 8 MB layout and write-safety rules. The
 * vendor SDK chip table has no W25Q64JV entry and falls back to a 128 MB
 * default, so this port never trusts the SDK size alone: the trusted capacity
 * is min(SDK reported, board 8 MB) and all writes stay inside the frozen map.
 */
#include "xr872_flash.h"

#include "vb_log.h"
#include "board_resources.h"

#include "driver/chip/hal_flash.h"
#include "driver/chip/flashchip/flash_chip.h"

#include <string.h>

#define VB_FLASH_TAG "flash"
#define VB_FLASH_OPEN_TIMEOUT_MS 5000u
#define VB_FLASH_ERASE_BLOCK      4096u

#define VB_NV_MAGIC      0x314E4256u /* "VBN1" */
#define VB_NV_VERSION    1u

typedef struct vb_nv_hdr {
    uint32_t magic;
    uint16_t version;
    uint16_t len;
    uint32_t seq;
    uint32_t crc;
    uint32_t reserved;
} vb_nv_hdr_t;
#define VB_NV_HDR_SIZE   ((uint32_t)sizeof(vb_nv_hdr_t))
typedef char vb_nv_hdr_size_check[(sizeof(vb_nv_hdr_t) == 20u) ? 1 : -1];

static vb_xr872_flash_info_t g_flash_info;
static int g_flash_probed;

uint32_t vb_xr872_crc32(uint32_t crc, const uint8_t *data, uint32_t len)
{
    /* zlib increment convention: crc32(0, data), then crc32(prev, more) */
    uint32_t c = crc ^ 0xFFFFFFFFu;
    uint32_t i;

    if (data == NULL) return crc;
    for (i = 0u; i < len; i++) {
        uint32_t b;
        c ^= data[i];
        for (b = 0u; b < 8u; b++) {
            c = (c & 1u) ? (c >> 1) ^ 0xEDB88320u : (c >> 1);
        }
    }
    return c ^ 0xFFFFFFFFu;
}

static uint32_t erase_bytes_from_mode(FlashEraseMode mode)
{
    switch (mode) {
    case FLASH_ERASE_4KB:  return 4096u;
    case FLASH_ERASE_32KB: return 32768u;
    case FLASH_ERASE_64KB: return 65536u;
    default:               return 0u;
    }
}

static void flash_probe_once(void)
{
    struct FlashDev *dev;
    struct FlashChip *chip;
    uint32_t jedec = 0u;
    uint32_t sdk_size = 0u;
    uint32_t erase = 0u;

    if (g_flash_probed) return;
    g_flash_probed = 1;
    memset(&g_flash_info, 0, sizeof(g_flash_info));

    dev = getFlashDev(VB_XR872_FLASH_DEV);
    if (dev == NULL || dev->chip == NULL) return;
    chip = dev->chip;
    sdk_size = chip->cfg.mSize;
    if (chip->minEraseSize != NULL) {
        erase = erase_bytes_from_mode(chip->minEraseSize(chip));
    }
    if (chip->jedecID != NULL && HAL_Flash_Open(VB_XR872_FLASH_DEV,
                                                   VB_FLASH_OPEN_TIMEOUT_MS) == HAL_OK) {
        uint32_t id = 0u;
        if (chip->jedecID(chip, &id) < 0) id = 0u;
        (void)HAL_Flash_Close(VB_XR872_FLASH_DEV);
        jedec = id & 0xFFFFFFu;
    }
    g_flash_info.jedec_id = jedec;
    g_flash_info.sdk_size = sdk_size;
    g_flash_info.erase_size = erase;
    g_flash_info.capacity = (sdk_size < VB_BOARD_FLASH_SIZE_BYTES) ? sdk_size
                                                                   : VB_BOARD_FLASH_SIZE_BYTES;
    g_flash_info.jedec_matched =
        (jedec == VB_XR872_FLASH_JEDEC_W25Q64JV) ? 1u : 0u;
    g_flash_info.sdk_chip_matched = (chip->cfg.mJedec != 0u) ? 1u : 0u;
    g_flash_info.writable =
        (g_flash_info.capacity >= VB_XR872_FLASH_MAP_END &&
         g_flash_info.erase_size == VB_FLASH_ERASE_BLOCK &&
         (jedec == VB_XR872_FLASH_JEDEC_W25Q64JV
#ifdef VB_XR872_QEMU
          /* The QEMU flashc model answers RDID with all zeros (generic SPI
           * NOR); only the QEMU build accepts an all-zero id for writes. */
          || jedec == 0u
#endif
         )) ? 1u : 0u;
}

int vb_xr872_flash_probe(vb_xr872_flash_info_t *out)
{
    if (out == NULL) return VB_ERR_INVALID_ARG;
    flash_probe_once();
    *out = g_flash_info;
    return (g_flash_info.capacity != 0u) ? VB_OK : VB_ERR_NOT_READY;
}

static int flash_ready(void)
{
    flash_probe_once();
    return g_flash_info.capacity != 0u;
}

static int flash_can_write(void)
{
    flash_probe_once();
    return g_flash_info.writable != 0u;
}

int vb_xr872_flash_read(uint32_t addr, void *buf, uint32_t len)
{
    HAL_Status rc;

    if (buf == NULL || len == 0u) return VB_ERR_INVALID_ARG;
    if (!flash_ready()) return VB_ERR_NOT_READY;
    if (addr > g_flash_info.capacity || len > g_flash_info.capacity - addr)
        return VB_ERR_INVALID_ARG;
    if (HAL_Flash_Open(VB_XR872_FLASH_DEV, VB_FLASH_OPEN_TIMEOUT_MS) != HAL_OK)
        return VB_ERR_BUSY;
    rc = HAL_Flash_Read(VB_XR872_FLASH_DEV, addr, (uint8_t *)buf, len);
    (void)HAL_Flash_Close(VB_XR872_FLASH_DEV);
    return (rc == HAL_OK) ? VB_OK : VB_ERR_IO;
}

int vb_xr872_flash_erase(uint32_t addr, uint32_t len)
{
    HAL_Status rc;

    if (len == 0u || (addr % VB_FLASH_ERASE_BLOCK) != 0u ||
        (len % VB_FLASH_ERASE_BLOCK) != 0u)
        return VB_ERR_INVALID_ARG;
    if (!flash_can_write()) return VB_ERR_NOT_READY;
    if (addr >= VB_XR872_FLASH_MAP_END || len > VB_XR872_FLASH_MAP_END - addr)
        return VB_ERR_INVALID_ARG;
    if (HAL_Flash_Open(VB_XR872_FLASH_DEV, VB_FLASH_OPEN_TIMEOUT_MS) != HAL_OK)
        return VB_ERR_BUSY;
    rc = HAL_Flash_Erase(VB_XR872_FLASH_DEV, FLASH_ERASE_4KB, addr,
                         len / VB_FLASH_ERASE_BLOCK);
    (void)HAL_Flash_Close(VB_XR872_FLASH_DEV);
    return (rc == HAL_OK) ? VB_OK : VB_ERR_IO;
}

int vb_xr872_flash_program(uint32_t addr, const uint8_t *buf, uint32_t len)
{
    HAL_Status rc;

    if (buf == NULL || len == 0u) return VB_ERR_INVALID_ARG;
    if (!flash_can_write()) return VB_ERR_NOT_READY;
    if (addr >= VB_XR872_FLASH_MAP_END || len > VB_XR872_FLASH_MAP_END - addr)
        return VB_ERR_INVALID_ARG;
    if (HAL_Flash_Open(VB_XR872_FLASH_DEV, VB_FLASH_OPEN_TIMEOUT_MS) != HAL_OK)
        return VB_ERR_BUSY;
    rc = HAL_Flash_Write(VB_XR872_FLASH_DEV, addr, buf, len);
    (void)HAL_Flash_Close(VB_XR872_FLASH_DEV);
    return (rc == HAL_OK) ? VB_OK : VB_ERR_IO;
}

int vb_xr872_flash_write_region(uint32_t region_addr, uint32_t region_size,
                                uint32_t addr, const uint8_t *buf, uint32_t len)
{
    uint32_t start, end;
    uint8_t verify[64];
    uint32_t off;
    int rc;

    if (buf == NULL || len == 0u || region_size == 0u ||
        (region_addr % VB_FLASH_ERASE_BLOCK) != 0u ||
        (region_size % VB_FLASH_ERASE_BLOCK) != 0u ||
        (addr % VB_FLASH_ERASE_BLOCK) != 0u ||
        (len % VB_FLASH_ERASE_BLOCK) != 0u)
        return VB_ERR_INVALID_ARG;
    if (addr < region_addr || addr - region_addr >= region_size ||
        len > region_size - (addr - region_addr))
        return VB_ERR_INVALID_ARG;
    start = addr;
    end = addr + len;
    rc = vb_xr872_flash_erase(start, end - start);
    if (rc != VB_OK) return rc;
    rc = vb_xr872_flash_program(addr, buf, len);
    if (rc != VB_OK) return rc;
    for (off = 0u; off < len; ) {
        uint32_t n = len - off;
        if (n > sizeof(verify)) n = sizeof(verify);
        rc = vb_xr872_flash_read(addr + off, verify, n);
        if (rc != VB_OK) return rc;
        if (memcmp(verify, buf + off, n) != 0) return VB_ERR_IO;
        off += n;
    }
    return VB_OK;
}

static int range_in(uint32_t base, uint32_t size, uint32_t off, uint32_t len)
{
    return off <= size && len <= size - off && base + off >= base &&
           base + size >= base;
}

int vb_xr872_flash_scratch_erase(void)
{
    return vb_xr872_flash_erase(VB_XR872_FLASH_SCRATCH_ADDR,
                                VB_XR872_FLASH_SCRATCH_SIZE);
}

int vb_xr872_flash_scratch_write(uint32_t offset, const void *buf, uint32_t len)
{
    if (buf == NULL || len == 0u ||
        !range_in(VB_XR872_FLASH_SCRATCH_ADDR, VB_XR872_FLASH_SCRATCH_SIZE,
                  offset, len))
        return VB_ERR_INVALID_ARG;
    return vb_xr872_flash_program(VB_XR872_FLASH_SCRATCH_ADDR + offset,
                                  (const uint8_t *)buf, len);
}

int vb_xr872_flash_scratch_read(uint32_t offset, void *buf, uint32_t len)
{
    if (buf == NULL || len == 0u ||
        !range_in(VB_XR872_FLASH_SCRATCH_ADDR, VB_XR872_FLASH_SCRATCH_SIZE,
                  offset, len))
        return VB_ERR_INVALID_ARG;
    return vb_xr872_flash_read(VB_XR872_FLASH_SCRATCH_ADDR + offset, buf, len);
}

/* ---- NV device configuration: two-sector ping-pong ---- */

static int nv_sector_valid(uint32_t sector, uint32_t *seq, uint8_t *payload,
                           uint32_t *len)
{
    vb_nv_hdr_t h;
    uint8_t check[VB_XR872_FLASH_NV_PAYLOAD_MAX];
    uint32_t base = VB_XR872_FLASH_NV_ADDR + sector * VB_XR872_FLASH_NV_SECTOR_SIZE;

    if (vb_xr872_flash_read(base, &h, sizeof(h)) != VB_OK) return 0;
    if (h.magic != VB_NV_MAGIC || h.version != VB_NV_VERSION || h.len == 0u ||
        h.len > VB_XR872_FLASH_NV_PAYLOAD_MAX)
        return 0;
    if (vb_xr872_flash_read(base + VB_NV_HDR_SIZE, check, h.len) != VB_OK)
        return 0;
    if (vb_xr872_crc32(0u, check, h.len) != h.crc) return 0;
    if (payload != NULL) memcpy(payload, check, h.len);
    if (len != NULL) *len = h.len;
    if (seq != NULL) *seq = h.seq;
    return 1;
}

int vb_xr872_flash_nv_read(void *buf, uint32_t cap, uint32_t *len)
{
    uint32_t seq0 = 0u, seq1 = 0u, len0 = 0u, len1 = 0u;
    uint8_t p0[VB_XR872_FLASH_NV_PAYLOAD_MAX], p1[VB_XR872_FLASH_NV_PAYLOAD_MAX];
    int v0, v1;

    if (len == NULL || (buf == NULL && cap != 0u)) return VB_ERR_INVALID_ARG;
    *len = 0u;
    if (!flash_ready()) return VB_ERR_NOT_READY;
    v0 = nv_sector_valid(0u, &seq0, p0, &len0);
    v1 = nv_sector_valid(1u, &seq1, p1, &len1);
    if (!v0 && !v1) return VB_ERR_NOT_READY;
    if (v1 && (!v0 || (int32_t)(seq1 - seq0) > 0)) {
        if (cap < len1) return VB_ERR_INVALID_ARG;
        memcpy(buf, p1, len1);
        *len = len1;
    } else {
        if (cap < len0) return VB_ERR_INVALID_ARG;
        memcpy(buf, p0, len0);
        *len = len0;
    }
    return VB_OK;
}

int vb_xr872_flash_nv_write(const void *buf, uint32_t len)
{
    uint32_t seq0 = 0u, seq1 = 0u;
    int v0, v1;
    uint32_t target, seq;
    uint32_t base;
    vb_nv_hdr_t h;
    uint8_t check[VB_XR872_FLASH_NV_PAYLOAD_MAX];
    int rc;

    if (buf == NULL || len == 0u || len > VB_XR872_FLASH_NV_PAYLOAD_MAX)
        return VB_ERR_INVALID_ARG;
    if (!flash_can_write()) return VB_ERR_NOT_READY;
    v0 = nv_sector_valid(0u, &seq0, NULL, NULL);
    v1 = nv_sector_valid(1u, &seq1, NULL, NULL);
    if (v1 && (!v0 || (int32_t)(seq1 - seq0) > 0)) {
        seq = seq1 + 1u;
        target = 0u;
    } else if (v0) {
        seq = seq0 + 1u;
        target = 1u;
    } else {
        seq = 1u;
        target = 0u;
    }
    base = VB_XR872_FLASH_NV_ADDR + target * VB_XR872_FLASH_NV_SECTOR_SIZE;
    rc = vb_xr872_flash_erase(base, VB_XR872_FLASH_NV_SECTOR_SIZE);
    if (rc != VB_OK) return rc;
    /* Payload first and read back before the header: a power loss before the
     * header lands leaves the sector without a valid magic (same commit order
     * as the golden image). Only then write the header that makes the record
     * visible to nv_sector_valid(). */
    rc = vb_xr872_flash_program(base + VB_NV_HDR_SIZE, (const uint8_t *)buf, len);
    if (rc != VB_OK) return rc;
    if (vb_xr872_flash_read(base + VB_NV_HDR_SIZE, check, len) != VB_OK ||
        memcmp(check, buf, len) != 0)
        return VB_ERR_IO;
    memset(&h, 0, sizeof(h));
    h.magic = VB_NV_MAGIC;
    h.version = (uint16_t)VB_NV_VERSION;
    h.len = (uint16_t)len;
    h.seq = seq;
    h.crc = vb_xr872_crc32(0u, (const uint8_t *)buf, len);
    rc = vb_xr872_flash_program(base, (const uint8_t *)&h, sizeof(h));
    if (rc != VB_OK) return rc;
    if (!nv_sector_valid(target, NULL, NULL, NULL)) return VB_ERR_IO;
    return VB_OK;
}
