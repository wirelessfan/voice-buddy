/* vb_wifi_sm.c — WiFi 连接策略状态机实现（平台无关，只依赖 vb_wifi_ops + vb_osal）
 *
 * 定时器约定：vb_osal 的 timer 只有「创建时固定周期」，没有 one-shot 标志，因此本模块
 * 创建一个 VB_WIFI_SM_TICK_MS 周期定时器，用 (purpose, deadline_ms) 表达一次性超时；
 * 仅在存在待触发超时时启动 tick，触发后自动停止。tick 对齐误差 <= VB_WIFI_SM_TICK_MS。
 */
#include "vb_wifi_sm.h"
#include "vb_log.h"
#include <string.h>

#define VB_WIFI_SM_TAG "wifi_sm"

enum {
    SM_TIMER_NONE = 0,
    SM_TIMER_CONNECT,
    SM_TIMER_SCAN,
    SM_TIMER_BACKOFF
};

static uint32_t sm_rng_next(vb_wifi_sm_t *sm)
{
    /* xorshift32：确定性、无状态依赖、可在 host/CI 复现 */
    uint32_t x = sm->rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    sm->rng_state = x;
    return x;
}

/* 取本次退避延迟并推进下一档：delay 在 [base - span/2, base + span/2]，span = base * pct / 100；
 * 随后 base 翻倍直到 backoff_max_ms。jitter_pct == 0 时严格等于 base。 */
static uint32_t sm_backoff_next(vb_wifi_sm_t *sm)
{
    uint32_t base = sm->backoff_cur_ms;
    uint32_t span = (uint32_t)(((uint64_t)base * sm->backoff_jitter_pct) / 100u);
    uint32_t delay = base;

    if (span > 0u) {
        delay = base - span / 2u + (sm_rng_next(sm) % (span + 1u));
    }
    if (base >= sm->backoff_max_ms) {
        sm->backoff_cur_ms = sm->backoff_max_ms;
    } else if (base > sm->backoff_max_ms / 2u) {
        sm->backoff_cur_ms = sm->backoff_max_ms;
    } else {
        sm->backoff_cur_ms = base * 2u;
    }
    return delay;
}

static void sm_emit(vb_wifi_sm_t *sm, vb_event_t ev, vb_wifi_reason_t reason, uint8_t scan_count)
{
    vb_wifi_event_info_t info;

    if (sm->on_event == NULL) {
        return;
    }
    info.reason = reason;
    info.scan_count = scan_count;
    info.reserved[0] = 0u;
    info.reserved[1] = 0u;
    info.reserved[2] = 0u;
    sm->on_event(sm->cb_ctx, ev, &info);
}

static void sm_disarm_timer(vb_wifi_sm_t *sm)
{
    sm->timer_purpose = SM_TIMER_NONE;
    if (sm->timer_running && sm->timer_id >= 0) {
        sm->osal->timer_stop(sm->osal_ctx, sm->timer_id);
        sm->timer_running = false;
    }
}

static void sm_arm_timer(vb_wifi_sm_t *sm, uint8_t purpose, uint32_t delay_ms)
{
    int rc;

    sm->timer_purpose = purpose;
    sm->deadline_ms = sm->osal->millis(sm->osal_ctx) + delay_ms;
    if (!sm->timer_running && sm->timer_id >= 0) {
        rc = sm->osal->timer_start(sm->osal_ctx, sm->timer_id);
        if (rc == VB_OK) {
            sm->timer_running = true;
        } else {
            VB_LOG(VB_LOG_ERROR, VB_WIFI_SM_TAG, "timer_start failed: %d", rc);
            sm->timer_purpose = SM_TIMER_NONE;
        }
    }
}

/* 连接失败 / 断线的统一出口：上报 DISCONNECTED，按策略进 BACKOFF 或 IDLE。
 * 调用前 state 必须是 CONNECTING 或 ONLINE（由调用方保证）。 */
