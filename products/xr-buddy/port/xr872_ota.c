/* xr872_ota.c — vb_ota_ops_t on the SDK ping-pong OTA (see xr872_ota.h). */
#include "xr872_ota.h"

#include "vb_log.h"
#include "xr872_flash.h"

#include "image/image.h"
#include "ota/ota.h"

#include <string.h>

#define VB_OTA_TAG "ota"

#define VB_GOLDEN_MAGIC    0x444C4F47u /* "GOLD" */
#define VB_GOLDEN_VERSION  1u

typedef struct vb_golden_hdr {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t len;
    uint32_t crc;
    uint8_t  pad[VB_XR872_OTA_GOLDEN_HDR_SIZE - 16u];
} vb_golden_hdr_t;

static vb_xr872_ota_t *g_active;
static const vb_ota_ops_t g_xr872_ota_ops;

/* Link seam: libota's ota_get_image() references the URL/file transfer
 * helpers (ota_file.o -> FatFs, ota_http.o -> HTTPClient -> second mbed TLS
 * configuration). The port feeds ota_push_data() itself, so the URL path is
 * not used; these weak-overriding definitions keep the two heavy helper
 * objects out of the image. ota_get_image() reports OTA_STATUS_ERROR. */
ota_status_t ota_update_file_init(void *url)
{
    (void)url;
    return OTA_STATUS_ERROR;
}

ota_status_t ota_update_file_get(uint8_t *buf, uint32_t buf_size,
                                 uint32_t *recv_size, uint8_t *eof_flag)
{
    (void)buf; (void)buf_size; (void)recv_size; (void)eof_flag;
    return OTA_STATUS_ERROR;
}

ota_status_t ota_update_http_init(void *url)
{
    (void)url;
    return OTA_STATUS_ERROR;
}

ota_status_t ota_update_http_get(uint8_t *buf, uint32_t buf_size,
                                 uint32_t *recv_size, uint8_t *eof_flag)
{
    (void)buf; (void)buf_size; (void)recv_size; (void)eof_flag;
    return OTA_STATUS_ERROR;
}

void vb_xr872_ota_init(vb_xr872_ota_t *ctx)
{
    if (ctx == NULL) return;
    memset(ctx, 0, sizeof(*ctx));
}

const vb_ota_ops_t *vb_xr872_ota_ops(void)
{
    return &g_xr872_ota_ops;
}

void vb_xr872_ota_stats(const vb_xr872_ota_t *ctx, vb_xr872_ota_stats_t *stats)
{
    if (stats == NULL) return;
    if (ctx == NULL) {
        memset(stats, 0, sizeof(*stats));
        return;
    }
    *stats = ctx->stats;
}

/* Check the boot header written by mkimage -O against the frozen geometry.
 * *out_ok is set to 0 first and to 1 only when every check passed. */
static int ota_layout_check_internal(uint8_t *out_ok)
{
    section_header_t sh;
    uint32_t ota_flash, ota_size, ota_addr, img_max_k, xz_k;
    uint32_t bl_size;

    if (out_ok != NULL) *out_ok = 0u;
    if (vb_xr872_flash_read(0u, &sh, sizeof(sh)) != VB_OK) return VB_ERR_IO;
    if (image_check_header(&sh) != IMAGE_VALID) return VB_ERR_NOT_SUPPORTED;

    bl_size = sh.next_addr;
    /* priv[0] = ota_flash | (ota_size << 8); priv[1] = ota_addr;
     * priv[2] = img_max_size(K) | (xz_max_size(K) << 16). */
    ota_flash = sh.priv[0] & 0xFFu;
    ota_size = (sh.priv[0] >> 8) & 0xFFFFFFu;
    ota_addr = sh.priv[1];
    img_max_k = sh.priv[2] & 0xFFFFu;
    xz_k = sh.priv[2] >> 16;

    if (ota_flash == 0xFFu) ota_flash = VB_XR872_FLASH_DEV;
    if (ota_flash != VB_XR872_FLASH_DEV) return VB_ERR_NOT_SUPPORTED;
    if (bl_size != VB_XR872_FLASH_BOOT_SIZE) return VB_ERR_NOT_SUPPORTED;
    if (ota_addr != VB_XR872_FLASH_OTA_ADDR ||
        ota_size != VB_XR872_FLASH_OTA_SIZE) return VB_ERR_NOT_SUPPORTED;
    (void)xz_k; /* xz policy (0xFFFF) is the ping-pong build this port targets */
    if (img_max_k == IMAGE_INVALID_SIZE || img_max_k < 64u ||
        (img_max_k - bl_size / 1024u) * 1024u != VB_XR872_FLASH_SLOT_BODY_SIZE)
        return VB_ERR_NOT_SUPPORTED;
    /* ping-pong layout (image.c image_init()):
     *   addr[0] = bl_size                     (0x8000)
     *   addr[1] = ota_addr + ota_size         (0x101000)
     * slots must not overlap the OTA/sysinfo areas or each other. */
    if (bl_size != VB_XR872_FLASH_IMAGE0_BODY ||
        ota_addr + ota_size != VB_XR872_FLASH_IMAGE1_ADDR ||
        VB_XR872_FLASH_IMAGE1_ADDR + VB_XR872_FLASH_SLOT_BODY_SIZE !=
            VB_XR872_FLASH_IMAGE1_END)
        return VB_ERR_NOT_SUPPORTED;
    if (out_ok != NULL) *out_ok = 1u;
    return VB_OK;
}

