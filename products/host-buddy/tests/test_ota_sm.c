/* test_ota_sm.c — host-buddy M2：vb_ota_sm 契约与状态机回归（基于 ota_mock 两种平台语义）
 *
 * 覆盖：初始化校验/默认值/get_info 恢复、XR 型永久切换（无确认/无回滚）、
 *       BK A/B 型下载→校验布防→重启→确认、确认失败与超时自动回滚、回滚失败、
 *       无回滚能力保护、begin/write/verify 失败自动 abort、37% 写入失败后掉电重试、
 *       get_info 失败降级、手动 abort/rollback、参数与状态边界。 */
#include "host_buddy.h"
#include "vb_ota_sm.h"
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

typedef struct evlog {
    vb_event_t ev[MAX_EVENTS];
    vb_ota_event_info_t info[MAX_EVENTS];
    uint32_t n;
} evlog_t;

static uint8_t g_chunk[2000];

static void on_sm_event(void *ctx, vb_event_t ev, const vb_ota_event_info_t *info)
{
    evlog_t *log = (evlog_t *)ctx;

    if (log->n >= MAX_EVENTS) {
        return;
    }
    log->ev[log->n] = ev;
    if (info != NULL) {
        log->info[log->n] = *info;
    } else {
        memset(&log->info[log->n], 0, sizeof(log->info[log->n]));
    }
    log->n++;
}

static vb_ota_sm_cfg_t make_cfg(vb_host_ctx_t *h, evlog_t *log)
{
    vb_ota_sm_cfg_t cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.ops = &vb_host_ota_ops;
    cfg.ops_ctx = h;
    cfg.osal = &vb_host_osal_ops;
    cfg.osal_ctx = h;
    cfg.on_event = on_sm_event;
    cfg.cb_ctx = log;
    cfg.confirm_timeout_ms = 0u;
    return cfg;
}

static void reset_ctx(vb_host_ctx_t *h, evlog_t *log, vb_host_ota_mode_t mode)
{
    memset(log, 0, sizeof(*log));
    vb_host_ctx_init(h);
    vb_host_ota_reset(h, mode);
}

/* 驱动一次完整升级（2×1000B）并重启，停在 PENDING_CONFIRM（BK A/B 模式） */
static int goto_pending(vb_host_ctx_t *h, vb_ota_sm_t *sm, evlog_t *log,
                        const vb_ota_ops_t *ops, uint32_t timeout_ms)
{
    vb_ota_sm_cfg_t cfg = make_cfg(h, log);

    if (ops != NULL) {
        cfg.ops = ops;
    }
    cfg.confirm_timeout_ms = timeout_ms;
    CHECK(vb_ota_sm_init(sm, &cfg) == VB_OK);
    CHECK(vb_ota_sm_begin(sm, 2000u) == VB_OK);
    CHECK(vb_ota_sm_write(sm, g_chunk, 1000u) == VB_OK);
    CHECK(vb_ota_sm_write(sm, g_chunk, 1000u) == VB_OK);
    CHECK(vb_ota_sm_finish(sm) == VB_OK);
    CHECK(vb_ota_sm_state(sm) == VB_OTA_SM_ARMED);
    vb_host_ota_simulate_reboot(h);
    CHECK(vb_ota_sm_init(sm, &cfg) == VB_OK);
    CHECK(vb_ota_sm_state(sm) == VB_OTA_SM_PENDING_CONFIRM);
    return 0;
}

