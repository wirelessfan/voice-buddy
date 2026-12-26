/* pm_mock.c — host 侧 vb_pm_ops v0.5.0 mock
 *
 * 不模拟低功耗策略（能力校验/休眠锁/唤醒归一归 vb_pm_sm）。
 * 只模拟两颗芯片可观察到的能力与 enter 语义：
 *   - XR 型：三层均可，浅睡 GPIO|RTC、待机 GPIO|RTC|WIFI、深睡 GPIO|RTC；
 *   - BK 型：三层均可，浅睡 GPIO|RTC、待机 GPIO|RTC|WIFI|BT|USB|TOUCH、
 *            深睡 GPIO|RTC|USB|TOUCH（深睡不配 WIFI/BT）；
 *   - 裁剪型：仅 LIGHT_SLEEP（GPIO|RTC），用于 NOT_SUPPORTED 负例；
 *   - enter：默认 LIGHT/STANDBY 原地返回 out_wake=wake_mask，DEEP 返回 VB_OK 且 out_wake=0
 *     （「已接受进入、等待平台随后复位」）；可用 out_wake_override_en/out_wake_override 注入
 *     原地唤醒源（含未定义位/0，测 SM 归一）；enter_rc 注入失败（out_wake=0）。 */
#include "host_buddy.h"
#include <string.h>

static uint32_t profile_mode_caps(vb_host_pm_profile_t profile)
{
    if (profile == VB_HOST_PM_PROFILE_LIGHT_ONLY) {
        return 1u << (uint32_t)VB_PM_LIGHT_SLEEP;
    }
    return (1u << (uint32_t)VB_PM_LIGHT_SLEEP) | (1u << (uint32_t)VB_PM_STANDBY) |
           (1u << (uint32_t)VB_PM_DEEP_SLEEP);
}

static int mock_pm_get_info(void *ctx, vb_pm_info_t *out)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL || out == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->pm.get_info_calls++;
    if (h->pm.get_info_rc != VB_OK) {
        return h->pm.get_info_rc;
    }
    memset(out, 0, sizeof(*out));
    out->mode_caps = profile_mode_caps(h->pm.profile);
    out->wake_caps[VB_PM_RUN] = 0u;
    out->wake_caps[VB_PM_LIGHT_SLEEP] = VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC;
    if (h->pm.profile == VB_HOST_PM_PROFILE_XR) {
        out->wake_caps[VB_PM_STANDBY] = VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC | VB_PM_WAKE_WIFI;
        out->wake_caps[VB_PM_DEEP_SLEEP] = VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC;
    } else if (h->pm.profile == VB_HOST_PM_PROFILE_BK) {
        out->wake_caps[VB_PM_STANDBY] = VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC | VB_PM_WAKE_WIFI |
                                         VB_PM_WAKE_BT | VB_PM_WAKE_USB | VB_PM_WAKE_TOUCH;
        out->wake_caps[VB_PM_DEEP_SLEEP] =
            VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC | VB_PM_WAKE_USB | VB_PM_WAKE_TOUCH;
    } else {
        out->wake_caps[VB_PM_STANDBY] = 0u;
        out->wake_caps[VB_PM_DEEP_SLEEP] = 0u;
    }
    out->boot_wake = h->pm.boot_wake;
    return VB_OK;
}

static int mock_pm_enter(void *ctx, vb_pm_mode_t mode, uint32_t wake_mask, uint32_t timeout_ms,
                         uint32_t *out_wake)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL || out_wake == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    h->pm.enter_calls++;
    h->pm.last_mode = (int)mode;
    h->pm.last_wake_mask = wake_mask;
    h->pm.last_timeout_ms = timeout_ms;
    *out_wake = 0u;
    if (h->pm.enter_rc != VB_OK) {
        return h->pm.enter_rc;
    }
    if (h->pm.out_wake_override_en) {
        *out_wake = h->pm.out_wake_override;
        return VB_OK;
    }
    if (mode == VB_PM_DEEP_SLEEP) {
        return VB_OK; /* 深睡已接受、等待复位：out_wake 保持 0，仅 host 会返回 */
    }
    *out_wake = wake_mask; /* 原地唤醒：默认返回本次请求的唤醒源位图 */
    return VB_OK;
}

const vb_pm_ops_t vb_host_pm_ops = {
    .get_info = mock_pm_get_info,
    .enter = mock_pm_enter
};

void vb_host_pm_reset(vb_host_ctx_t *h, vb_host_pm_profile_t profile)
{
    if (h == NULL) {
        return;
    }
    memset(&h->pm, 0, sizeof(h->pm));
    h->pm.profile = profile;
    h->pm.get_info_rc = VB_OK;
    h->pm.enter_rc = VB_OK;
}

void vb_host_pm_simulate_cold_boot(vb_host_ctx_t *h, uint32_t wake)
{
    if (h == NULL) {
        return;
    }
    h->pm.boot_wake = wake;
}
