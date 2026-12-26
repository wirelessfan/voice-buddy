/* test_pm_sm.c — host-buddy M2：vb_pm_sm 契约与状态机回归（基于 pm_mock 双平台能力 profile）
 *
 * 覆盖：初始化校验与能力缓存（XR/BK/裁剪 profile）、get_info 失败清零、
 *       深睡冷启动 boot_wake（含未定义位归一 UNKNOWN、init 不补发事件）、
 *       参数校验顺序（不调 ops）、能力不支持 NOT_SUPPORTED、原地唤醒 out_wake/事件/归一、
 *       on_event==NULL 与 out_wake==NULL、enter 失败回 RUN、休眠锁合并/阻塞/幂等、
 *       DEEP 被接受 → SLEEPING → 锁与再睡均 BUSY → 冷启动恢复、
 *       DEEP 原地唤醒（override 非 0）与 DEEP 进入失败、统计计数核对。 */
#include "host_buddy.h"
#include "vb_pm_sm.h"
#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            return 1;                                                            \
        }                                                                        \
    } while (0)

#define MAX_EVENTS 64
#define CAPS_ALL                                                                 \
    ((1u << (uint32_t)VB_PM_LIGHT_SLEEP) | (1u << (uint32_t)VB_PM_STANDBY) |     \
     (1u << (uint32_t)VB_PM_DEEP_SLEEP))

typedef struct evlog {
    vb_event_t ev[MAX_EVENTS];
    uint32_t wake[MAX_EVENTS];
    uint32_t n;
    bool data_null;
} evlog_t;

static void on_pm_event(void *ctx, vb_event_t ev, const void *data)
{
    evlog_t *log = (evlog_t *)ctx;

    if (log == NULL || log->n >= MAX_EVENTS) {
        return;
    }
    log->ev[log->n] = ev;
    if (data != NULL) {
        log->wake[log->n] = *(const uint32_t *)data;
    } else {
        log->data_null = true;
        log->wake[log->n] = 0u;
    }
    log->n++;
}

static vb_pm_sm_cfg_t make_cfg(vb_host_ctx_t *h, evlog_t *log)
{
    vb_pm_sm_cfg_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.ops = &vb_host_pm_ops;
    cfg.ops_ctx = h;
    cfg.on_event = on_pm_event;
    cfg.cb_ctx = log;
    return cfg;
}

static int setup(vb_host_ctx_t *h, vb_pm_sm_t *sm, evlog_t *log, vb_host_pm_profile_t profile)
{
    vb_pm_sm_cfg_t cfg;

    memset(log, 0, sizeof(*log));
    memset(h, 0, sizeof(*h));
    vb_host_ctx_init(h);
    vb_host_pm_reset(h, profile);
    cfg = make_cfg(h, log);
    return vb_pm_sm_init(sm, &cfg);
}

