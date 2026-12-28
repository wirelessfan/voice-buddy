/*
 * p5_main.c — P5 PM / Flash / NV / OTA guest self-test (VB_APP=p5, QEMU).
 *
 * Runs on the QEMU xr872 machine with the 8 MiB flash model loaded from the
 * P5 fixture (qemu/tools/make_ota_fixture.py): boot header with the frozen
 * OTA geometry at 0, slot-0 image at 0x8000, OTA cfg VERIFIED seq 0 at
 * 0x100000, candidate image at 0x300000.
 *
 *   Flash    probe (8 MiB capacity, 4 KiB erase, QEMU all-zero JEDEC), raw
 *            read/erase/program bounds, scratch erase/program/read-back and
 *            out-of-range rejection
 *   NV       two-sector ping-pong write/read, newer sequence preferred,
 *            corrupted newest sector falls back to the older record, CRC32
 *   OTA      layout check, get_info (IDLE, rollback_supported false),
 *            begin/write/verify_and_switch success, bad-target/overflow/
 *            argument/busy rejections, corrupted image rejected with boot
 *            config unchanged, abort idempotent, confirm idempotent, golden
 *            store/info/restore and golden CRC corruption refusal, vb_ota_sm
 *            full upgrade -> ARMED with rollback_supported=false
 *   PM       get_info capabilities (LIGHT/STANDBY on QEMU, DEEP not
 *            advertised), vb_pm_sm init/lock blocking/sleep/wake event,
 *            invalid argument and unsupported combinations, enter every
 *            source combination (GPIO/RTC/WIFI), wake mapping table, stats
 *
 * Context: main task after platform_init(); the fixture's slot-1, scratch,
 * NV and golden areas are the only ones modified. The last line printed is
 * "[p5] result=<n>" followed by a semihosting exit (0 pass, 1 fail).
 */
#include <stdio.h>
#include <string.h>

#include "common/framework/platform_init.h"
#include "kernel/os/os.h"
#include "driver/chip/hal_wakeup.h"
#include "image/image.h"

#include "xr872_osal.h"
#include "xr872_flash.h"
#include "xr872_ota.h"
#include "xr872_pm.h"
#include "vb_pm_sm.h"
#include "vb_ota_sm.h"

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("[p5] FAIL %s (line %d)\n", #cond, __LINE__);              \
            return -1;                                                        \
        }                                                                     \
    } while (0)

static uint8_t g_big[4096];
static uint8_t g_src[512];
static uint8_t g_img_copy[0x9000]; /* candidate image staging (33 KiB) */