int vb_xr872_ota_layout_check(void)
{
    return ota_layout_check_internal(NULL);
}

static int ota_begin(void *c, uint32_t image_size)
{
    vb_xr872_ota_t *ctx = (vb_xr872_ota_t *)c;
    const image_ota_param_t *iop;
    uint32_t bl;
    int rc;

    if (ctx == NULL) return VB_ERR_INVALID_ARG;
    if (image_size == 0u) return VB_ERR_INVALID_ARG;
    if (ctx->in_progress) return VB_ERR_BUSY;

    ctx->stats.begins++;
    ctx->layout_ok = 0u;
    rc = ota_layout_check_internal(&ctx->layout_ok);
    if (rc != VB_OK) {
        ctx->stats.begin_failures++;
        VB_LOG(VB_LOG_WARN, VB_OTA_TAG, "layout not OTA-capable: %d", rc);
        return rc;
    }
    bl = VB_XR872_FLASH_BOOT_SIZE;
    if (image_size <= bl) {
        ctx->stats.begin_failures++;
        return VB_ERR_INVALID_ARG;
    }
    if (image_size - bl > VB_XR872_FLASH_SLOT_BODY_SIZE) {
        ctx->stats.begin_failures++;
        VB_LOG(VB_LOG_WARN, VB_OTA_TAG, "image %u > slot %u",
               (unsigned)image_size, (unsigned)(VB_XR872_FLASH_SLOT_BODY_SIZE + bl));
        return VB_XR872_OTA_ERR_SPACE;
    }
    iop = image_get_ota_param();
    if (iop == NULL || iop->running_seq >= IMAGE_SEQ_NUM) {
        ctx->stats.begin_failures++;
        return VB_ERR_STATE;
    }
    ctx->target_seq = (iop->running_seq == 0u) ? 1u : 0u;
    ctx->target_addr = (ctx->target_seq == 0u) ? VB_XR872_FLASH_IMAGE0_BODY
                                               : VB_XR872_FLASH_IMAGE1_ADDR;
    ctx->target_size = VB_XR872_FLASH_SLOT_BODY_SIZE;
    ctx->expected_size = image_size;
    ctx->written = 0u;
    ctx->switched = 0u;

    if (ota_push_init() != OTA_STATUS_OK) {
        ctx->stats.begin_failures++;
        return VB_XR872_OTA_ERR_IO;
    }
    if (ota_set_skip_size((int32_t)bl) != OTA_STATUS_OK) {
        ctx->stats.begin_failures++;
        (void)ota_push_stop();
        return VB_XR872_OTA_ERR_IO;
    }
    if (ota_push_start() != OTA_STATUS_OK) {
        ctx->stats.begin_failures++;
        (void)ota_push_stop();
        VB_LOG(VB_LOG_ERROR, VB_OTA_TAG, "erase target slot failed");
        return VB_XR872_OTA_ERR_IO;
    }
    ctx->in_progress = 1u;
    g_active = ctx;
    return VB_OK;
}

static int ota_write(void *c, const uint8_t *chunk, uint16_t len)
{
    vb_xr872_ota_t *ctx = (vb_xr872_ota_t *)c;

    if (ctx == NULL) return VB_ERR_INVALID_ARG;
    if (!ctx->in_progress || g_active != ctx) return VB_ERR_STATE;
    if (chunk == NULL || len == 0u) return VB_ERR_INVALID_ARG;
    if ((uint32_t)len > ctx->expected_size - ctx->written) {
        return VB_ERR_INVALID_ARG;
    }
    if (ota_push_data((uint8_t *)chunk, (uint32_t)len) != OTA_STATUS_OK) {
        VB_LOG(VB_LOG_WARN, VB_OTA_TAG, "write failed at %u/%u",
               (unsigned)ctx->written, (unsigned)ctx->expected_size);
        return VB_XR872_OTA_ERR_IO;
    }
    ctx->written += (uint32_t)len;
    ctx->stats.bytes_written += (uint32_t)len;
    return VB_OK;
}