static void sm_handle_failure(vb_wifi_sm_t *sm, vb_wifi_reason_t reason)
{
    sm_disarm_timer(sm);
    sm_emit(sm, VB_EVENT_WIFI_DISCONNECTED, reason, 0u);

    if (sm->auto_reconnect && !sm->user_disconnect && sm->have_target) {
        uint32_t delay = sm_backoff_next(sm);
        sm->state = VB_WIFI_SM_BACKOFF;
        sm->stats.backoff_starts++;
        sm_arm_timer(sm, SM_TIMER_BACKOFF, delay);
    } else {
        sm->state = VB_WIFI_SM_IDLE;
    }
}

/* 发起一次连接尝试：先切状态再调 ops，兼容 port 同步回调。 */
static int sm_begin_connect(vb_wifi_sm_t *sm)
{
    vb_wifi_cfg_t cfg;
    int rc;

    memset(&cfg, 0, sizeof(cfg));
    cfg.ssid = sm->ssid;
    cfg.pass = sm->pass;
    cfg.connect_timeout_ms = sm->connect_timeout_ms;
    cfg.auto_reconnect = sm->auto_reconnect;

    sm->state = VB_WIFI_SM_CONNECTING;
    sm->stats.connect_calls++;
    sm_arm_timer(sm, SM_TIMER_CONNECT, sm->connect_timeout_ms);
    rc = sm->ops->connect(sm->ops_ctx, &cfg);
    if (rc != VB_OK) {
        VB_LOG(VB_LOG_WARN, VB_WIFI_SM_TAG, "ops.connect failed: %d", rc);
        sm_handle_failure(sm, VB_WIFI_REASON_OTHER);
        return rc;
    }
    return VB_OK;
}

static void sm_on_connect_timeout(vb_wifi_sm_t *sm)
{
    if (sm->state != VB_WIFI_SM_CONNECTING) {
        return;
    }
    sm->stats.connect_timeouts++;
    /* 先把状态切到 BACKOFF/IDLE 并上报，再尽力取消驱动侧尝试；
     * 若 ops.disconnect 同步回调 DISCONNECTED，会因状态已离开 CONNECTING 而被忽略。 */
    sm_handle_failure(sm, VB_WIFI_REASON_TIMEOUT);
    if (sm->ops->disconnect != NULL) {
        (void)sm->ops->disconnect(sm->ops_ctx);
    }
}

static void sm_on_scan_timeout(vb_wifi_sm_t *sm)
{
    if (sm->state != VB_WIFI_SM_SCANNING) {
        return;
    }
    sm->state = VB_WIFI_SM_IDLE;
    sm->stats.scan_timeouts++;
    sm_emit(sm, VB_EVENT_WIFI_SCAN_DONE, VB_WIFI_REASON_TIMEOUT, 0u);
}

static void sm_on_backoff_timeout(vb_wifi_sm_t *sm)
{
    if (sm->state != VB_WIFI_SM_BACKOFF) {
        return;
    }
    if (!sm->have_target || sm->user_disconnect || !sm->auto_reconnect) {
        sm->state = VB_WIFI_SM_IDLE;
        return;
    }
    sm->stats.retries++;
    (void)sm_begin_connect(sm);
}