int main(void)
{
    static vb_host_ctx_t h;
    static vb_pm_sm_t sm;
    static vb_pm_sm_t sm2;
    static vb_pm_sm_t bad_sm;
    static evlog_t log;
    static vb_pm_ops_t bad_ops;
    vb_pm_sm_cfg_t cfg;
    uint32_t w;

    /* ================= A. 初始化校验与能力缓存 ================= */
    memset(&log, 0, sizeof(log));
    memset(&h, 0, sizeof(h));
    vb_host_ctx_init(&h);
    cfg = make_cfg(&h, &log);

    CHECK(vb_pm_sm_init(NULL, &cfg) == VB_ERR_INVALID_ARG);
    CHECK(vb_pm_sm_init(&sm, NULL) == VB_ERR_INVALID_ARG);
    cfg.ops = NULL;
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_ops = vb_host_pm_ops;
    bad_ops.get_info = NULL;
    cfg.ops = &bad_ops;
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_ops = vb_host_pm_ops;
    bad_ops.enter = NULL;
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    cfg.ops = &vb_host_pm_ops;
    CHECK(h.pm.get_info_calls == 0u); /* 参数非法不调 ops */

    /* get_info 失败：原样返回错误码并清零 sm */
    h.pm.get_info_rc = VB_ERR_IO;
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_ERR_IO);
    CHECK(h.pm.get_info_calls == 1u);
    CHECK(sm.ops == NULL && sm.ops_ctx == NULL && sm.on_event == NULL && sm.cb_ctx == NULL);
    CHECK(sm.state == VB_PM_SM_RUN && sm.lock_mask == 0u && sm.boot_wake == 0u);
    CHECK(sm.stats.sleep_requests == 0u && sm.stats.boot_wakes == 0u);
    h.pm.get_info_rc = VB_OK;

    /* XR profile */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_XR) == VB_OK);
    CHECK(sm.ops == &vb_host_pm_ops && sm.ops_ctx == &h && sm.on_event == on_pm_event);
    CHECK(sm.state == VB_PM_SM_RUN && sm.lock_mask == 0u && sm.boot_wake == 0u);
    CHECK(sm.info.mode_caps == CAPS_ALL);
    CHECK(sm.info.wake_caps[VB_PM_RUN] == 0u);
    CHECK(sm.info.wake_caps[VB_PM_LIGHT_SLEEP] == (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC));
    CHECK(sm.info.wake_caps[VB_PM_STANDBY] ==
          (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC | VB_PM_WAKE_WIFI));
    CHECK(sm.info.wake_caps[VB_PM_DEEP_SLEEP] == (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC));
    CHECK(sm.info.boot_wake == 0u);
    CHECK(vb_pm_sm_boot_wake(&sm) == 0u && vb_pm_sm_last_wake(&sm) == 0u);
    CHECK(log.n == 0u && h.pm.get_info_calls == 1u && h.pm.enter_calls == 0u);
    CHECK(sm.stats.sleep_requests == 0u && sm.stats.blocked_by_lock == 0u);
    CHECK(sm.stats.enter_failures == 0u && sm.stats.wake_events == 0u);
    CHECK(sm.stats.wake_unknown == 0u && sm.stats.deep_entries == 0u && sm.stats.boot_wakes == 0u);

    /* BK profile */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_BK) == VB_OK);
    CHECK(sm.info.mode_caps == CAPS_ALL);
    CHECK(sm.info.wake_caps[VB_PM_LIGHT_SLEEP] == (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC));
    CHECK(sm.info.wake_caps[VB_PM_STANDBY] ==
          (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC | VB_PM_WAKE_WIFI | VB_PM_WAKE_BT | VB_PM_WAKE_USB |
           VB_PM_WAKE_TOUCH));
    CHECK(sm.info.wake_caps[VB_PM_DEEP_SLEEP] ==
          (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC | VB_PM_WAKE_USB | VB_PM_WAKE_TOUCH));

    /* 裁剪 profile：仅 LIGHT_SLEEP */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_LIGHT_ONLY) == VB_OK);
    CHECK(sm.info.mode_caps == (1u << (uint32_t)VB_PM_LIGHT_SLEEP));
    CHECK(sm.info.wake_caps[VB_PM_STANDBY] == 0u && sm.info.wake_caps[VB_PM_DEEP_SLEEP] == 0u);

    /* ================= B. 深睡冷启动 boot_wake ================= */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_XR) == VB_OK);
    vb_host_pm_simulate_cold_boot(&h, VB_PM_WAKE_RTC);
    cfg = make_cfg(&h, &log);
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_pm_sm_boot_wake(&sm) == VB_PM_WAKE_RTC && sm.info.boot_wake == VB_PM_WAKE_RTC);
    CHECK(sm.boot_wake == VB_PM_WAKE_RTC && sm.state == VB_PM_SM_RUN);
    CHECK(sm.stats.boot_wakes == 1u && log.n == 0u); /* init 不补发事件 */
    CHECK(h.pm.get_info_calls == 2u);

    /* 冷启动位含未定义位 → 只保留已定义源；仅未定义位/UNKNOWN → UNKNOWN */
    vb_host_pm_simulate_cold_boot(&h, VB_PM_WAKE_GPIO | (1u << 20));
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_pm_sm_boot_wake(&sm) == VB_PM_WAKE_GPIO && sm.stats.boot_wakes == 1u);

    vb_host_pm_simulate_cold_boot(&h, (1u << 20));
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_pm_sm_boot_wake(&sm) == VB_PM_WAKE_UNKNOWN && sm.info.boot_wake == VB_PM_WAKE_UNKNOWN);
    CHECK(sm.stats.boot_wakes == 1u && log.n == 0u);

    vb_host_pm_simulate_cold_boot(&h, VB_PM_WAKE_UNKNOWN);
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_pm_sm_boot_wake(&sm) == VB_PM_WAKE_UNKNOWN && sm.stats.boot_wakes == 1u);

    vb_host_pm_simulate_cold_boot(&h, 0u);
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_pm_sm_boot_wake(&sm) == 0u && sm.stats.boot_wakes == 0u && log.n == 0u);

    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_BK) == VB_OK);
    vb_host_pm_simulate_cold_boot(&h, VB_PM_WAKE_USB);
    cfg = make_cfg(&h, &log);
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_pm_sm_boot_wake(&sm) == VB_PM_WAKE_USB && sm.stats.boot_wakes == 1u);

    /* ================= C. 参数校验：不调 ops、out_wake 置 0 ================= */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_XR) == VB_OK);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(NULL, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_INVALID_ARG);
    CHECK(w == 0u);

    memset(&bad_sm, 0, sizeof(bad_sm));
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&bad_sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) ==
          VB_ERR_INVALID_ARG);
    CHECK(w == 0u && bad_sm.state == VB_PM_SM_RUN);

    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_RUN, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_INVALID_ARG);
    CHECK(w == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_MODE_MAX, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_INVALID_ARG);
    CHECK(w == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, (vb_pm_mode_t)7, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_INVALID_ARG);
    CHECK(w == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, 0u, 0u, &w) == VB_ERR_INVALID_ARG);
    CHECK(w == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO | VB_PM_WAKE_UNKNOWN, 0u, &w) ==
          VB_ERR_INVALID_ARG);
    CHECK(w == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_GPIO | (1u << 8), 0u, &w) ==
          VB_ERR_INVALID_ARG);
    CHECK(w == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_GPIO, 100u, &w) == VB_ERR_INVALID_ARG);
    CHECK(w == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_RTC, 0u, &w) == VB_ERR_INVALID_ARG);
    CHECK(w == 0u);

    CHECK(h.pm.enter_calls == 0u && log.n == 0u);
    CHECK(sm.state == VB_PM_SM_RUN && sm.stats.sleep_requests == 0u);
    CHECK(sm.stats.enter_failures == 0u && sm.stats.blocked_by_lock == 0u);
    CHECK(sm.stats.wake_events == 0u && sm.last_wake == 0u);

    /* ================= D. 能力校验 NOT_SUPPORTED（不调 ops） ================= */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_XR) == VB_OK);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_WIFI, 0u, &w) ==
          VB_ERR_NOT_SUPPORTED);
    CHECK(w == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_USB, 0u, &w) == VB_ERR_NOT_SUPPORTED);
    CHECK(w == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_GPIO | VB_PM_WAKE_BT, 0u, &w) ==
          VB_ERR_NOT_SUPPORTED);
    CHECK(w == 0u);
    CHECK(h.pm.enter_calls == 0u && log.n == 0u && sm.stats.sleep_requests == 0u);
    CHECK(sm.state == VB_PM_SM_RUN && sm.last_wake == 0u);

    /* XR STANDBY 支持 WIFI：合法组合进入并返回 */
    w = 0u;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC | VB_PM_WAKE_WIFI,
                         5000u, &w) == VB_OK);
    CHECK(w == (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC | VB_PM_WAKE_WIFI));
    CHECK(h.pm.enter_calls == 1u && h.pm.last_mode == (int)VB_PM_STANDBY);
    CHECK(h.pm.last_wake_mask == (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC | VB_PM_WAKE_WIFI));
    CHECK(h.pm.last_timeout_ms == 5000u && log.n == 1u && sm.stats.wake_events == 1u);

    /* BK：浅睡不含 WIFI/BT，深睡不含 WIFI/BT，深睡可含 TOUCH/USB */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_BK) == VB_OK);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_WIFI, 0u, &w) == VB_ERR_NOT_SUPPORTED);
    CHECK(w == 0u);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_BT, 0u, &w) == VB_ERR_NOT_SUPPORTED);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_BT, 0u, &w) == VB_ERR_NOT_SUPPORTED);
    CHECK(h.pm.enter_calls == 0u && log.n == 0u && sm.stats.sleep_requests == 0u);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_TOUCH | VB_PM_WAKE_USB, 0u, &w) ==
          VB_OK);
    CHECK(w == 0u && sm.state == VB_PM_SM_SLEEPING && sm.stats.deep_entries == 1u);
    CHECK(h.pm.enter_calls == 1u && h.pm.last_mode == (int)VB_PM_DEEP_SLEEP);
    CHECK(log.n == 0u);

    /* 裁剪 profile：STANDBY/DEEP 不支持，LIGHT 正常 */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_LIGHT_ONLY) == VB_OK);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_NOT_SUPPORTED);
    CHECK(w == 0u);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_NOT_SUPPORTED);
    CHECK(h.pm.enter_calls == 0u && log.n == 0u && sm.stats.sleep_requests == 0u);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_GPIO && log.n == 1u && h.pm.enter_calls == 1u);

    /* ================= E. 原地唤醒：out_wake / 事件 / 归一 ================= */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_XR) == VB_OK);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_GPIO && sm.last_wake == VB_PM_WAKE_GPIO && sm.state == VB_PM_SM_RUN);
    CHECK(vb_pm_sm_last_wake(&sm) == VB_PM_WAKE_GPIO);
    CHECK(log.n == 1u && log.ev[0] == VB_EVENT_PM_WAKE && log.wake[0] == VB_PM_WAKE_GPIO);
    CHECK(!log.data_null);
    CHECK(h.pm.enter_calls == 1u && h.pm.last_mode == (int)VB_PM_LIGHT_SLEEP);
    CHECK(h.pm.last_wake_mask == VB_PM_WAKE_GPIO && h.pm.last_timeout_ms == 0u);
    CHECK(sm.stats.sleep_requests == 1u && sm.stats.wake_events == 1u &&
          sm.stats.wake_unknown == 0u);
    CHECK(sm.stats.enter_failures == 0u && sm.stats.deep_entries == 0u &&
          sm.stats.blocked_by_lock == 0u);

    /* STANDBY + RTC 超时；平台实际返回多位唤醒源 → 原样保留 */
    h.pm.out_wake_override_en = true;
    h.pm.out_wake_override = VB_PM_WAKE_WIFI | VB_PM_WAKE_RTC;
    w = 0u;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC, 5000u, &w) == VB_OK);
    CHECK(w == (VB_PM_WAKE_WIFI | VB_PM_WAKE_RTC));
    CHECK(sm.last_wake == (VB_PM_WAKE_WIFI | VB_PM_WAKE_RTC));
    CHECK(log.n == 2u && log.ev[1] == VB_EVENT_PM_WAKE &&
          log.wake[1] == (VB_PM_WAKE_WIFI | VB_PM_WAKE_RTC));
    CHECK(sm.stats.sleep_requests == 2u && sm.stats.wake_events == 2u &&
          sm.stats.wake_unknown == 0u);
    CHECK(h.pm.enter_calls == 2u && h.pm.last_mode == (int)VB_PM_STANDBY);
    CHECK(h.pm.last_wake_mask == (VB_PM_WAKE_GPIO | VB_PM_WAKE_RTC));
    CHECK(h.pm.last_timeout_ms == 5000u);

    /* 未定义位 / 0 / 仅 UNKNOWN → UNKNOWN 并计数 */
    h.pm.out_wake_override = 1u << 20;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_UNKNOWN && sm.last_wake == VB_PM_WAKE_UNKNOWN);
    CHECK(log.n == 3u && log.wake[2] == VB_PM_WAKE_UNKNOWN);
    CHECK(sm.stats.wake_unknown == 1u && sm.stats.wake_events == 3u);

    h.pm.out_wake_override = VB_PM_WAKE_UNKNOWN | VB_PM_WAKE_GPIO; /* 可辨识位优先，丢弃 UNKNOWN */
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_GPIO && sm.last_wake == VB_PM_WAKE_GPIO);
    CHECK(log.n == 4u && log.wake[3] == VB_PM_WAKE_GPIO);
    CHECK(sm.stats.wake_unknown == 1u && sm.stats.wake_events == 4u);

    h.pm.out_wake_override = 0u; /* 平台违反约定：原地唤醒未填源 */
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_UNKNOWN && sm.last_wake == VB_PM_WAKE_UNKNOWN);
    CHECK(sm.state == VB_PM_SM_RUN && log.n == 5u && log.wake[4] == VB_PM_WAKE_UNKNOWN);
    CHECK(sm.stats.wake_unknown == 2u && sm.stats.wake_events == 5u);
    h.pm.out_wake_override_en = false;
    h.pm.out_wake_override = 0u;

    /* out_wake 可为 NULL：状态/事件/计数照常 */
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_RTC, 1000u, NULL) == VB_OK);
    CHECK(log.n == 6u && log.wake[5] == VB_PM_WAKE_RTC && sm.last_wake == VB_PM_WAKE_RTC);
    CHECK(sm.stats.wake_events == 6u && h.pm.last_timeout_ms == 1000u);

    /* on_event==NULL：不崩溃，状态/out_wake/计数照常 */
    cfg = make_cfg(&h, &log);
    cfg.on_event = NULL;
    cfg.cb_ctx = NULL;
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_OK);
    w = 0u;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_WIFI, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_WIFI && sm.last_wake == VB_PM_WAKE_WIFI);
    CHECK(sm.stats.wake_events == 1u && log.n == 6u);

    /* ================= F. enter 失败：回 RUN、计失败、无事件 ================= */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_XR) == VB_OK);
    w = 0u;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    h.pm.enter_rc = VB_ERR_PM_BASE - 3; /* port 翻译后的分段错误码应原样回传 */
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_RTC, 2000u, &w) ==
          (VB_ERR_PM_BASE - 3));
    CHECK(w == 0u && sm.state == VB_PM_SM_RUN);
    CHECK(sm.stats.sleep_requests == 2u && sm.stats.enter_failures == 1u);
    CHECK(sm.stats.wake_events == 1u && sm.last_wake == VB_PM_WAKE_GPIO);
    CHECK(log.n == 1u);
    CHECK(h.pm.enter_calls == 2u && h.pm.last_mode == (int)VB_PM_STANDBY);
    CHECK(h.pm.last_wake_mask == VB_PM_WAKE_RTC && h.pm.last_timeout_ms == 2000u);

    h.pm.enter_rc = VB_OK;
    w = 0u;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_GPIO && sm.state == VB_PM_SM_RUN);
    CHECK(sm.stats.enter_failures == 1u && sm.stats.wake_events == 2u);
    CHECK(log.n == 2u && log.wake[1] == VB_PM_WAKE_GPIO && h.pm.enter_calls == 3u);

    /* ================= G. 休眠锁 ================= */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_XR) == VB_OK);
    CHECK(vb_pm_sm_lock(NULL, 1u) == VB_ERR_INVALID_ARG);
    CHECK(vb_pm_sm_lock(&sm, 0u) == VB_ERR_INVALID_ARG);
    CHECK(vb_pm_sm_unlock(NULL, 1u) == VB_ERR_INVALID_ARG);
    CHECK(vb_pm_sm_unlock(&sm, 0u) == VB_ERR_INVALID_ARG);
    memset(&bad_sm, 0, sizeof(bad_sm));
    CHECK(vb_pm_sm_lock(&bad_sm, 1u) == VB_ERR_INVALID_ARG);
    CHECK(vb_pm_sm_unlock(&bad_sm, 1u) == VB_ERR_INVALID_ARG);
    CHECK(sm.lock_mask == 0u && log.n == 0u && h.pm.enter_calls == 0u);

    CHECK(vb_pm_sm_lock(&sm, 1u) == VB_OK);
    CHECK(sm.lock_mask == 1u);
    CHECK(vb_pm_sm_lock(&sm, 2u) == VB_OK); /* 合并不同 bit */
    CHECK(sm.lock_mask == 3u);
    CHECK(vb_pm_sm_lock(&sm, 1u) == VB_OK); /* 重复置位幂等 */
    CHECK(sm.lock_mask == 3u);

    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_BUSY);
    CHECK(w == 0u && h.pm.enter_calls == 0u && log.n == 0u);
    CHECK(sm.stats.blocked_by_lock == 1u && sm.stats.sleep_requests == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_RTC, 100u, &w) == VB_ERR_BUSY);
    CHECK(w == 0u && sm.stats.blocked_by_lock == 2u && h.pm.enter_calls == 0u);

    CHECK(vb_pm_sm_unlock(&sm, 4u) == VB_OK); /* 未置位 bit 幂等 */
    CHECK(sm.lock_mask == 3u);
    CHECK(vb_pm_sm_unlock(&sm, 1u) == VB_OK);
    CHECK(sm.lock_mask == 2u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_BUSY);
    CHECK(w == 0u && sm.stats.blocked_by_lock == 3u && h.pm.enter_calls == 0u);
    CHECK(vb_pm_sm_unlock(&sm, 2u) == VB_OK);
    CHECK(sm.lock_mask == 0u);
    CHECK(vb_pm_sm_unlock(&sm, 2u) == VB_OK); /* 已清零再解锁幂等 */
    CHECK(sm.lock_mask == 0u);

    w = 0u;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_GPIO && log.n == 1u && h.pm.enter_calls == 1u);
    CHECK(sm.stats.blocked_by_lock == 3u && sm.stats.sleep_requests == 1u &&
          sm.stats.wake_events == 1u);

    /* 参数非法优先于锁检查：上锁时非法参数仍 INVALID_ARG 且不计阻塞 */
    CHECK(vb_pm_sm_lock(&sm, 1u) == VB_OK);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, 0u, 0u, &w) == VB_ERR_INVALID_ARG);
    CHECK(w == 0u && sm.stats.blocked_by_lock == 3u && h.pm.enter_calls == 1u);
    CHECK(vb_pm_sm_unlock(&sm, 1u) == VB_OK && sm.lock_mask == 0u);

    /* ================= H. 深睡被接受 → SLEEPING → 冷启动 ================= */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_XR) == VB_OK);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_RTC, 60000u, &w) == VB_OK);
    CHECK(w == 0u && sm.state == VB_PM_SM_SLEEPING && vb_pm_sm_state(&sm) == VB_PM_SM_SLEEPING);
    CHECK(sm.stats.deep_entries == 1u && sm.stats.sleep_requests == 1u);
    CHECK(sm.stats.wake_events == 0u && sm.stats.wake_unknown == 0u);
    CHECK(sm.last_wake == 0u && log.n == 0u);
    CHECK(h.pm.enter_calls == 1u && h.pm.last_mode == (int)VB_PM_DEEP_SLEEP);
    CHECK(h.pm.last_wake_mask == VB_PM_WAKE_RTC && h.pm.last_timeout_ms == 60000u);

    /* SLEEPING 中：sleep/lock/unlock 均 BUSY，不调 ops、不计锁阻塞 */
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_BUSY);
    CHECK(w == 0u && h.pm.enter_calls == 1u && sm.stats.sleep_requests == 1u);
    CHECK(sm.stats.blocked_by_lock == 0u);
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_BUSY);
    CHECK(w == 0u && h.pm.enter_calls == 1u);
    CHECK(vb_pm_sm_lock(&sm, 1u) == VB_ERR_BUSY && sm.lock_mask == 0u);
    CHECK(vb_pm_sm_unlock(&sm, 1u) == VB_ERR_BUSY);
    CHECK(sm.state == VB_PM_SM_SLEEPING && log.n == 0u);

    /* 模拟深睡冷启动：复位后重新 init 读 boot_wake（不补发事件） */
    vb_host_pm_simulate_cold_boot(&h, VB_PM_WAKE_RTC);
    cfg = make_cfg(&h, &log);
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_pm_sm_boot_wake(&sm) == VB_PM_WAKE_RTC && sm.info.boot_wake == VB_PM_WAKE_RTC);
    CHECK(sm.state == VB_PM_SM_RUN && sm.stats.boot_wakes == 1u);
    CHECK(sm.stats.deep_entries == 0u && sm.stats.sleep_requests == 0u);
    CHECK(sm.last_wake == 0u && sm.lock_mask == 0u && log.n == 0u);
    CHECK(h.pm.get_info_calls == 2u);
    w = 0u;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_GPIO && log.n == 1u);

    /* 新实例冷启动：确认未定义位归 UNKNOWN、boot_wakes 独立计数 */
    vb_host_pm_simulate_cold_boot(&h, (1u << 20));
    cfg = make_cfg(&h, &log);
    CHECK(vb_pm_sm_init(&sm2, &cfg) == VB_OK);
    CHECK(vb_pm_sm_boot_wake(&sm2) == VB_PM_WAKE_UNKNOWN && sm2.stats.boot_wakes == 1u);
    CHECK(log.n == 1u);

    /* ================= I. 深睡原地唤醒（override 非 0）与进入失败 ================= */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_BK) == VB_OK);
    h.pm.out_wake_override_en = true;
    h.pm.out_wake_override = VB_PM_WAKE_GPIO;
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_GPIO && sm.state == VB_PM_SM_RUN);
    CHECK(sm.last_wake == VB_PM_WAKE_GPIO && sm.stats.wake_events == 1u);
    CHECK(sm.stats.deep_entries == 0u && sm.stats.wake_unknown == 0u);
    CHECK(log.n == 1u && log.wake[0] == VB_PM_WAKE_GPIO);

    h.pm.out_wake_override = 0x0000f000u; /* 仅未定义位 → UNKNOWN */
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    CHECK(w == VB_PM_WAKE_UNKNOWN && sm.state == VB_PM_SM_RUN);
    CHECK(sm.stats.deep_entries == 0u && sm.stats.wake_unknown == 1u &&
          sm.stats.wake_events == 2u);
    CHECK(log.n == 2u && log.wake[1] == VB_PM_WAKE_UNKNOWN);

    h.pm.out_wake_override = 0u; /* 显式 override=0 仍表示「已接受等待复位」 */
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_TOUCH, 0u, &w) == VB_OK);
    CHECK(w == 0u && sm.state == VB_PM_SM_SLEEPING && sm.stats.deep_entries == 1u);
    CHECK(log.n == 2u);
    h.pm.out_wake_override_en = false;

    /* 深睡进入失败：回 RUN、计失败、无事件 */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_BK) == VB_OK);
    h.pm.enter_rc = VB_ERR_STATE;
    w = 0xdeadbeefu;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_TOUCH, 0u, &w) == VB_ERR_STATE);
    CHECK(w == 0u && sm.state == VB_PM_SM_RUN && log.n == 0u);
    CHECK(sm.stats.enter_failures == 1u && sm.stats.deep_entries == 0u);
    CHECK(sm.stats.sleep_requests == 1u && sm.stats.wake_events == 0u);
    CHECK(h.pm.enter_calls == 1u && h.pm.last_mode == (int)VB_PM_DEEP_SLEEP);
    h.pm.enter_rc = VB_OK;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_TOUCH, 0u, &w) == VB_OK);
    CHECK(w == 0u && sm.state == VB_PM_SM_SLEEPING && sm.stats.deep_entries == 1u);
    CHECK(sm.stats.enter_failures == 1u && h.pm.enter_calls == 2u && log.n == 0u);

    /* BK 深睡冷启动：未定义位归 UNKNOWN，init 不补发事件 */
    vb_host_pm_simulate_cold_boot(&h, (1u << 20));
    cfg = make_cfg(&h, &log);
    CHECK(vb_pm_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_pm_sm_boot_wake(&sm) == VB_PM_WAKE_UNKNOWN && sm.stats.boot_wakes == 1u);
    CHECK(sm.state == VB_PM_SM_RUN && log.n == 0u);

    /* ================= J. 访问器空指针安全 ================= */
    CHECK(vb_pm_sm_state(NULL) == VB_PM_SM_RUN);
    CHECK(vb_pm_sm_boot_wake(NULL) == 0u);
    CHECK(vb_pm_sm_last_wake(NULL) == 0u);

    /* ================= K. 统计累积核对 ================= */
    CHECK(setup(&h, &sm, &log, VB_HOST_PM_PROFILE_XR) == VB_OK);
    CHECK(vb_pm_sm_lock(&sm, 1u) == VB_OK);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_BUSY);
    CHECK(vb_pm_sm_unlock(&sm, 1u) == VB_OK);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_OK);
    h.pm.out_wake_override_en = true;
    h.pm.out_wake_override = 1u << 20;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_STANDBY, VB_PM_WAKE_RTC, 100u, &w) == VB_OK);
    h.pm.out_wake_override_en = false;
    h.pm.out_wake_override = 0u;
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_DEEP_SLEEP, VB_PM_WAKE_RTC, 100u, &w) == VB_OK);
    CHECK(vb_pm_sm_sleep(&sm, VB_PM_LIGHT_SLEEP, VB_PM_WAKE_GPIO, 0u, &w) == VB_ERR_BUSY);
    CHECK(sm.stats.sleep_requests == 3u);
    CHECK(sm.stats.blocked_by_lock == 1u);
    CHECK(sm.stats.enter_failures == 0u);
    CHECK(sm.stats.wake_events == 2u);
    CHECK(sm.stats.wake_unknown == 1u);
    CHECK(sm.stats.deep_entries == 1u);
    CHECK(sm.stats.boot_wakes == 0u);

    printf("PASS: vb_pm_sm (xr/bk profiles, lock blocks %u, wake events %u, deep entries %u, "
           "cold boots %u)\n",
           (unsigned)sm.stats.blocked_by_lock, (unsigned)sm.stats.wake_events,
           (unsigned)sm.stats.deep_entries, (unsigned)sm2.stats.boot_wakes);
    return 0;
}