/* ---- Flash / NV ---- */
static int check_flash(void)
{
    vb_xr872_flash_info_t info;
    uint8_t buf[64];
    unsigned i;

    memset(&info, 0, sizeof(info));
    CHECK(vb_xr872_flash_probe(&info) == VB_OK);
    printf("[p5] flash: jedec=%06x sdk_size=%u cap=%u erase=%u "
           "matched=%u sdk_chip=%u writable=%u\n",
           (unsigned)info.jedec_id, (unsigned)info.sdk_size,
           (unsigned)info.capacity, (unsigned)info.erase_size,
           (unsigned)info.jedec_matched, (unsigned)info.sdk_chip_matched,
           (unsigned)info.writable);
    CHECK(info.capacity == 8u * 1024u * 1024u);
    CHECK(info.erase_size == 4096u);
    CHECK(info.writable == 1u);
    CHECK(info.sdk_chip_matched == 0u); /* SDK table falls back to default */

    /* raw bounds */
    CHECK(vb_xr872_flash_read(0u, buf, 64u) == VB_OK);
    CHECK(buf[0] == 'A' && buf[1] == 'W' && buf[2] == 'I' && buf[3] == 'H');
    CHECK(vb_xr872_flash_read(info.capacity - 64u, buf, 64u) == VB_OK);
    CHECK(vb_xr872_flash_read(info.capacity - 64u, buf, 65u) == VB_ERR_INVALID_ARG);
    CHECK(vb_xr872_flash_erase(0x400001u, 4096u) == VB_ERR_INVALID_ARG);
    CHECK(vb_xr872_flash_erase(0x400000u, 4096u) == VB_ERR_INVALID_ARG);
    CHECK(vb_xr872_flash_program(0x400000u, buf, 4u) == VB_ERR_INVALID_ARG);
    CHECK(vb_xr872_flash_read(0u, NULL, 4u) == VB_ERR_INVALID_ARG);

    /* scratch: erase, program, read back, bounds */
    printf("[p5] flash: scratch erase\n");
    CHECK(vb_xr872_flash_scratch_erase() == VB_OK);
    memset(buf, 0, sizeof(buf));
    CHECK(vb_xr872_flash_scratch_read(0u, buf, 64u) == VB_OK);
    CHECK(buf[0] == 0xFF && buf[63] == 0xFF);
    for (i = 0; i < 64u; i++) buf[i] = (uint8_t)(0xA5u ^ i);
    printf("[p5] flash: scratch write\n");
    CHECK(vb_xr872_flash_scratch_write(0x1000u, buf, 64u) == VB_OK);
    memset(g_big, 0, sizeof(g_big));
    printf("[p5] flash: scratch read\n");
    CHECK(vb_xr872_flash_scratch_read(0x1000u, g_big, 64u) == VB_OK);
    printf("[p5] flash: scratch compare\n");
    CHECK(memcmp(g_big, buf, 64u) == 0);
    CHECK(vb_xr872_flash_scratch_write(VB_XR872_FLASH_SCRATCH_SIZE - 4u, buf, 5u) ==
          VB_ERR_INVALID_ARG);
    CHECK(vb_xr872_flash_scratch_read(VB_XR872_FLASH_SCRATCH_SIZE, buf, 1u) ==
          VB_ERR_INVALID_ARG);
    /* write_region erases before programming: only 4 KiB aligned ranges are
     * accepted so a partial-sector call can never wipe data before addr */
    CHECK(vb_xr872_flash_write_region(VB_XR872_FLASH_SCRATCH_ADDR,
                                      VB_XR872_FLASH_SCRATCH_SIZE,
                                      VB_XR872_FLASH_SCRATCH_ADDR + 16u, buf,
                                      64u) == VB_ERR_INVALID_ARG);
    CHECK(vb_xr872_flash_write_region(VB_XR872_FLASH_SCRATCH_ADDR,
                                      VB_XR872_FLASH_SCRATCH_SIZE,
                                      VB_XR872_FLASH_SCRATCH_ADDR + 4096u, buf,
                                      100u) == VB_ERR_INVALID_ARG);
    memset(g_big, 0x5A, sizeof(g_big));
    CHECK(vb_xr872_flash_write_region(VB_XR872_FLASH_SCRATCH_ADDR,
                                      VB_XR872_FLASH_SCRATCH_SIZE,
                                      VB_XR872_FLASH_SCRATCH_ADDR + 8192u, g_big,
                                      4096u) == VB_OK);
    CHECK(vb_xr872_flash_scratch_read(8192u, g_big, 64u) == VB_OK);
    CHECK(g_big[0] == 0x5Au && g_big[63] == 0x5Au);
    /* NOR program only clears bits: programming over a written byte reads
     * back as the AND of old and new bits */
    buf[0] ^= 0xFFu;
    CHECK(vb_xr872_flash_scratch_write(0x1000u, buf, 1u) == VB_OK);
    CHECK(vb_xr872_flash_scratch_read(0x1000u, g_big, 1u) == VB_OK);
    CHECK(g_big[0] == (uint8_t)((0xA5u ^ 0xFFu) & 0xA5u));
    (void)vb_xr872_flash_scratch_erase();
    return 0;
}

