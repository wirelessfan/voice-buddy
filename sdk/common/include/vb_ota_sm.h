/* vb_ota_sm.h — OTA 升级流程状态机（平台无关；基于 vb_ota_ops + vb_osal）
 *
 * 职责（全在公共层，port 不得重复实现）：
 *   - 维护下载进度：bytes_written <= expected_size；收满后由显式 finish() 进入校验；
 *   - begin / write / verify_and_switch 失败时自动 abort() 并回 IDLE，上报 FAILED；
 *   - 启动时经 get_info() 恢复 PENDING_CONFIRM，并启动确认超时；
 *   - 确认超时：支持回滚的平台自动 rollback() 并上报 FAILED(VB_ERR_TIMEOUT)；
 *   - 平台差异（XR872 无确认/无回滚）只通过 get_info().rollback_supported 与
 *     verify_and_switch 后的 get_info().state 体现，SM 不出现平台分支。
 *
 * 状态流转（正常路径）：
 *   IDLE --begin(size)--> DOWNLOADING --write()*--> (bytes == size)
 *        --finish()--> VERIFYING --verify_and_switch OK--> ARMED（已布防，等待重启）
 *   重启后：
 *     - 支持试运行确认的平台（BK7258 A/B）：init 读到 PENDING_CONFIRM
 *         → confirm() → IDLE；或确认超时 → rollback() → IDLE + FAILED(TIMEOUT)
 *     - 无待确认机制的平台（XR872）：init 读到 IDLE（新镜像已永久）
 *
 * 失败路径（均上报 VB_EVENT_OTA_FAILED 并回到 IDLE）：
 *   begin 同步失败 / write 同步失败（先 abort）/ verify_and_switch 失败（先 abort）/
 *   confirm 超时且自动回滚成功（status = VB_ERR_TIMEOUT）。
 *   finish 时字节未收满返回 VB_ERR_STATE，不调用 ops、不改变状态。
 *
 * 事件（on_event 在调用方任务上下文执行，非 ISR；data 仅在回调期间有效）：
 *   VB_EVENT_OTA_DONE   data = const vb_ota_event_info_t*（confirm_required 告知重启后是否待确认）
 *   VB_EVENT_OTA_FAILED data = const vb_ota_event_info_t*（status 为负值 VB_ERR_*）
 *   手动 rollback()/abort()、confirm() 成功不发事件（由调用方返回值感知）。
 *
 * 线程/重入约定：所有公开入口、ops 回调与定时器回调必须在同一任务上下文调用（非 ISR）。
 * 定时器使用 osal 周期 tick（VB_OTA_SM_TICK_MS）+ 截止时间比较，仅在 PENDING_CONFIRM 期间运行。
 */
#ifndef VB_OTA_SM_H
#define VB_OTA_SM_H

#include "vb_types.h"
#include "vb_ota.h"
#include "vb_osal.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_OTA_SM_DEFAULT_CONFIRM_TIMEOUT_MS 60000u
#define VB_OTA_SM_TICK_MS 100u

typedef enum vb_ota_sm_state {
    VB_OTA_SM_IDLE = 0,
    VB_OTA_SM_DOWNLOADING,      /* begin 成功，正在 write */
    VB_OTA_SM_VERIFYING,        /* 调用 verify_and_switch 期间（同步，仅重入时可见） */
    VB_OTA_SM_ARMED,            /* 新镜像已校验并布防，等待应用/平台重启 */
    VB_OTA_SM_PENDING_CONFIRM   /* 试运行中，等待 confirm；超时将自动回滚 */
} vb_ota_sm_state_t;

typedef struct vb_ota_sm_stats {
    uint32_t begin_calls;          /* 发起 begin 次数 */
    uint32_t begin_failures;       /* begin 返回错误次数 */
    uint32_t write_calls;          /* 调 ops->write 次数（不含参数/越界拒绝） */
    uint32_t write_failures;       /* write 返回错误次数 */
    uint32_t bytes_written_total;  /* 累计成功写入字节数（跨多次升级单调累加） */
    uint32_t finish_calls;         /* 调 verify_and_switch 次数 */
    uint32_t verify_failures;      /* verify_and_switch 失败次数 */
    uint32_t installed;            /* verify_and_switch 成功次数（进入 ARMED） */
    uint32_t confirmed;            /* confirm 成功次数 */
    uint32_t confirm_failures;     /* confirm 返回错误次数 */
    uint32_t confirm_timeouts;     /* PENDING_CONFIRM 超时次数 */
    uint32_t rollbacks;            /* 成功回滚次数（超时自动 + 手动） */
    uint32_t rollback_failures;    /* 回滚返回错误次数 */
    uint32_t aborts;               /* 成功 abort 次数（手动 + 失败自动） */
} vb_ota_sm_stats_t;