/* 平台事件入口：作为 ops->init 的回调被 port 调用 */
static void sm_on_platform_event(void *ctx, vb_event_t ev, const void *data)
{
    vb_wifi_sm_t *sm = (vb_wifi_sm_t *)ctx;
    const vb_wifi_event_info_t *info = (const vb_wifi_event_info_t *)data;
    vb_wifi_reason_t reason = (info != NULL) ? info->reason : VB_WIFI_REASON_NONE;
    uint8_t scan_count = (info != NULL) ? info->scan_count : 0u;

    if (sm == NULL) {
        return;
    }

    switch (ev) {
    case VB_EVENT_WIFI_SCAN_DONE:
        if (sm->state != VB_WIFI_SM_SCANNING) {
            sm->stats.events_ignored++;
            return;
        }
        sm_disarm_timer(sm);
        sm->state = VB_WIFI_SM_IDLE;
        sm->stats.scan_done_events++;
        sm_emit(sm, VB_EVENT_WIFI_SCAN_DONE, reason, scan_count);
        break;

    case VB_EVENT_WIFI_CONNECTED:
        /* 只接受 CONNECTING/BACKOFF 的到达事件（BACKOFF 期间到达说明平台已自行连上，见文档） */
        if (sm->state != VB_WIFI_SM_CONNECTING && sm->state != VB_WIFI_SM_BACKOFF) {
            sm->stats.events_ignored++;
            return;
        }
        sm_disarm_timer(sm);
        sm->state = VB_WIFI_SM_ONLINE;
        sm->backoff_cur_ms = sm->backoff_min_ms; /* 成功即重置退避 */
        sm->user_disconnect = false;
        sm->stats.connected_events++;
        sm_emit(sm, VB_EVENT_WIFI_CONNECTED, VB_WIFI_REASON_NONE, 0u);
        break;

    case VB_EVENT_WIFI_DISCONNECTED:
        if (sm->state == VB_WIFI_SM_ONLINE) {
            sm_handle_failure(sm, reason != VB_WIFI_REASON_NONE ? reason : VB_WIFI_REASON_CONNECTION_LOST);
        } else if (sm->state == VB_WIFI_SM_CONNECTING) {
            sm_handle_failure(sm, reason != VB_WIFI_REASON_NONE ? reason : VB_WIFI_REASON_OTHER);
        } else {
            sm->stats.events_ignored++;
        }
        break;

    default:
        sm->stats.events_ignored++;
        break;
    }
}

static void sm_tick_cb(void *arg)
{
    vb_wifi_sm_t *sm = (vb_wifi_sm_t *)arg;
    uint8_t purpose;
    uint32_t now;

    if (sm == NULL || sm->osal == NULL) {
        return;
    }
    purpose = sm->timer_purpose;
    if (purpose == SM_TIMER_NONE) {
        return;
    }
    now = sm->osal->millis(sm->osal_ctx);
    if ((int32_t)(now - sm->deadline_ms) < 0) {
        return;
    }
    sm_disarm_timer(sm);

    switch (purpose) {
    case SM_TIMER_CONNECT:
        sm_on_connect_timeout(sm);
        break;
    case SM_TIMER_SCAN:
        sm_on_scan_timeout(sm);
        break;
    case SM_TIMER_BACKOFF:
        sm_on_backoff_timeout(sm);
        break;
    default:
        break;
    }
}