static int ota_verify_and_switch(void *c)
{
    vb_xr872_ota_t *ctx = (vb_xr872_ota_t *)c;
    ota_status_t st;

    if (ctx == NULL) return VB_ERR_INVALID_ARG;
    if (!ctx->in_progress || g_active != ctx) return VB_ERR_STATE;
    if (ctx->written != ctx->expected_size) return VB_ERR_STATE;

    ctx->stats.verifies++;
    st = ota_push_finish();
    /* finish() leaves the SDK push session open; always close it (the SDK
     * itself calls image_set_cfg only when the checks passed). */
    (void)ota_push_stop();
    ctx->in_progress = 0u;
    g_active = NULL;
    if (st != OTA_STATUS_OK) {
        ctx->stats.verify_failures++;
        VB_LOG(VB_LOG_ERROR, VB_OTA_TAG, "verify_and_switch failed (boot target unchanged)");
        return VB_XR872_OTA_ERR_VERIFY;
    }
    ctx->stats.switches++;
    ctx->switched = 1u;
    return VB_OK;
}

static int ota_confirm(void *c)
{
    if (c == NULL) return VB_ERR_INVALID_ARG;
    /* XR872 has no trial/confirm state: a verified slot is permanent. */
    return VB_OK;
}

static int ota_abort(void *c)
{
    vb_xr872_ota_t *ctx = (vb_xr872_ota_t *)c;

    if (ctx == NULL) return VB_ERR_INVALID_ARG;
    if (!ctx->in_progress) return VB_OK;
    (void)ota_push_stop();
    ctx->in_progress = 0u;
    ctx->written = 0u;
    if (g_active == ctx) g_active = NULL;
    ctx->stats.aborts++;
    return VB_OK;
}

static int ota_get_info(void *c, vb_ota_info_t *out)
{
    if (c == NULL || out == NULL) return VB_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    out->state = VB_OTA_IDLE;
    out->rollback_supported = false;
    out->image_size = image_get_size();
    out->version[0] = '\0';
    return VB_OK;
}

static const vb_ota_ops_t g_xr872_ota_ops = {
    ota_begin,
    ota_write,
    ota_verify_and_switch,
    ota_confirm,
    NULL, /* rollback: not supported on XR872 */
    ota_abort,
    ota_get_info
};

/* ---- golden image copy ---- */

static int golden_read_hdr(vb_golden_hdr_t *h)
{
    if (vb_xr872_flash_read(VB_XR872_FLASH_GOLDEN_ADDR, h, sizeof(*h)) != VB_OK)
        return VB_ERR_IO;
    if (h->magic != VB_GOLDEN_MAGIC || h->version != VB_GOLDEN_VERSION ||
        h->len == 0u || h->len > VB_XR872_FLASH_GOLDEN_SIZE - VB_XR872_OTA_GOLDEN_HDR_SIZE)
        return VB_ERR_NOT_READY;
    return VB_OK;
}

static int golden_crc(const vb_golden_hdr_t *h, uint32_t *crc_out)
{
    uint8_t buf[256];
    uint32_t CRC = 0u;
    uint32_t off = 0u;
    uint32_t base = VB_XR872_FLASH_GOLDEN_ADDR + VB_XR872_OTA_GOLDEN_HDR_SIZE;

    while (off < h->len) {
        uint32_t n = h->len - off;
        if (n > sizeof(buf)) n = sizeof(buf);
        if (vb_xr872_flash_read(base + off, buf, n) != VB_OK) return VB_ERR_IO;
        CRC = vb_xr872_crc32(CRC, buf, n);
        off += n;
    }
    *crc_out = CRC;
    return VB_OK;
}

int vb_xr872_ota_golden_info(vb_xr872_ota_golden_info_t *out)
{
    vb_golden_hdr_t h;
    uint32_t crc = 0u;
    int rc;

    if (out == NULL) return VB_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    rc = golden_read_hdr(&h);
    if (rc != VB_OK) return rc;
    out->len = h.len;
    out->crc = h.crc;
    rc = golden_crc(&h, &crc);
    if (rc != VB_OK) return rc;
    out->valid = (crc == h.crc) ? 1u : 0u;
    return out->valid ? VB_OK : VB_ERR_IO;
}