static int check_nv(void)
{
    uint8_t payload[40], out[64];
    uint32_t len = 0u;
    uint32_t i;

    CHECK(vb_xr872_crc32(0u, (const uint8_t *)"123456789", 9u) == 0xCBF43926u);
    CHECK(vb_xr872_flash_nv_read(out, sizeof(out), &len) == VB_ERR_NOT_READY);

    for (i = 0; i < sizeof(payload); i++) payload[i] = (uint8_t)(i * 3u + 1u);
    CHECK(vb_xr872_flash_nv_write(payload, sizeof(payload)) == VB_OK);
    memset(out, 0, sizeof(out));
    len = 0u;
    CHECK(vb_xr872_flash_nv_read(out, sizeof(out), &len) == VB_OK);
    CHECK(len == sizeof(payload) && memcmp(out, payload, len) == 0);

    /* second write goes to the other sector; both sectors carry a record and
     * the read returns the newer sequence */
    for (i = 0; i < sizeof(payload); i++) payload[i] = (uint8_t)(0x80u + i);
    CHECK(vb_xr872_flash_nv_write(payload, 16u) == VB_OK);
    memset(out, 0, sizeof(out));
    len = 0u;
    CHECK(vb_xr872_flash_nv_read(out, sizeof(out), &len) == VB_OK);
    CHECK(len == 16u && memcmp(out, payload, 16u) == 0);
    CHECK(vb_xr872_flash_nv_read(out, 8u, &len) == VB_ERR_INVALID_ARG);
    CHECK(vb_xr872_flash_nv_write(payload, 0u) == VB_ERR_INVALID_ARG);
    CHECK(vb_xr872_flash_nv_write(payload, VB_XR872_FLASH_NV_PAYLOAD_MAX + 1u) ==
          VB_ERR_INVALID_ARG);

    /* corrupt the newest record's payload byte (seq 2 lives in sector 1):
     * the read falls back to the older valid record (seq 1, 40 bytes) */
    CHECK(vb_xr872_flash_read(VB_XR872_FLASH_NV_ADDR + VB_XR872_FLASH_NV_SECTOR_SIZE,
                              g_big, 4096u) == VB_OK);
    g_big[20u + 8u] ^= 0x01u; /* header 20 B (packed struct), payload +8 */
    CHECK(vb_xr872_flash_erase(VB_XR872_FLASH_NV_ADDR + VB_XR872_FLASH_NV_SECTOR_SIZE,
                               4096u) == VB_OK);
    CHECK(vb_xr872_flash_program(VB_XR872_FLASH_NV_ADDR + VB_XR872_FLASH_NV_SECTOR_SIZE,
                                 g_big, 4096u) == VB_OK);
    memset(out, 0, sizeof(out));
    len = 0u;
    CHECK(vb_xr872_flash_nv_read(out, sizeof(out), &len) == VB_OK);
    CHECK(len == 40u && out[0] == 0x01u);
    return 0;
}

