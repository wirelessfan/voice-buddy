/* vb_pm_sm.c — 低功耗睡眠决策状态机实现（平台无关，只依赖 vb_pm_ops）
 *
 * 本模块只做策略：参数/能力校验 → 休眠锁检查 → 调 ops->enter → 归一唤醒源并上报事件。
 * 平台细节（配置唤醒定时器/IO、投票、关闭自动睡眠入口、驱动挂起回调）全部在 port/pm.c。
 * 单线程、任务上下文调用；无定时器、无动态分配。
 */
#include "vb_pm_sm.h"
#include "vb_log.h"
#include <string.h>

#define VB_PM_SM_TAG "pm_sm"

/* 平台返回的唤醒源位图归一到 VB_PM_WAKE_*：
 *   - 仅保留 VB_PM_WAKE_SELECTABLE 中已定义的位；
 *   - 无任何可辨识位（含 out_wake==0、仅 UNKNOWN、仅未定义位）→ VB_PM_WAKE_UNKNOWN。 */
static uint32_t sm_normalize_wake(uint32_t raw)
{
    uint32_t w = raw & VB_PM_WAKE_SELECTABLE;

    return (w == 0u) ? VB_PM_WAKE_UNKNOWN : w;
}

static bool sm_mode_is_sleep(vb_pm_mode_t mode)
{
    return mode == VB_PM_LIGHT_SLEEP || mode == VB_PM_STANDBY || mode == VB_PM_DEEP_SLEEP;
}

