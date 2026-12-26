/* ota_mock.c — host 侧 vb_ota_ops v0.4.0 mock
 *
 * 不模拟 OTA 策略（下载完成判定、确认超时、失败自动 abort 归 vb_ota_sm）。
 * 只模拟两颗芯片可观察到的持久语义：
 *   - XR 型（MODE_XR）：verify_and_switch 直接改 boot_slot（永久），get_info 恒 IDLE、rollback_supported=false；
 *   - BK A/B 型（MODE_AB）：verify_and_switch 写 boot_slot 并置 pending_confirm，get_info 报 PENDING_CONFIRM；
 *     confirm 清 pending；rollback 把 boot_slot 改回旧槽并清 pending。
 * 非易失字段（active/boot/pending/slot_*）在 vb_host_ota_simulate_reboot 后保留，易失会话清空。 */
#include "host_buddy.h"
#include <string.h>

static uint32_t next_call_str(char *dst, size_t cap, const char *src)
{
    size_t n;

    if (dst == NULL || cap == 0u) {
        return 0u;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return 0u;
    }
    n = strlen(src);
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
    return (uint32_t)n;
}

static int mock_ota_begin(void *ctx, uint32_t image_size)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL || image_size == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    h->ota.begin_calls++;
    if (h->ota.begin_rc != VB_OK) {
        return h->ota.begin_rc;
    }
    if (h->ota.session_active) {
        return VB_ERR_BUSY;
    }
    h->ota.session_active = true;
    h->ota.expected_size = image_size;
    h->ota.session_bytes = 0u;
    return VB_OK;
}

static int mock_ota_write(void *ctx, const uint8_t *chunk, uint16_t len)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL || chunk == NULL || len == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    h->ota.write_calls++;
    if (!h->ota.session_active) {
        return VB_ERR_STATE;
    }
    if ((uint32_t)len > h->ota.expected_size - h->ota.session_bytes) {
        return VB_ERR_INVALID_ARG;
    }
    if (h->ota.write_rc != VB_OK) {
        return h->ota.write_rc;
    }
    if (h->ota.write_fail_at_bytes != 0u &&
        h->ota.session_bytes + (uint32_t)len > h->ota.write_fail_at_bytes) {
        return (h->ota.write_rc != VB_OK) ? h->ota.write_rc : VB_ERR_IO;
    }
    h->ota.session_bytes += (uint32_t)len;
    return VB_OK;
}

static int mock_ota_verify_and_switch(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;
    int target;

    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->ota.verify_calls++;
    if (!h->ota.session_active) {
        return VB_ERR_STATE;
    }
    if (h->ota.verify_rc != VB_OK) {
        return h->ota.verify_rc; /* 失败：引导元数据不变 */
    }
    if (h->ota.session_bytes != h->ota.expected_size) {
        return VB_ERR_STATE;
    }
    target = (h->ota.active_slot == 0) ? 1 : 0;
    h->ota.slot_size[target] = h->ota.expected_size;
    next_call_str(h->ota.slot_version[target], sizeof(h->ota.slot_version[target]), "2.0.0");
    h->ota.boot_slot = target;
    if (h->ota.mode == VB_HOST_OTA_MODE_AB) {
        h->ota.pending_confirm = true;
    } else {
        h->ota.pending_confirm = false;
    }
    h->ota.session_active = false;
    h->ota.session_bytes = 0u;
    return VB_OK;
}

static int mock_ota_confirm(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->ota.confirm_calls++;
    if (h->ota.confirm_rc != VB_OK) {
        return h->ota.confirm_rc;
    }
    if (h->ota.mode == VB_HOST_OTA_MODE_AB) {
        h->ota.pending_confirm = false;
    }
    return VB_OK; /* XR 无待确认机制：幂等 VB_OK */
}

static int mock_ota_rollback(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->ota.rollback_calls++;
    if (h->ota.rollback_rc != VB_OK) {
        return h->ota.rollback_rc;
    }
    if (h->ota.mode != VB_HOST_OTA_MODE_AB) {
        return VB_ERR_NOT_SUPPORTED;
    }
    if (!h->ota.pending_confirm) {
        return VB_ERR_STATE;
    }
    /* 布防未重启时 boot_slot != active_slot → 回 active_slot；试运行中（boot == active）→ 回另一槽 */
    h->ota.boot_slot = (h->ota.boot_slot == h->ota.active_slot) ? (1 - h->ota.active_slot)
                                                                 : h->ota.active_slot;
    h->ota.pending_confirm = false;
    return VB_OK;
}

static int mock_ota_abort(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->ota.abort_calls++;
    if (h->ota.abort_rc != VB_OK) {
        return h->ota.abort_rc;
    }
    h->ota.session_active = false;
    h->ota.session_bytes = 0u;
    return VB_OK; /* 无升级进行中时幂等 */
}

static int mock_ota_get_info(void *ctx, vb_ota_info_t *out)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL || out == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->ota.get_info_calls++;
    if (h->ota.get_info_fail_next > 0u) {
        h->ota.get_info_fail_next--;
        return (h->ota.get_info_rc != VB_OK) ? h->ota.get_info_rc : VB_ERR_IO;
    }
    if (h->ota.get_info_rc != VB_OK) {
        return h->ota.get_info_rc;
    }
    memset(out, 0, sizeof(*out));
    next_call_str(out->version, sizeof(out->version), h->ota.slot_version[h->ota.active_slot]);
    out->image_size = h->ota.slot_size[h->ota.active_slot];
    out->state = (h->ota.mode == VB_HOST_OTA_MODE_AB && h->ota.pending_confirm)
                     ? VB_OTA_PENDING_CONFIRM
                     : VB_OTA_IDLE;
    out->rollback_supported = (h->ota.mode == VB_HOST_OTA_MODE_AB);
    return VB_OK;
}

const vb_ota_ops_t vb_host_ota_ops = {
    .begin = mock_ota_begin,
    .write = mock_ota_write,
    .verify_and_switch = mock_ota_verify_and_switch,
    .confirm = mock_ota_confirm,
    .rollback = mock_ota_rollback,
    .abort = mock_ota_abort,
    .get_info = mock_ota_get_info
};

void vb_host_ota_reset(vb_host_ctx_t *h, vb_host_ota_mode_t mode)
{
    if (h == NULL) {
        return;
    }
    memset(&h->ota, 0, sizeof(h->ota));
    h->ota.mode = mode;
    h->ota.active_slot = 0;
    h->ota.boot_slot = 0;
    h->ota.slot_size[0] = 4096u;
    next_call_str(h->ota.slot_version[0], sizeof(h->ota.slot_version[0]), "1.0.0");
}

void vb_host_ota_simulate_reboot(vb_host_ctx_t *h)
{
    if (h == NULL) {
        return;
    }
    h->ota.reboots++;
    h->ota.session_active = false;
    h->ota.expected_size = 0u;
    h->ota.session_bytes = 0u;
    h->ota.write_fail_at_bytes = 0u;
    h->ota.get_info_fail_next = 0u;
    h->ota.active_slot = h->ota.boot_slot;
}