/* ---- OTA ---- */
static int check_ota(void)
{
    vb_xr872_ota_t ota;
    const vb_ota_ops_t *ops = vb_xr872_ota_ops();
    vb_ota_info_t info;
    vb_xr872_ota_stats_t st;
    vb_ota_sm_cfg_t scfg;
    image_cfg_t cfg;
    uint32_t img_len = 0u;
    uint32_t off;
    uint8_t hdr[64];
    int rc;

    CHECK(ops != NULL && ops->rollback == NULL);
    vb_xr872_ota_init(&ota);
    CHECK(vb_xr872_ota_layout_check() == VB_OK);
    CHECK(ops->get_info(&ota, &info) == VB_OK);
    CHECK(info.state == VB_OTA_IDLE && info.rollback_supported == false);
    CHECK(info.image_size > 0u);
    CHECK(ops->confirm(&ota) == VB_OK); /* idempotent */

    /* find the candidate image length from its app section header */
    CHECK(vb_xr872_flash_read(0x300000u, hdr, sizeof(hdr)) == VB_OK);
    CHECK(hdr[0] == 'A' && hdr[1] == 'W' && hdr[2] == 'I' && hdr[3] == 'H');
    {
        uint32_t app_size, boot_next;
        uint8_t app_hdr[64];

        memcpy(&boot_next, hdr + 32u, 4u); /* boot section next_addr */
        CHECK(boot_next == 0x8000u);
        CHECK(vb_xr872_flash_read(0x300000u + boot_next, app_hdr, sizeof(app_hdr)) == VB_OK);
        memcpy(&app_size, app_hdr + 12u, 4u); /* app section data_size */
        img_len = boot_next + 64u + app_size;
    }
    printf("[p5] ota: candidate image %u bytes\n", (unsigned)img_len);
    CHECK(img_len > 0x8000u && img_len < sizeof(g_img_copy));

    /* argument / state rejections */
    CHECK(ops->begin(&ota, 0u) == VB_ERR_INVALID_ARG);
    CHECK(ops->begin(&ota, 0x8000u) == VB_ERR_INVALID_ARG); /* only bootloader */
    CHECK(ops->begin(&ota, VB_XR872_FLASH_SLOT_BODY_SIZE + 0x8000u + 1u) ==
          VB_XR872_OTA_ERR_SPACE);
    /* stage the candidate image once before the corrupted-source test */
    for (off = 0u; off < img_len; ) {
        uint32_t n = img_len - off;
        if (n > 512u) n = 512u;
        CHECK(vb_xr872_flash_read(0x300000u + off, &g_img_copy[off], n) == VB_OK);
        off += n;
    }
    CHECK(ops->write(&ota, hdr, 16u) == VB_ERR_STATE);
    CHECK(ops->verify_and_switch(&ota) == VB_ERR_STATE);
    CHECK(ops->abort(&ota) == VB_OK); /* idempotent with no upgrade */

    /* begin: erases the non-running slot (slot 1), boot cfg untouched */
    CHECK(ops->begin(&ota, img_len) == VB_OK);
    CHECK(ota.target_seq == 1u);
    CHECK(ota.layout_ok == 1u); /* layout check reports success as 1 */
    CHECK(ops->begin(&ota, img_len) == VB_ERR_BUSY);
    CHECK(ops->write(&ota, hdr, 0u) == VB_ERR_INVALID_ARG);
    CHECK(ops->write(&ota, NULL, 4u) == VB_ERR_INVALID_ARG);
    CHECK(ops->write(&ota, hdr, (uint16_t)(img_len + 1u)) == VB_ERR_INVALID_ARG);
    CHECK(ops->verify_and_switch(&ota) == VB_ERR_STATE); /* not all bytes yet */

    /* stream the staged candidate image in 512-byte chunks */
    for (off = 0u; off < img_len; ) {
        uint32_t n = img_len - off;
        if (n > 512u) n = 512u;
        memcpy(g_src, &g_img_copy[off], n);
        CHECK(ops->write(&ota, g_src, (uint16_t)n) == VB_OK);
        off += n;
    }
    CHECK(ops->write(&ota, g_src, 1u) == VB_ERR_INVALID_ARG);
    CHECK(ops->verify_and_switch(&ota) == VB_OK);
    CHECK(ops->abort(&ota) == VB_OK); /* idempotent after finish */
    /* boot cfg now points to slot 1 (verified) */
    CHECK(image_get_cfg(&cfg) == 0);
    CHECK(cfg.seq == 1u && cfg.state == IMAGE_STATE_VERIFIED);
    CHECK(ops->get_info(&ota, &info) == VB_OK && info.state == VB_OTA_IDLE);
    vb_xr872_ota_stats(&ota, &st);
    printf("[p5] ota: applied switch seq=1 bytes=%u switches=%u\n",
           (unsigned)st.bytes_written, (unsigned)st.switches);
    CHECK(st.switches == 1u && st.bytes_written == img_len);

    /* the new boot target's section header must be readable and valid */
    CHECK(vb_xr872_flash_read(VB_XR872_FLASH_IMAGE1_ADDR, hdr, 4u) == VB_OK);
    CHECK(hdr[0] == 'A' && hdr[1] == 'W' && hdr[2] == 'I' && hdr[3] == 'H');

    /* corrupt a body byte in the candidate source at 0x300000. In this same
     * boot the running image is still slot 0 (image_get_cfg changed only the
     * next-boot target), so the update policy still targets slot 1 and the
     * corrupted image must fail verify with the boot cfg still seq 1 */
    {
        uint32_t fix_addr = 0x300000u + 0x8000u + 64u + 3u;
        uint32_t base = (fix_addr / 4096u) * 4096u;
        uint32_t delta = fix_addr - base;

        CHECK(vb_xr872_flash_read(base, g_big, 4096u) == VB_OK);
        g_big[delta] ^= 0x01u;
        CHECK(vb_xr872_flash_erase(base, 4096u) == VB_OK);
        CHECK(vb_xr872_flash_program(base, g_big, 4096u) == VB_OK);

        CHECK(ops->begin(&ota, img_len) == VB_OK);
        CHECK(ota.target_seq == 1u);
        for (off = 0u; off < img_len; ) {
            uint32_t n = img_len - off;
            if (n > 512u) n = 512u;
            CHECK(vb_xr872_flash_read(0x300000u + off, g_src, n) == VB_OK);
            CHECK(ops->write(&ota, g_src, (uint16_t)n) == VB_OK);
            off += n;
        }
        rc = ops->verify_and_switch(&ota);
        CHECK(rc == VB_XR872_OTA_ERR_VERIFY);
        CHECK(image_get_cfg(&cfg) == 0);
        CHECK(cfg.seq == 1u && cfg.state == IMAGE_STATE_VERIFIED);
        vb_xr872_ota_stats(&ota, &st);
        CHECK(st.verify_failures == 1u && st.switches == 1u);
    }

    /* golden: stage the verified slot-1 image, store it, check info, restore
     * (installs into slot 0 and switches), then corrupt its CRC and make sure
     * info fails and restore is refused with the boot cfg unchanged */
    {
        vb_xr872_ota_golden_info_t gi;

        /* an image that would not fit a single slot is refused up front:
         * golden_info() must never bless an uninstallable copy */
        CHECK(vb_xr872_ota_golden_store(g_img_copy,
                                        VB_XR872_FLASH_SLOT_BODY_SIZE + 0x8000u + 1u) ==
              VB_XR872_OTA_ERR_SPACE);
        CHECK(vb_xr872_ota_golden_store(g_img_copy,
                                        VB_XR872_FLASH_GOLDEN_SIZE -
                                            VB_XR872_OTA_GOLDEN_HDR_SIZE + 1u) ==
              VB_ERR_INVALID_ARG);
        CHECK(vb_xr872_ota_golden_store(g_img_copy, img_len) == VB_OK);
        memset(&gi, 0, sizeof(gi));
        CHECK(vb_xr872_ota_golden_info(&gi) == VB_OK);
        CHECK(gi.valid == 1u && gi.len == img_len);
        rc = vb_xr872_ota_golden_restore(&ota);
        printf("[p5] ota: golden_restore rc=%d\n", rc);
        CHECK(rc == VB_OK);
        CHECK(image_get_cfg(&cfg) == 0);
        /* Within this boot running_seq is still 0 (image_set_cfg only sets the
         * next-boot target), so the update policy targets slot 1 again: the
         * restore rewrites slot 1 and keeps cfg.seq 1. */
        CHECK(cfg.seq == 1u && cfg.state == IMAGE_STATE_VERIFIED);
        vb_xr872_ota_stats(&ota, &st);
        CHECK(st.golden_restores == 1u);

        {
            uint32_t addr = VB_XR872_FLASH_GOLDEN_ADDR + VB_XR872_OTA_GOLDEN_HDR_SIZE + 1u;
            uint32_t base2 = (addr / 4096u) * 4096u;

            CHECK(vb_xr872_flash_read(base2, g_big, 4096u) == VB_OK);
            g_big[addr - base2] ^= 0x01u;
            CHECK(vb_xr872_flash_erase(base2, 4096u) == VB_OK);
            CHECK(vb_xr872_flash_program(base2, g_big, 4096u) == VB_OK);
        }
        CHECK(vb_xr872_ota_golden_info(&gi) == VB_ERR_IO);
        rc = vb_xr872_ota_golden_restore(&ota);
        CHECK(rc == VB_XR872_OTA_ERR_GOLDEN);
        CHECK(image_get_cfg(&cfg) == 0 && cfg.seq == 1u);
    }

    /* vb_ota_sm on the port: init reads IDLE, full upgrade -> ARMED, rollback
     * NOT_SUPPORTED, confirm rejected outside PENDING_CONFIRM */
    {
        static vb_xr872_osal_t osal;
        static vb_ota_sm_t os_sm;

        vb_xr872_osal_init(&osal);
        memset(&scfg, 0, sizeof(scfg));
        scfg.ops = ops;
        scfg.ops_ctx = &ota;
        scfg.osal = vb_xr872_osal_ops();
        scfg.osal_ctx = &osal;
        rc = vb_ota_sm_init(&os_sm, &scfg);
        CHECK(rc == VB_OK);
        CHECK(vb_ota_sm_state(&os_sm) == VB_OTA_SM_IDLE);
        CHECK(os_sm.rollback_supported == false);
        CHECK(vb_ota_sm_rollback(&os_sm) == VB_ERR_STATE);
        /* running_seq is still 0 -> the SM targets slot 1 and streams the
         * staged good candidate (g_img_copy) through vb_ota_sm_write() */
        CHECK(vb_ota_sm_begin(&os_sm, img_len) == VB_OK);
        for (off = 0u; off < img_len; ) {
            uint32_t n = img_len - off;
            if (n > 512u) n = 512u;
            memcpy(g_src, &g_img_copy[off], n);
            CHECK(vb_ota_sm_write(&os_sm, g_src, (uint16_t)n) == VB_OK);
            off += n;
        }
        CHECK(vb_ota_sm_finish(&os_sm) == VB_OK);
        CHECK(vb_ota_sm_state(&os_sm) == VB_OTA_SM_ARMED);
        CHECK(os_sm.confirm_required == false);
        CHECK(vb_ota_sm_rollback(&os_sm) == VB_ERR_NOT_SUPPORTED);
        CHECK(vb_ota_sm_confirm(&os_sm) == VB_ERR_STATE);
        printf("[p5] ota: vb_ota_sm armed, rollback_supported=false\n");
    }
    return 0;
}