int vb_wifi_sm_init(vb_wifi_sm_t *sm, const vb_wifi_sm_cfg_t *cfg)
{
    int rc;

    if (sm == NULL || cfg == NULL || cfg->ops == NULL || cfg->osal == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (cfg->ops->init == NULL || cfg->ops->connect == NULL || cfg->ops->disconnect == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (cfg->osal->timer_create == NULL || cfg->osal->timer_start == NULL ||
        cfg->osal->timer_stop == NULL || cfg->osal->timer_delete == NULL || cfg->osal->millis == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (cfg->backoff_jitter_pct > 50u) {
        return VB_ERR_INVALID_ARG;
    }
    if (cfg->backoff_min_ms != 0u && cfg->backoff_max_ms != 0u &&
        cfg->backoff_min_ms > cfg->backoff_max_ms) {
        return VB_ERR_INVALID_ARG;
    }

    memset(sm, 0, sizeof(*sm));
    sm->ops = cfg->ops;
    sm->ops_ctx = cfg->ops_ctx;
    sm->osal = cfg->osal;
    sm->osal_ctx = cfg->osal_ctx;
    sm->on_event = cfg->on_event;
    sm->cb_ctx = cfg->cb_ctx;

    sm->connect_timeout_ms = (cfg->connect_timeout_ms != 0u) ? cfg->connect_timeout_ms
                                                             : VB_WIFI_SM_DEFAULT_CONNECT_TIMEOUT_MS;
    sm->scan_timeout_ms = (cfg->scan_timeout_ms != 0u) ? cfg->scan_timeout_ms
                                                       : VB_WIFI_SM_DEFAULT_SCAN_TIMEOUT_MS;
    sm->backoff_min_ms = (cfg->backoff_min_ms != 0u) ? cfg->backoff_min_ms
                                                     : VB_WIFI_SM_DEFAULT_BACKOFF_MIN_MS;
    sm->backoff_max_ms = (cfg->backoff_max_ms != 0u) ? cfg->backoff_max_ms
                                                     : VB_WIFI_SM_DEFAULT_BACKOFF_MAX_MS;
    if (sm->backoff_max_ms < sm->backoff_min_ms) {
        sm->backoff_max_ms = sm->backoff_min_ms;
    }
    sm->backoff_jitter_pct = cfg->backoff_jitter_pct;
    sm->backoff_cur_ms = sm->backoff_min_ms;
    sm->rng_state = (cfg->rng_seed != 0u) ? cfg->rng_seed : 0x9E3779B9u;
    sm->timer_id = -1;
    sm->timer_purpose = SM_TIMER_NONE;
    sm->state = VB_WIFI_SM_IDLE;

    sm->timer_id = sm->osal->timer_create(sm->osal_ctx, VB_WIFI_SM_TICK_MS, sm_tick_cb, sm);
    if (sm->timer_id < 0) {
        rc = sm->timer_id;
        memset(sm, 0, sizeof(*sm));
        sm->timer_id = -1;
        return rc;
    }

    rc = sm->ops->init(sm->ops_ctx, sm_on_platform_event, sm);
    if (rc != VB_OK) {
        sm->osal->timer_delete(sm->osal_ctx, sm->timer_id);
        memset(sm, 0, sizeof(*sm));
        sm->timer_id = -1;
        return rc;
    }
    return VB_OK;
}

int vb_wifi_sm_scan(vb_wifi_sm_t *sm)
{
    int rc;

    if (sm == NULL || sm->ops == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->ops->scan == NULL || sm->ops->get_scan_result == NULL) {
        return VB_ERR_NOT_SUPPORTED;
    }
    if (sm->state != VB_WIFI_SM_IDLE) {
        return VB_ERR_BUSY;
    }

    sm->state = VB_WIFI_SM_SCANNING;
    sm_arm_timer(sm, SM_TIMER_SCAN, sm->scan_timeout_ms);
    rc = sm->ops->scan(sm->ops_ctx);
    if (rc != VB_OK) {
        sm_disarm_timer(sm);
        sm->state = VB_WIFI_SM_IDLE;
        return rc;
    }
    sm->stats.scan_requests++;
    return VB_OK;
}

int vb_wifi_sm_get_scan_result(vb_wifi_sm_t *sm, vb_wifi_scan_ap_t *out, uint8_t cap, uint8_t *out_count)
{
    if (sm == NULL || sm->ops == NULL || out_count == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (out == NULL && cap != 0u) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->ops->get_scan_result == NULL) {
        return VB_ERR_NOT_SUPPORTED;
    }
    if (sm->state == VB_WIFI_SM_SCANNING) {
        return VB_ERR_BUSY;
    }
    return sm->ops->get_scan_result(sm->ops_ctx, out, cap, out_count);
}

int vb_wifi_sm_connect(vb_wifi_sm_t *sm, const char *ssid, const char *pass, bool auto_reconnect)
{
    size_t slen;
    size_t plen;

    if (sm == NULL || sm->ops == NULL || ssid == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (pass == NULL) {
        pass = "";
    }
    slen = strlen(ssid);
    plen = strlen(pass);
    if (slen == 0u || slen > VB_WIFI_SM_SSID_MAX || plen > VB_WIFI_SM_PASS_MAX) {
        return VB_ERR_INVALID_ARG;
    }

    switch (sm->state) {
    case VB_WIFI_SM_SCANNING:
    case VB_WIFI_SM_CONNECTING:
        return VB_ERR_BUSY;
    case VB_WIFI_SM_AP:
        return VB_ERR_BUSY;
    case VB_WIFI_SM_ONLINE:
        if (sm->have_target && strcmp(sm->ssid, ssid) == 0 && strcmp(sm->pass, pass) == 0 &&
            sm->auto_reconnect == auto_reconnect) {
            return VB_OK; /* 幂等 */
        }
        /* 换目标/换策略：先断开旧连接 */
        sm_disarm_timer(sm);
        (void)sm->ops->disconnect(sm->ops_ctx);
        break;
    case VB_WIFI_SM_BACKOFF:
    case VB_WIFI_SM_IDLE:
        sm_disarm_timer(sm);
        break;
    default:
        return VB_ERR_STATE;
    }

    memcpy(sm->ssid, ssid, slen + 1u);
    memcpy(sm->pass, pass, plen + 1u);
    sm->have_target = true;
    sm->auto_reconnect = auto_reconnect;
    sm->user_disconnect = false;
    sm->backoff_cur_ms = sm->backoff_min_ms; /* 显式 connect 重置退避 */

    return sm_begin_connect(sm);
}

int vb_wifi_sm_disconnect(vb_wifi_sm_t *sm)
{
    bool was_online;

    if (sm == NULL || sm->ops == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->state == VB_WIFI_SM_AP) {
        return VB_ERR_STATE; /* 配网模式需先 stop_ap */
    }

    sm->user_disconnect = true;
    sm->auto_reconnect = false;

    if (sm->state == VB_WIFI_SM_IDLE) {
        return VB_OK;
    }
    was_online = (sm->state == VB_WIFI_SM_ONLINE);

    /* 先切状态再调 ops，避免平台同步回调 DISCONNECTED 造成重复处理 */
    sm_disarm_timer(sm);
    sm->state = VB_WIFI_SM_IDLE;
    if (sm->ops->disconnect != NULL) {
        (void)sm->ops->disconnect(sm->ops_ctx);
    }
    if (was_online) {
        sm_emit(sm, VB_EVENT_WIFI_DISCONNECTED, VB_WIFI_REASON_USER_DISCONNECT, 0u);
    }
    return VB_OK;
}

int vb_wifi_sm_start_ap(vb_wifi_sm_t *sm, const vb_wifi_ap_cfg_t *cfg)
{
    int rc;
    size_t slen;

    if (sm == NULL || sm->ops == NULL || cfg == NULL || cfg->ssid == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    slen = strlen(cfg->ssid);
    if (slen == 0u || slen > VB_WIFI_SM_SSID_MAX) {
        return VB_ERR_INVALID_ARG;
    }
    if (cfg->pass != NULL && strlen(cfg->pass) > VB_WIFI_SM_PASS_MAX) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->ops->start_ap == NULL || sm->ops->stop_ap == NULL) {
        return VB_ERR_NOT_SUPPORTED;
    }
    if (sm->state != VB_WIFI_SM_IDLE) {
        return VB_ERR_BUSY;
    }

    /* 进入配网：终止 STA 重连意图，避免退出 AP 后自动恢复连接 */
    sm->auto_reconnect = false;
    sm->user_disconnect = true;
    sm->have_target = false;
    sm_disarm_timer(sm);

    sm->state = VB_WIFI_SM_AP;
    rc = sm->ops->start_ap(sm->ops_ctx, cfg);
    if (rc != VB_OK) {
        sm->state = VB_WIFI_SM_IDLE;
        return rc;
    }
    return VB_OK;
}

int vb_wifi_sm_stop_ap(vb_wifi_sm_t *sm)
{
    int rc;

    if (sm == NULL || sm->ops == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (sm->ops->stop_ap == NULL) {
        return VB_ERR_NOT_SUPPORTED;
    }
    if (sm->state != VB_WIFI_SM_AP) {
        return VB_ERR_STATE;
    }
    rc = sm->ops->stop_ap(sm->ops_ctx);
    if (rc != VB_OK) {
        return rc;
    }
    sm->state = VB_WIFI_SM_IDLE;
    return VB_OK;
}

vb_wifi_sm_state_t vb_wifi_sm_state(const vb_wifi_sm_t *sm)
{
    return (sm == NULL) ? VB_WIFI_SM_IDLE : sm->state;
}