int vb_pm_sm_init(vb_pm_sm_t *sm, const vb_pm_sm_cfg_t *cfg)
{
    vb_pm_info_t info;
    uint32_t mode_mask;
    uint32_t i;
    int rc;

    if (sm == NULL || cfg == NULL || cfg->ops == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (cfg->ops->get_info == NULL || cfg->ops->enter == NULL) {
        return VB_ERR_INVALID_ARG;
    }

    memset(sm, 0, sizeof(*sm));
    sm->ops = cfg->ops;
    sm->ops_ctx = cfg->ops_ctx;
    sm->on_event = cfg->on_event;
    sm->cb_ctx = cfg->cb_ctx;
    sm->state = VB_PM_SM_RUN;

    memset(&info, 0, sizeof(info));
    rc = sm->ops->get_info(sm->ops_ctx, &info);
    if (rc != VB_OK) {
        VB_LOG(VB_LOG_ERROR, VB_PM_SM_TAG, "get_info failed: %d", rc);
        memset(sm, 0, sizeof(*sm));
        sm->state = VB_PM_SM_RUN;
        return rc;
    }

    /* 缓存前裁剪平台越界位：mode_caps 只保留可睡眠模式；wake_caps 只保留可请求源 */
    mode_mask = ((1u << (uint32_t)VB_PM_MODE_MAX) - 1u) & ~(1u << (uint32_t)VB_PM_RUN);
    sm->info.mode_caps = info.mode_caps & mode_mask;
    sm->info.wake_caps[VB_PM_RUN] = 0u;
    for (i = 1u; i < (uint32_t)VB_PM_MODE_MAX; i++) {
        sm->info.wake_caps[i] = info.wake_caps[i] & VB_PM_WAKE_SELECTABLE;
    }
    sm->info.boot_wake = (info.boot_wake != 0u) ? sm_normalize_wake(info.boot_wake) : 0u;
    sm->boot_wake = sm->info.boot_wake;
    if (sm->boot_wake != 0u) {
        sm->stats.boot_wakes++;
        VB_LOG(VB_LOG_INFO, VB_PM_SM_TAG, "cold boot from deep sleep, wake=0x%08x",
               (unsigned)sm->boot_wake);
    }
    return VB_OK;
}

int vb_pm_sm_sleep(vb_pm_sm_t *sm, vb_pm_mode_t mode, uint32_t wake_mask, uint32_t timeout_ms,
                   uint32_t *out_wake)
{
    uint32_t raw_wake = 0u;
    uint32_t wake;
    int rc;

    if (out_wake != NULL) {
        *out_wake = 0u;
    }
    if (sm == NULL || sm->ops == NULL || sm->ops->enter == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (!sm_mode_is_sleep(mode)) {
        return VB_ERR_INVALID_ARG;
    }
    if (wake_mask == 0u || (wake_mask & ~VB_PM_WAKE_SELECTABLE) != 0u) {
        return VB_ERR_INVALID_ARG;
    }
    if (((wake_mask & VB_PM_WAKE_RTC) != 0u) != (timeout_ms != 0u)) {
        /* RTC 唤醒必须带 timeout_ms > 0；无 RTC 时 timeout_ms 必须为 0 */
        return VB_ERR_INVALID_ARG;
    }
    if (sm->state != VB_PM_SM_RUN) {
        return VB_ERR_BUSY;
    }
    if (sm->lock_mask != 0u) {
        sm->stats.blocked_by_lock++;
        return VB_ERR_BUSY;
    }
    if ((sm->info.mode_caps & (1u << (uint32_t)mode)) == 0u ||
        (wake_mask & ~sm->info.wake_caps[mode]) != 0u) {
        return VB_ERR_NOT_SUPPORTED;
    }

    sm->stats.sleep_requests++;
    sm->state = VB_PM_SM_SLEEPING;
    rc = sm->ops->enter(sm->ops_ctx, mode, wake_mask, timeout_ms, &raw_wake);
    if (rc != VB_OK) {
        sm->stats.enter_failures++;
        sm->state = VB_PM_SM_RUN;
        if (out_wake != NULL) {
            *out_wake = 0u;
        }
        VB_LOG(VB_LOG_WARN, VB_PM_SM_TAG, "enter(mode=%d, mask=0x%08x, timeout=%u) failed: %d",
               (int)mode, (unsigned)wake_mask, (unsigned)timeout_ms, rc);
        return rc;
    }

    if (mode == VB_PM_DEEP_SLEEP && raw_wake == 0u) {
        /* 深睡已接受、等待平台复位：不返回；仅 host/仿真会走到这里 */
        sm->stats.deep_entries++;
        return VB_OK;
    }

    wake = sm_normalize_wake(raw_wake);
    if (wake == VB_PM_WAKE_UNKNOWN) {
        sm->stats.wake_unknown++;
    }
    sm->state = VB_PM_SM_RUN;
    sm->last_wake = wake;
    sm->stats.wake_events++;
    if (out_wake != NULL) {
        *out_wake = wake;
    }
    if (sm->on_event != NULL) {
        uint32_t data = wake;

        sm->on_event(sm->cb_ctx, VB_EVENT_PM_WAKE, &data);
    }
    return VB_OK;
}

int vb_pm_sm_lock(vb_pm_sm_t *sm, uint32_t lock_bits)
{
    if (sm == NULL || sm->ops == NULL || lock_bits == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->state != VB_PM_SM_RUN) {
        return VB_ERR_BUSY;
    }
    sm->lock_mask |= lock_bits;
    return VB_OK;
}

int vb_pm_sm_unlock(vb_pm_sm_t *sm, uint32_t lock_bits)
{
    if (sm == NULL || sm->ops == NULL || lock_bits == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->state != VB_PM_SM_RUN) {
        return VB_ERR_BUSY;
    }
    sm->lock_mask &= ~lock_bits;
    return VB_OK;
}

vb_pm_sm_state_t vb_pm_sm_state(const vb_pm_sm_t *sm)
{
    return (sm == NULL) ? VB_PM_SM_RUN : sm->state;
}

uint32_t vb_pm_sm_boot_wake(const vb_pm_sm_t *sm)
{
    return (sm == NULL) ? 0u : sm->boot_wake;
}

uint32_t vb_pm_sm_last_wake(const vb_pm_sm_t *sm)
{
    return (sm == NULL) ? 0u : sm->last_wake;
}