/* ---- PM ---- */
static const char *wake_name(uint32_t w)
{
    switch (w) {
    case VB_PM_WAKE_GPIO: return "gpio";
    case VB_PM_WAKE_RTC: return "rtc";
    case VB_PM_WAKE_WIFI: return "wifi";
    case VB_PM_WAKE_UNKNOWN: return "unknown";
    default: return "?";
    }
}

static volatile uint32_t g_wake_ev;
static volatile uint32_t g_wake_ev_data;

static void on_pm_event(void *ctx, vb_event_t ev, const void *data)
{
    (void)ctx;
    if (ev == VB_EVENT_PM_WAKE && data != NULL) {
        g_wake_ev++;
        g_wake_ev_data = *(const uint32_t *)data;
    }
}

static int check_pm(void)
{
    vb_xr872_pm_t pm;
    vb_pm_sm_t sm;
    vb_pm_sm_cfg_t cfg;
    vb_pm_info_t info;
    vb_xr872_pm_stats_t st;
    const vb_pm_ops_t *ops = vb_xr872_pm_ops();
    uint32_t w = 0u;

    CHECK(ops != NULL);
    vb_xr872_pm_init(&pm);
    CHECK(vb_xr872_pm_wlan_ps_armed(&pm, 1) == VB_OK);
    CHECK(ops->get_info(&pm, &info) == VB_OK);
    printf("[p5] pm: mode_caps=0x%x light=0x%x standby=0x%x deep=0x%x boot=0x%x\n",
           (unsigned)info.mode_caps, (unsigned)info.wake_caps[VB_PM_LIGHT_SLEEP],
           (unsigned)info.wake_caps[VB_PM_STANDBY],
           (unsigned)info.wake_caps[VB_PM_DEEP_SLEEP], (unsigned)info.boot_wake);
    CHECK(info.mode_caps == ((1u << VB_PM_LIGHT_SLEEP) | (1u << VB_PM_STANDBY)));
    CHECK(info.wake_caps[VB_PM_RUN] == 0u);
    CHECK(info.wake_caps[VB_PM_LIGHT_SLEEP] == (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC));
    /* QEMU prj_config has PRJCONF_NET_EN=0 (virtual WIFIC, no SDK WLAN PM),
     * so WIFI wake is not advertised; hardware builds advertise it. */
    CHECK(info.wake_caps[VB_PM_STANDBY] ==
          (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC));
    CHECK(info.wake_caps[VB_PM_DEEP_SLEEP] == (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC));
    CHECK(info.boot_wake == 0u);
    CHECK(vb_xr872_pm_map_event(0u, VB_PM_LIGHT_SLEEP) == VB_PM_WAKE_UNKNOWN);
    CHECK(vb_xr872_pm_map_event(1u << 3, VB_PM_LIGHT_SLEEP) == VB_PM_WAKE_GPIO);
    CHECK(vb_xr872_pm_map_event(0x3FFu, VB_PM_LIGHT_SLEEP) == VB_PM_WAKE_GPIO);
    CHECK(vb_xr872_pm_map_event(PM_WAKEUP_SRC_WKTIMER, VB_PM_STANDBY) == VB_PM_WAKE_RTC);
    CHECK(vb_xr872_pm_map_event(PM_WAKEUP_SRC_RTC_SEC, VB_PM_LIGHT_SLEEP) == VB_PM_WAKE_RTC);
    CHECK(vb_xr872_pm_map_event(PM_WAKEUP_SRC_WKSEV, VB_PM_STANDBY) == VB_PM_WAKE_WIFI);
    CHECK(vb_xr872_pm_map_event(PM_WAKEUP_SRC_WKSEV, VB_PM_LIGHT_SLEEP) == VB_PM_WAKE_UNKNOWN);
    CHECK(vb_xr872_pm_map_event(PM_WAKEUP_SRC_DEVICES, VB_PM_LIGHT_SLEEP) == VB_PM_WAKE_UNKNOWN);

    /* direct enter rejections */
    CHECK(ops->enter(&pm, VB_PM_RUN, VB_PM_WAKE_RTC, 100u, &w) == VB_ERR_INVALID_ARG && w == 0u);
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, 0u, 0u, &w) == VB_ERR_INVALID_ARG);
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_RTC, 0u, &w) == VB_ERR_INVALID_ARG);
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 10u, &w) == VB_ERR_INVALID_ARG);
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_UNKNOWN, 0u, &w) == VB_ERR_INVALID_ARG);
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_WIFI, 0u, &w) == VB_ERR_NOT_SUPPORTED);
    CHECK(ops->enter(&pm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_RTC, 100u, &w) == VB_ERR_NOT_SUPPORTED);
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_RTC, 1u, &w) == VB_ERR_INVALID_ARG);
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_RTC, 0x7FFFFFFFu, &w) ==
          VB_ERR_INVALID_ARG);
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_RTC, 100u, NULL) == VB_ERR_INVALID_ARG);

    /* QEMU (NET_EN=0) does not advertise WIFI wake: STANDBY+WIFI rejected */
    CHECK(vb_xr872_pm_wlan_ps_armed(&pm, 1) == VB_OK);
    CHECK(ops->enter(&pm, VB_PM_STANDBY, VB_PM_WAKE_WIFI, 0u, &w) == VB_ERR_NOT_SUPPORTED);

    /* direct successful enters: GPIO, RTC, GPIO|RTC, STANDBY GPIO|RTC
     * (the QEMU branch synthesises the event from the requested mask) */
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK &&
          w == VB_PM_WAKE_GPIO);
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_RTC, 50u, &w) == VB_OK &&
          w == VB_PM_WAKE_RTC);
    CHECK(ops->enter(&pm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC, 50u, &w) ==
          VB_OK && (w & VB_PM_WAKE_GPIO) != 0u && (w & VB_PM_WAKE_RTC) != 0u);
    CHECK(ops->enter(&pm, VB_PM_STANDBY, VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC, 200u, &w) ==
          VB_OK && (w & VB_PM_WAKE_GPIO) != 0u);
    vb_xr872_pm_stats(&pm, &st);
    printf("[p5] pm: enters=%u fail=%u gpio=%u rtc=%u wifi=%u unknown=%u raw=0x%x\n",
           (unsigned)st.enters, (unsigned)st.enter_failures,
           (unsigned)st.wake_gpio, (unsigned)st.wake_rtc,
           (unsigned)st.wake_wifi, (unsigned)st.wake_unknown,
           (unsigned)st.last_event_raw);
    CHECK(st.enters == 4u && st.enter_failures == 0u);
    CHECK(st.wake_gpio == 3u && st.wake_rtc == 3u && st.wake_wifi == 0u);

    /* vb_pm_sm on the port: init caches caps, lock blocks, sleep emits event,
     * unsupported combinations rejected before enter */
    memset(&cfg, 0, sizeof(cfg));
    cfg.ops = ops;
    cfg.ops_ctx = &pm;
    cfg.on_event = on_pm_event;
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_OK);
    CHECK(sm.info.mode_caps == info.mode_caps);
    CHECK(sm.boot_wake == 0u && sm.stats.boot_wakes == 0u);
    g_wake_ev = 0u;
    CHECK(vb_pm_sm_lock(&sm, 1u) == VB_OK);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_BUSY);
    CHECK(sm.stats.blocked_by_lock == 1u && g_wake_ev == 0u);
    CHECK(vb_pm_sm_unlock(&sm, 1u) == VB_OK);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_UNKNOWN, 0u, &w) ==
          VB_ERR_INVALID_ARG);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_RTC, 10u, &w) ==
          VB_ERR_NOT_SUPPORTED);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_RTC, 50u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_RTC && g_wake_ev == 1u && g_wake_ev_data == VB_PM_WAKE_RTC);
    CHECK(vb_pm_sm_last_wake(&sm) == VB_PM_WAKE_RTC);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_GPIO && g_wake_ev == 2u);
    CHECK(sm.stats.sleep_requests == 2u && sm.stats.wake_events == 2u);
    CHECK(sm.stats.wake_unknown == 0u && sm.stats.enter_failures == 0u);
    printf("[p5] pm: sm sleep=%u wake=%u blocked=%u last=%s\n",
           (unsigned)sm.stats.sleep_requests, (unsigned)sm.stats.wake_events,
           (unsigned)sm.stats.blocked_by_lock, wake_name(vb_pm_sm_last_wake(&sm)));
    return 0;
}

/* 32-bit semihosting SYS_EXIT_EXTENDED with {reason, status}. */
static void p5_exit(int result)
{
    register uint32_t op __asm__("r0") = 0x20u;
    uint32_t block[2] = { 0x20026u, result == 0 ? 0u : 1u };
    register uint32_t arg __asm__("r1") = (uint32_t)block;

    __asm__ volatile("bkpt 0xab" : "+r"(op) : "r"(arg) : "memory");
}

int main(void)
{
    int rc = 0;

    platform_init();
    if (check_flash() != 0) rc = -1;
    if (check_nv() != 0) rc = -1;
    if (check_ota() != 0) rc = -1;
    if (check_pm() != 0) rc = -1;
    printf("[p5] result=%d\n", rc);
    fflush(stdout);
    p5_exit(rc);
    while (1) OS_MSleep(1000);
}