int vb_xr872_ota_golden_store(const uint8_t *img, uint32_t len)
{
    vb_xr872_ota_t probe;
    vb_golden_hdr_t h;
    uint32_t total, erase_len, crc, off;
    uint32_t base = VB_XR872_FLASH_GOLDEN_ADDR + VB_XR872_OTA_GOLDEN_HDR_SIZE;
    int rc;

    if (img == NULL || len == 0u ||
        len > VB_XR872_FLASH_GOLDEN_SIZE - VB_XR872_OTA_GOLDEN_HDR_SIZE)
        return VB_ERR_INVALID_ARG;
    /* The golden copy must stay installable by golden_restore(): a valid
     * single-slot image (bootloader 32 KiB + body <= 988 KiB). */
    if (len <= VB_XR872_FLASH_BOOT_SIZE ||
        len - VB_XR872_FLASH_BOOT_SIZE > VB_XR872_FLASH_SLOT_BODY_SIZE)
        return VB_XR872_OTA_ERR_SPACE;
    memset(&probe, 0, sizeof(probe));
    rc = ota_layout_check_internal(&probe.layout_ok);
    if (rc != VB_OK) return rc;

    crc = vb_xr872_crc32(0u, img, len);
    total = VB_XR872_OTA_GOLDEN_HDR_SIZE + len;
    erase_len = (total + 4095u) & ~4095u;
    rc = vb_xr872_flash_erase(VB_XR872_FLASH_GOLDEN_ADDR, erase_len);
    if (rc != VB_OK) return rc;

    /* Image body first, header last: a power loss before the header lands
     * leaves no valid header and golden_info() reports invalid. */
    for (off = 0u; off < len; ) {
        uint32_t n = len - off;
        if (n > 512u) n = 512u;
        rc = vb_xr872_flash_program(base + off, img + off, n);
        if (rc != VB_OK) return rc;
        off += n;
    }
    {
        uint8_t buf[256];
        uint32_t crc2 = 0u;
        off = 0u;
        while (off < len) {
            uint32_t n = len - off;
            if (n > sizeof(buf)) n = sizeof(buf);
            if (vb_xr872_flash_read(base + off, buf, n) != VB_OK)
                return VB_ERR_IO;
            crc2 = vb_xr872_crc32(crc2, buf, n);
            off += n;
        }
        if (crc2 != crc) return VB_ERR_IO;
    }
    memset(&h, 0, sizeof(h));
    h.magic = VB_GOLDEN_MAGIC;
    h.version = (uint16_t)VB_GOLDEN_VERSION;
    h.len = len;
    h.crc = crc;
    rc = vb_xr872_flash_program(VB_XR872_FLASH_GOLDEN_ADDR, (const uint8_t *)&h,
                                sizeof(h));
    if (rc != VB_OK) return rc;
    if (golden_read_hdr(&h) != VB_OK) return VB_ERR_IO;
    return (h.len == len && h.crc == crc) ? VB_OK : VB_ERR_IO;
}

int vb_xr872_ota_golden_restore(vb_xr872_ota_t *ctx)
{
    const vb_ota_ops_t *ops = &g_xr872_ota_ops;
    vb_golden_hdr_t h;
    uint8_t buf[512];
    uint32_t off = 0u;
    uint32_t base = VB_XR872_FLASH_GOLDEN_ADDR + VB_XR872_OTA_GOLDEN_HDR_SIZE;
    int rc;

    if (ctx == NULL) return VB_ERR_INVALID_ARG;
    if (ctx->in_progress) return VB_ERR_BUSY;
    rc = golden_read_hdr(&h);
    if (rc != VB_OK) return VB_XR872_OTA_ERR_GOLDEN;
    {
        uint32_t crc = 0u;
        if (golden_crc(&h, &crc) != VB_OK || crc != h.crc)
            return VB_XR872_OTA_ERR_GOLDEN;
    }
    rc = ops->begin(ctx, h.len);
    if (rc != VB_OK) return rc;
    while (off < h.len) {
        uint32_t n = h.len - off;
        if (n > sizeof(buf)) n = sizeof(buf);
        if (vb_xr872_flash_read(base + off, buf, n) != VB_OK) {
            (void)ops->abort(ctx);
            return VB_ERR_IO;
        }
        rc = ops->write(ctx, buf, (uint16_t)n);
        if (rc != VB_OK) {
            (void)ops->abort(ctx);
            return rc;
        }
        off += n;
    }
    rc = ops->verify_and_switch(ctx);
    if (rc != VB_OK) return rc;
    ctx->stats.golden_restores++;
    return VB_OK;
}