int main(void)
{
    static vb_host_ctx_t h;
    static vb_ota_sm_t sm;
    static vb_ota_sm_t sm_def;
    static vb_ota_sm_t sm2;
    static evlog_t log;
    static vb_ota_ops_t bad_ops;
    static vb_ota_ops_t no_rb_ops;
    static vb_osal_ops_t bad_osal;
    vb_ota_sm_cfg_t cfg;
    uint32_t i;

    /* ================= A. 初始化校验、默认值与恢复 ================= */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_XR);
    cfg = make_cfg(&h, &log);
    CHECK(vb_ota_sm_init(NULL, &cfg) == VB_ERR_INVALID_ARG);
    CHECK(vb_ota_sm_init(&sm, NULL) == VB_ERR_INVALID_ARG);
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(sm.confirm_timeout_ms == VB_OTA_SM_DEFAULT_CONFIRM_TIMEOUT_MS);
    CHECK(sm.rollback_supported == false);
    CHECK(strcmp(sm.info.version, "1.0.0") == 0 && sm.info.image_size == 4096u);
    CHECK(sm.info.state == VB_OTA_IDLE);
    CHECK(sm.timer_id >= 0 && h.osal.timers[sm.timer_id].used);
    CHECK(h.osal.timers[sm.timer_id].period_ms == VB_OTA_SM_TICK_MS);
    CHECK(h.osal.timers[sm.timer_id].running == false); /* IDLE 不启计时 */
    CHECK(h.ota.get_info_calls == 1u && log.n == 0u);

    bad_ops = vb_host_ota_ops;
    bad_ops.begin = NULL;
    cfg.ops = &bad_ops;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_ops = vb_host_ota_ops;
    bad_ops.write = NULL;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_ops = vb_host_ota_ops;
    bad_ops.verify_and_switch = NULL;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_ops = vb_host_ota_ops;
    bad_ops.confirm = NULL;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_ops = vb_host_ota_ops;
    bad_ops.abort = NULL;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_ops = vb_host_ota_ops;
    bad_ops.get_info = NULL;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    cfg.ops = &vb_host_ota_ops;

    bad_osal = vb_host_osal_ops;
    bad_osal.timer_create = NULL;
    cfg.osal = &bad_osal;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_osal = vb_host_osal_ops;
    bad_osal.timer_start = NULL;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_osal = vb_host_osal_ops;
    bad_osal.timer_stop = NULL;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_osal = vb_host_osal_ops;
    bad_osal.timer_delete = NULL;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    bad_osal = vb_host_osal_ops;
    bad_osal.millis = NULL;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_ERR_INVALID_ARG);
    cfg.osal = &vb_host_osal_ops;

    /* rollback 为 NULL 合法：初始化成功且 rollback_supported = false */
    no_rb_ops = vb_host_ota_ops;
    no_rb_ops.rollback = NULL;
    cfg.ops = &no_rb_ops;
    cfg.confirm_timeout_ms = 0u;
    cfg.on_event = NULL;
    cfg.cb_ctx = NULL;
    CHECK(vb_ota_sm_init(&sm_def, &cfg) == VB_OK);
    CHECK(sm_def.rollback_supported == false);
    CHECK(sm_def.confirm_timeout_ms == VB_OTA_SM_DEFAULT_CONFIRM_TIMEOUT_MS);

    /* init 时 get_info 失败：原样返回，sm 清零、timer_id = -1 */
    h.ota.get_info_rc = VB_ERR_IO;
    CHECK(vb_ota_sm_init(&sm2, &cfg) == VB_ERR_IO);
    CHECK(vb_ota_sm_state(&sm2) == VB_OTA_SM_IDLE);
    CHECK(sm2.timer_id == -1 && sm2.ops == NULL);
    h.ota.get_info_rc = VB_OK;

    /* get_info 返回 PENDING_CONFIRM 时 init 恢复状态并启动超时计时（BK 模式） */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_AB);
    cfg = make_cfg(&h, &log);
    cfg.confirm_timeout_ms = 500u;
    h.ota.pending_confirm = true;
    h.ota.active_slot = 1;
    h.ota.boot_slot = 1;
    CHECK(vb_ota_sm_init(&sm2, &cfg) == VB_OK);
    CHECK(vb_ota_sm_state(&sm2) == VB_OTA_SM_PENDING_CONFIRM);
    CHECK(sm2.confirm_required && sm2.rollback_supported);
    CHECK(sm2.info.state == VB_OTA_PENDING_CONFIRM);
    CHECK(sm2.timer_id >= 0 && h.osal.timers[sm2.timer_id].running);
    CHECK(sm2.confirm_deadline_ms == 500u);

    /* ================= B. XR872 型：永久切换、无确认、无回滚 ================= */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_XR);
    cfg = make_cfg(&h, &log);
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_OK);
    CHECK(sm.rollback_supported == false);

    CHECK(vb_ota_sm_begin(&sm, 0u) == VB_ERR_INVALID_ARG);
    CHECK(h.ota.begin_calls == 0u && vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);

    CHECK(vb_ota_sm_begin(&sm, 1000u) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_DOWNLOADING);
    CHECK(h.ota.begin_calls == 1u && h.ota.expected_size == 1000u);
    CHECK(h.ota.boot_slot == 0 && h.ota.pending_confirm == false);
    CHECK(vb_ota_sm_begin(&sm, 1000u) == VB_ERR_BUSY); /* 下载中拒绝 */
    CHECK(h.ota.begin_calls == 1u);

    /* 参数/越界拒绝：不调用 ops、状态不变 */
    CHECK(vb_ota_sm_write(&sm, NULL, 10u) == VB_ERR_INVALID_ARG);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 0u) == VB_ERR_INVALID_ARG);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 1001u) == VB_ERR_INVALID_ARG);
    CHECK(h.ota.write_calls == 0u && vb_ota_sm_state(&sm) == VB_OTA_SM_DOWNLOADING);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 400u) == VB_OK);
    CHECK(sm.bytes_written == 400u && sm.stats.write_calls == 1u);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 601u) == VB_ERR_INVALID_ARG); /* 超剩余 600 */
    CHECK(h.ota.write_calls == 1u && sm.bytes_written == 400u);

    /* 未收满 finish 返回 STATE，不触发校验 */
    CHECK(vb_ota_sm_finish(&sm) == VB_ERR_STATE);
    CHECK(h.ota.verify_calls == 0u && vb_ota_sm_state(&sm) == VB_OTA_SM_DOWNLOADING);
    CHECK(sm.stats.finish_calls == 0u);

    CHECK(vb_ota_sm_write(&sm, g_chunk, 600u) == VB_OK);
    CHECK(sm.bytes_written == 1000u && sm.stats.bytes_written_total == 1000u);
    CHECK(vb_ota_sm_finish(&sm) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_ARMED);
    CHECK(h.ota.verify_calls == 1u && h.ota.verify_calls == sm.stats.finish_calls);
    CHECK(sm.stats.installed == 1u && sm.stats.verify_failures == 0u);
    CHECK(h.ota.boot_slot == 1 && h.ota.pending_confirm == false);
    CHECK(h.ota.active_slot == 0); /* 尚未重启，仍运行旧镜像 */
    CHECK(sm.confirm_required == false);
    CHECK(log.n == 1u && log.ev[0] == VB_EVENT_OTA_DONE);
    CHECK(log.info[0].status == VB_OK && log.info[0].confirm_required == 0u);
    CHECK(h.ota.reboots == 0u); /* ops 不重启 */

    /* XR 无待确认态：confirm 不可达（STATE），rollback 返回 NOT_SUPPORTED 且不调 ops */
    CHECK(vb_ota_sm_confirm(&sm) == VB_ERR_STATE);
    CHECK(h.ota.confirm_calls == 0u);
    CHECK(vb_ota_sm_rollback(&sm) == VB_ERR_NOT_SUPPORTED);
    CHECK(h.ota.rollback_calls == 0u);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_ARMED);
    CHECK(vb_ota_sm_begin(&sm, 100u) == VB_ERR_STATE); /* ARMED 拒绝新升级 */
    CHECK(vb_ota_sm_finish(&sm) == VB_ERR_STATE);
    CHECK(log.n == 1u);

    /* 重启后永久运行新镜像：init 恢复 IDLE，版本/大小切到新槽 */
    vb_host_ota_simulate_reboot(&h);
    CHECK(h.ota.active_slot == 1 && h.ota.boot_slot == 1);
    CHECK(vb_ota_sm_init(&sm2, &cfg) == VB_OK);
    CHECK(vb_ota_sm_state(&sm2) == VB_OTA_SM_IDLE);
    CHECK(strcmp(sm2.info.version, "2.0.0") == 0 && sm2.info.image_size == 1000u);
    CHECK(sm2.info.state == VB_OTA_IDLE && sm2.rollback_supported == false);
    CHECK(sm2.timer_id >= 0 && h.osal.timers[sm2.timer_id].running == false);
    CHECK(log.n == 1u);
    vb_host_osal_advance(&h, 2000u);
    CHECK(log.n == 1u && vb_ota_sm_state(&sm2) == VB_OTA_SM_IDLE);

    /* ================= C. BK7258 A/B 型：布防→重启→确认 ================= */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_AB);
    cfg = make_cfg(&h, &log);
    cfg.confirm_timeout_ms = 500u;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_OK);
    CHECK(sm.rollback_supported == true);
    CHECK(h.osal.timers[sm.timer_id].running == false);

    CHECK(vb_ota_sm_begin(&sm, 1000u) == VB_OK);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 500u) == VB_OK);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 500u) == VB_OK);
    CHECK(vb_ota_sm_finish(&sm) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_ARMED);
    CHECK(sm.confirm_required == true);
    CHECK(h.ota.boot_slot == 1 && h.ota.pending_confirm == true);
    CHECK(h.ota.active_slot == 0 && h.ota.reboots == 0u);
    CHECK(h.ota.get_info_calls == 2u); /* init + finish 后判定 */
    CHECK(log.n == 1u && log.ev[0] == VB_EVENT_OTA_DONE);
    CHECK(log.info[0].status == VB_OK && log.info[0].confirm_required == 1u);
    CHECK(vb_ota_sm_begin(&sm, 100u) == VB_ERR_STATE);
    CHECK(vb_ota_sm_confirm(&sm) == VB_ERR_STATE); /* ARMED 不能直接 confirm，须重启后 */

    /* 重启进入新镜像试运行：init 恢复 PENDING_CONFIRM 并启动确认计时 */
    vb_host_ota_simulate_reboot(&h);
    CHECK(h.ota.active_slot == 1 && h.ota.pending_confirm == true);
    CHECK(vb_ota_sm_init(&sm2, &cfg) == VB_OK);
    CHECK(vb_ota_sm_state(&sm2) == VB_OTA_SM_PENDING_CONFIRM);
    CHECK(sm2.confirm_required && sm2.rollback_supported);
    CHECK(strcmp(sm2.info.version, "2.0.0") == 0 && sm2.info.image_size == 1000u);
    CHECK(sm2.info.state == VB_OTA_PENDING_CONFIRM);
    CHECK(h.osal.timers[sm2.timer_id].running == true);
    CHECK(log.n == 1u); /* init 不发事件 */
    CHECK(vb_ota_sm_begin(&sm2, 100u) == VB_ERR_STATE);
    CHECK(vb_ota_sm_finish(&sm2) == VB_ERR_STATE);

    /* confirm 失败：保持 PENDING_CONFIRM、计时不解除、无事件 */
    h.ota.confirm_rc = VB_ERR_IO;
    CHECK(vb_ota_sm_confirm(&sm2) == VB_ERR_IO);
    CHECK(vb_ota_sm_state(&sm2) == VB_OTA_SM_PENDING_CONFIRM);
    CHECK(sm2.stats.confirm_failures == 1u && sm2.stats.confirmed == 0u);
    CHECK(h.ota.confirm_calls == 1u && h.ota.pending_confirm == true);
    CHECK(h.osal.timers[sm2.timer_id].running == true);
    CHECK(log.n == 1u);

    /* confirm 成功：解除计时、回 IDLE、事件不重复 */
    h.ota.confirm_rc = VB_OK;
    CHECK(vb_ota_sm_confirm(&sm2) == VB_OK);
    CHECK(vb_ota_sm_state(&sm2) == VB_OTA_SM_IDLE);
    CHECK(sm2.stats.confirmed == 1u && sm2.confirm_required == false);
    CHECK(sm2.info.state == VB_OTA_IDLE);
    CHECK(h.ota.confirm_calls == 2u && h.ota.pending_confirm == false);
    CHECK(h.osal.timers[sm2.timer_id].running == false);
    CHECK(log.n == 1u);
    CHECK(vb_ota_sm_confirm(&sm2) == VB_ERR_STATE);
    vb_host_osal_advance(&h, 3000u); /* 已确认：不再超时回滚 */
    CHECK(vb_ota_sm_state(&sm2) == VB_OTA_SM_IDLE && h.ota.rollback_calls == 0u);
    CHECK(sm2.stats.confirm_timeouts == 0u && log.n == 1u);
    CHECK(h.ota.active_slot == 1 && h.ota.boot_slot == 1);

    /* 再次 init：读取到永久镜像 IDLE */
    CHECK(vb_ota_sm_init(&sm2, &cfg) == VB_OK);
    CHECK(vb_ota_sm_state(&sm2) == VB_OTA_SM_IDLE && sm2.info.state == VB_OTA_IDLE);
    CHECK(h.osal.timers[sm2.timer_id].running == false);

    /* ================= D. 确认超时：自动回滚 / 回滚失败 / 无回滚能力 ================= */
    /* D1. 超时自动回滚成功：FAILED(VB_ERR_TIMEOUT)，状态回 IDLE */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_AB);
    CHECK(goto_pending(&h, &sm, &log, NULL, 500u) == 0);
    CHECK(log.n == 1u && log.ev[0] == VB_EVENT_OTA_DONE && log.info[0].confirm_required == 1u);
    vb_host_osal_advance(&h, 400u);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_PENDING_CONFIRM && h.ota.rollback_calls == 0u);
    vb_host_osal_advance(&h, 99u);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_PENDING_CONFIRM && log.n == 1u);
    vb_host_osal_advance(&h, 1u); /* 500 ms 到期 */
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(sm.stats.confirm_timeouts == 1u && sm.stats.rollbacks == 1u);
    CHECK(h.ota.rollback_calls == 1u && h.ota.pending_confirm == false);
    CHECK(h.ota.boot_slot == 0 && h.ota.active_slot == 1); /* 下次启动回旧槽 */
    CHECK(log.n == 2u && log.ev[1] == VB_EVENT_OTA_FAILED);
    CHECK(log.info[1].status == VB_ERR_TIMEOUT && log.info[1].confirm_required == 0u);
    CHECK(h.osal.timers[sm.timer_id].running == false);
    vb_host_osal_advance(&h, 2000u); /* 计时已停，不重复回滚/上报 */
    CHECK(log.n == 2u && h.ota.rollback_calls == 1u && sm.stats.rollbacks == 1u);
    vb_host_ota_simulate_reboot(&h);
    CHECK(h.ota.active_slot == 0);
    CHECK(vb_ota_sm_init(&sm2, &cfg) == VB_OK);
    CHECK(vb_ota_sm_state(&sm2) == VB_OTA_SM_IDLE);
    CHECK(strcmp(sm2.info.version, "1.0.0") == 0);

    /* D2. 超时回滚失败：保持 PENDING_CONFIRM、上报 FAILED(rc)、计时解除；之后可手动回滚 */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_AB);
    CHECK(goto_pending(&h, &sm, &log, NULL, 500u) == 0);
    h.ota.rollback_rc = VB_ERR_IO;
    vb_host_osal_advance(&h, 500u);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_PENDING_CONFIRM);
    CHECK(sm.stats.confirm_timeouts == 1u && sm.stats.rollbacks == 0u);
    CHECK(sm.stats.rollback_failures == 1u && sm.confirm_required == true);
    CHECK(h.ota.rollback_calls == 1u && h.ota.pending_confirm == true);
    CHECK(log.n == 2u && log.ev[1] == VB_EVENT_OTA_FAILED);
    CHECK(log.info[1].status == VB_ERR_IO && log.info[1].confirm_required == 0u);
    vb_host_osal_advance(&h, 1000u); /* 不重试 */
    CHECK(log.n == 2u && h.ota.rollback_calls == 1u);
    h.ota.rollback_rc = VB_OK;
    CHECK(vb_ota_sm_rollback(&sm) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(sm.stats.rollbacks == 1u && sm.confirm_required == false);
    CHECK(h.ota.rollback_calls == 2u && h.ota.boot_slot == 0);
    CHECK(log.n == 2u); /* 手动回滚不发事件 */
    CHECK(vb_ota_sm_rollback(&sm) == VB_ERR_STATE);

    /* D3. AB 平台但 ops->rollback == NULL：超时不调 ops，上报 NOT_SUPPORTED 并保持待确认 */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_AB);
    CHECK(goto_pending(&h, &sm, &log, &no_rb_ops, 500u) == 0);
    CHECK(sm.rollback_supported == false);
    CHECK(vb_ota_sm_rollback(&sm) == VB_ERR_NOT_SUPPORTED);
    CHECK(h.ota.rollback_calls == 0u);
    vb_host_osal_advance(&h, 500u);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_PENDING_CONFIRM);
    CHECK(sm.stats.confirm_timeouts == 1u && sm.stats.rollbacks == 0u);
    CHECK(log.n == 2u && log.ev[1] == VB_EVENT_OTA_FAILED);
    CHECK(log.info[1].status == VB_ERR_NOT_SUPPORTED);
    CHECK(h.ota.rollback_calls == 0u && h.ota.pending_confirm == true);
    CHECK(h.osal.timers[sm.timer_id].running == false);

    /* ================= E. 失败路径与掉电重试 ================= */
    /* E1. begin 同步失败：回 IDLE、上报 FAILED、可重试 */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_AB);
    cfg = make_cfg(&h, &log);
    cfg.confirm_timeout_ms = 5000u;
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_OK);
    h.ota.begin_rc = VB_ERR_IO;
    CHECK(vb_ota_sm_begin(&sm, 1000u) == VB_ERR_IO);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(sm.stats.begin_calls == 1u && sm.stats.begin_failures == 1u);
    CHECK(sm.expected_size == 0u && sm.bytes_written == 0u);
    CHECK(h.ota.begin_calls == 1u && h.ota.session_active == false);
    CHECK(log.n == 1u && log.ev[0] == VB_EVENT_OTA_FAILED);
    CHECK(log.info[0].status == VB_ERR_IO && log.info[0].confirm_required == 0u);
    h.ota.begin_rc = VB_OK;

    /* E2. 写到 37% 失败：自动 abort、回 IDLE、保留已成功字节统计 */
    h.ota.write_fail_at_bytes = 3700u;
    CHECK(vb_ota_sm_begin(&sm, 10000u) == VB_OK);
    for (i = 0u; i < 3u; i++) {
        CHECK(vb_ota_sm_write(&sm, g_chunk, 1000u) == VB_OK);
    }
    CHECK(sm.bytes_written == 3000u && h.ota.session_bytes == 3000u);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 1000u) == VB_ERR_IO); /* 3000+1000 > 3700 */
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(sm.stats.write_calls == 4u && sm.stats.write_failures == 1u);
    CHECK(sm.stats.aborts == 1u && sm.stats.bytes_written_total == 3000u);
    CHECK(h.ota.abort_calls == 1u && h.ota.session_active == false);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE && sm.bytes_written == 0u);
    CHECK(log.n == 2u && log.ev[1] == VB_EVENT_OTA_FAILED && log.info[1].status == VB_ERR_IO);
    CHECK(h.ota.boot_slot == 0 && h.ota.pending_confirm == false); /* 引导元数据未动 */
    CHECK(vb_ota_sm_write(&sm, g_chunk, 10u) == VB_ERR_STATE);

    /* 掉电重启后重新 begin/write/finish 全量重试成功（旧槽始终可用） */
    vb_host_ota_simulate_reboot(&h);
    CHECK(h.ota.active_slot == 0 && h.ota.boot_slot == 0);
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(vb_ota_sm_begin(&sm, 10000u) == VB_OK);
    for (i = 0u; i < 10u; i++) {
        CHECK(vb_ota_sm_write(&sm, g_chunk, 1000u) == VB_OK);
    }
    CHECK(vb_ota_sm_finish(&sm) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_ARMED && sm.stats.installed == 1u);
    CHECK(h.ota.boot_slot == 1 && h.ota.pending_confirm == true);
    CHECK(h.ota.reboots == 1u); /* 仅测试显式调用，SM 从未触发重启 */

    /* E3. verify_and_switch 失败：自动 abort、引导目标保持旧槽、可重试成功 */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_AB);
    cfg = make_cfg(&h, &log);
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_ota_sm_begin(&sm, 2000u) == VB_OK);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 2000u) == VB_OK);
    h.ota.verify_rc = VB_ERR_IO;
    CHECK(vb_ota_sm_finish(&sm) == VB_ERR_IO);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(sm.stats.verify_failures == 1u && sm.stats.installed == 0u && sm.stats.aborts == 1u);
    CHECK(h.ota.verify_calls == 1u && h.ota.abort_calls == 1u && h.ota.session_active == false);
    CHECK(h.ota.boot_slot == 0 && h.ota.pending_confirm == false);
    CHECK(log.n == 1u && log.ev[0] == VB_EVENT_OTA_FAILED && log.info[0].status == VB_ERR_IO);
    h.ota.verify_rc = VB_OK;
    CHECK(vb_ota_sm_begin(&sm, 2000u) == VB_OK);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 2000u) == VB_OK);
    CHECK(vb_ota_sm_finish(&sm) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_ARMED);
    CHECK(sm.stats.installed == 1u && sm.confirm_required == true);
    CHECK(h.ota.boot_slot == 1 && h.ota.pending_confirm == true);
    CHECK(log.n == 2u && log.ev[1] == VB_EVENT_OTA_DONE && log.info[1].confirm_required == 1u);

    /* E4. write 失败后 abort 也失败：仍返回 write 错误码并回 IDLE，不计成功 abort */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_AB);
    cfg = make_cfg(&h, &log);
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_ota_sm_begin(&sm, 1000u) == VB_OK);
    h.ota.write_fail_at_bytes = 100u;
    h.ota.abort_rc = VB_ERR_IO;
    CHECK(vb_ota_sm_write(&sm, g_chunk, 1000u) == VB_ERR_IO);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(sm.stats.write_failures == 1u && sm.stats.aborts == 0u);
    CHECK(h.ota.abort_calls == 1u && h.ota.session_active == true);
    CHECK(log.n == 1u && log.info[0].status == VB_ERR_IO);
    h.ota.abort_rc = VB_OK;
    CHECK(vb_host_ota_ops.abort(&h) == VB_OK); /* 清理残留会话（port 侧幂等） */
    h.ota.write_fail_at_bytes = 0u;

    /* E5. finish 成功但后续 get_info 失败：降级 confirm_required=false，仍进入 ARMED */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_AB);
    cfg = make_cfg(&h, &log);
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_ota_sm_begin(&sm, 1000u) == VB_OK);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 1000u) == VB_OK);
    h.ota.get_info_fail_next = 1u;
    CHECK(vb_ota_sm_finish(&sm) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_ARMED);
    CHECK(sm.stats.installed == 1u && sm.confirm_required == false);
    CHECK(h.ota.pending_confirm == true && h.ota.boot_slot == 1);
    CHECK(log.n == 1u && log.ev[0] == VB_EVENT_OTA_DONE && log.info[0].confirm_required == 0u);
    /* 仍可回滚：rollback_supported 沿用 init 时结果 */
    CHECK(vb_ota_sm_rollback(&sm) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(h.ota.pending_confirm == false && h.ota.boot_slot == 0);
    CHECK(log.n == 1u);

    /* ================= F. 手动 abort 与 rollback 边界 ================= */
    reset_ctx(&h, &log, VB_HOST_OTA_MODE_AB);
    cfg = make_cfg(&h, &log);
    CHECK(vb_ota_sm_init(&sm, &cfg) == VB_OK);
    CHECK(vb_ota_sm_abort(&sm) == VB_ERR_STATE); /* IDLE 无升级可放弃 */
    CHECK(h.ota.abort_calls == 0u);
    CHECK(vb_ota_sm_begin(&sm, 1000u) == VB_OK);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 500u) == VB_OK);
    CHECK(vb_ota_sm_rollback(&sm) == VB_ERR_STATE); /* 下载中不可回滚 */
    CHECK(h.ota.rollback_calls == 0u);
    CHECK(vb_ota_sm_confirm(&sm) == VB_ERR_STATE);
    h.ota.abort_rc = VB_ERR_IO;
    CHECK(vb_ota_sm_abort(&sm) == VB_ERR_IO);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_DOWNLOADING);
    CHECK(sm.stats.aborts == 0u && sm.bytes_written == 500u);
    CHECK(h.ota.abort_calls == 1u);
    h.ota.abort_rc = VB_OK;
    CHECK(vb_ota_sm_abort(&sm) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(sm.stats.aborts == 1u && sm.bytes_written == 0u);
    CHECK(h.ota.abort_calls == 2u && h.ota.session_active == false);
    CHECK(log.n == 0u); /* 手动 abort 不发事件 */
    CHECK(vb_ota_sm_abort(&sm) == VB_ERR_STATE);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 10u) == VB_ERR_STATE);
    CHECK(vb_ota_sm_finish(&sm) == VB_ERR_STATE);
    /* 放弃后可重新发起并成功 */
    CHECK(vb_ota_sm_begin(&sm, 1000u) == VB_OK);
    CHECK(vb_ota_sm_write(&sm, g_chunk, 1000u) == VB_OK);
    CHECK(vb_ota_sm_finish(&sm) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_ARMED);
    /* ARMED 手动 rollback（重启前）：boot 回旧槽并清 pending */
    CHECK(vb_ota_sm_rollback(&sm) == VB_OK);
    CHECK(vb_ota_sm_state(&sm) == VB_OTA_SM_IDLE);
    CHECK(h.ota.boot_slot == 0 && h.ota.pending_confirm == false);
    CHECK(sm.stats.rollbacks == 1u && log.n == 1u);
    CHECK(vb_ota_sm_rollback(&sm) == VB_ERR_STATE);

    /* ================= G. 空指针与状态函数 ================= */
    CHECK(vb_ota_sm_state(NULL) == VB_OTA_SM_IDLE);
    CHECK(vb_ota_sm_begin(NULL, 100u) == VB_ERR_INVALID_ARG);
    CHECK(vb_ota_sm_write(NULL, g_chunk, 1u) == VB_ERR_INVALID_ARG);
    CHECK(vb_ota_sm_finish(NULL) == VB_ERR_INVALID_ARG);
    CHECK(vb_ota_sm_confirm(NULL) == VB_ERR_INVALID_ARG);
    CHECK(vb_ota_sm_rollback(NULL) == VB_ERR_INVALID_ARG);
    CHECK(vb_ota_sm_abort(NULL) == VB_ERR_INVALID_ARG);
    {
        vb_ota_sm_t zeroed;

        memset(&zeroed, 0, sizeof(zeroed));
        CHECK(vb_ota_sm_begin(&zeroed, 100u) == VB_ERR_INVALID_ARG);
        CHECK(vb_ota_sm_write(&zeroed, g_chunk, 1u) == VB_ERR_INVALID_ARG);
        CHECK(vb_ota_sm_abort(&zeroed) == VB_ERR_INVALID_ARG);
    }

    printf("PASS: vb_ota_sm (xr/bk ab modes, abort stats %u, verify_fail %u)\n",
           (unsigned)sm.stats.aborts, (unsigned)sm.stats.verify_failures);
    return 0;
}