typedef struct vb_ota_sm_cfg {
    const vb_ota_ops_t *ops;
    void *ops_ctx;
    const vb_osal_ops_t *osal;
    void *osal_ctx;

    void (*on_event)(void *cb_ctx, vb_event_t ev, const vb_ota_event_info_t *info);
    void *cb_ctx;

    uint32_t confirm_timeout_ms; /* 0 -> VB_OTA_SM_DEFAULT_CONFIRM_TIMEOUT_MS；仅 PENDING_CONFIRM 计时 */
} vb_ota_sm_cfg_t;

typedef struct vb_ota_sm {
    const vb_ota_ops_t *ops;
    void *ops_ctx;
    const vb_osal_ops_t *osal;
    void *osal_ctx;
    void (*on_event)(void *cb_ctx, vb_event_t ev, const vb_ota_event_info_t *info);
    void *cb_ctx;

    vb_ota_sm_state_t state;
    uint32_t expected_size;
    uint32_t bytes_written;
    bool confirm_required;    /* 最近一次 verify_and_switch 后是否需要（或当前正等待）confirm */
    bool rollback_supported;  /* info.rollback_supported && ops->rollback != NULL */
    vb_ota_info_t info;       /* 最近一次 get_info 快照（诊断用；confirm 后 state 同步为 IDLE） */

    int timer_id;
    bool timer_running;
    uint32_t confirm_deadline_ms;
    uint32_t confirm_timeout_ms;
    vb_ota_sm_stats_t stats;
} vb_ota_sm_t;

/* 初始化：校验 ops 必需函数（begin/write/verify_and_switch/confirm/abort/get_info）与 osal 定时器函数；
 * 调用 ops->get_info 读启动状态：
 *   - IDLE → 进入 VB_OTA_SM_IDLE；
 *   - PENDING_CONFIRM → 进入 VB_OTA_SM_PENDING_CONFIRM 并启动确认超时；
 * 失败返回对应错误码（get_info 失败原样返回），sm 被清零且 timer_id = -1。 */
int vb_ota_sm_init(vb_ota_sm_t *sm, const vb_ota_sm_cfg_t *cfg);

/* 开始升级：仅 IDLE 允许（DOWNLOADING/VERIFYING 返回 VB_ERR_BUSY，ARMED/PENDING_CONFIRM 返回 VB_ERR_STATE）。
 * image_size == 0 返回 VB_ERR_INVALID_ARG。
 * ops->begin 失败：回 IDLE、上报 FAILED(rc)、返回 rc。 */
int vb_ota_sm_begin(vb_ota_sm_t *sm, uint32_t image_size);

/* 追加一块数据：仅 DOWNLOADING 允许。
 * chunk == NULL / len == 0 / len > 剩余字节 返回 VB_ERR_INVALID_ARG（不调用 ops、状态不变）。
 * ops->write 失败：自动 abort（尽力）、回 IDLE、上报 FAILED(rc)、返回 rc；可重新 begin 重试。 */
int vb_ota_sm_write(vb_ota_sm_t *sm, const uint8_t *chunk, uint16_t len);

/* 收尾校验并布防切换：仅 DOWNLOADING 且 bytes_written == expected_size 允许，否则返回 VB_ERR_STATE。
 * ops->verify_and_switch 失败：自动 abort（尽力）、回 IDLE、上报 FAILED(rc)、返回 rc。
 * 成功：进入 ARMED，再调 get_info 判定 confirm_required（= info.state == PENDING_CONFIRM）并上报 DONE；
 * get_info 若失败按 confirm_required = false 处理（记日志，不使升级失败）。 */
int vb_ota_sm_finish(vb_ota_sm_t *sm);

/* 确认当前试运行镜像：仅 PENDING_CONFIRM 允许（其他状态返回 VB_ERR_STATE）。
 * ops->confirm 失败：保持 PENDING_CONFIRM（超时计时不解除）、返回 rc，不上报事件；
 * 成功：解除计时、回 IDLE、返回 VB_OK（不重复上报 DONE）。 */
int vb_ota_sm_confirm(vb_ota_sm_t *sm);

/* 手动回滚：仅 ARMED / PENDING_CONFIRM 允许；rollback_supported 为 false 返回 VB_ERR_NOT_SUPPORTED。
 * 成功解除计时并回 IDLE（不发事件）；失败保持原状态并返回 rc。 */
int vb_ota_sm_rollback(vb_ota_sm_t *sm);

/* 手动放弃进行中的下载：仅 DOWNLOADING 允许（其他状态返回 VB_ERR_STATE）。
 * 成功回 IDLE（不发事件）；ops->abort 失败返回 rc 且保持 DOWNLOADING。 */
int vb_ota_sm_abort(vb_ota_sm_t *sm);

vb_ota_sm_state_t vb_ota_sm_state(const vb_ota_sm_t *sm);

#ifdef __cplusplus
}
#endif

#endif /* VB_OTA_SM_H */
