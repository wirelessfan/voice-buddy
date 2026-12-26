/* vb_pm_sm.h — 低功耗睡眠决策状态机（平台无关；基于 vb_pm_ops）
 *
 * 职责（全在公共层，port 不得重复实现）：
 *   - 睡眠参数与能力校验（mode_caps / wake_caps[mode]）；
 *   - 休眠锁：业务忙（OTA/播放/录音/云端会话等）时拒绝睡眠并计数；
 *   - 通过 ops->enter 发起一次睡眠；原地唤醒后归一唤醒源、上报 VB_EVENT_PM_WAKE；
 *   - 深睡冷启动：init 读取 get_info().boot_wake 并暴露给上层（不补发事件）；
 *   - 统计请求、锁阻塞、进入失败、原地唤醒、未知源、深睡进入与冷启动唤醒次数。
 *
 * 不在本模块：何时可睡的业务判断（调用方用休眠锁与自身状态决定）、驱动级挂起/恢复
 *   （port 内注册平台 PM 回调）、Wi-Fi DTIM/TWT、低电/充电门限。
 *
 * 状态：RUN（可 sleep/lock）→ SLEEPING（在 ops->enter 内，或 host 模拟深睡已接受等待复位）
 *       → RUN（原地唤醒或 enter 失败）。
 * 事件：仅 VB_EVENT_PM_WAKE；data = const uint32_t*（VB_PM_WAKE_* 位图，仅回调期间有效）。
 *   init 读到 boot_wake 时不上报事件，调用方用 vb_pm_sm_boot_wake() 读取。
 * 线程/重入：所有公开入口与回调必须在同一任务上下文调用（非 ISR）。
 *   返回错误码不产生事件；事件与返回值不重复（sleep 同步返回 rc，同时成功原地唤醒时发事件）。
 */
#ifndef VB_PM_SM_H
#define VB_PM_SM_H

#include "vb_types.h"
#include "vb_pm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vb_pm_sm_state {
    VB_PM_SM_RUN = 0,  /* 运行：可发起 sleep / lock / unlock */
    VB_PM_SM_SLEEPING  /* 睡眠中：ops->enter 内或深睡已接受等待复位；lock/unlock/sleep 均返回 VB_ERR_BUSY */
} vb_pm_sm_state_t;

typedef struct vb_pm_sm_stats {
    uint32_t sleep_requests;   /* 通过校验并实际调用 ops->enter 的次数（含深睡） */
    uint32_t blocked_by_lock;  /* 因 lock_mask 非 0 返回 VB_ERR_BUSY 的次数 */
    uint32_t enter_failures;   /* ops->enter 返回错误次数 */
    uint32_t wake_events;      /* 原地唤醒并上报 VB_EVENT_PM_WAKE 的次数（on_event==NULL 时也计数） */
    uint32_t wake_unknown;     /* 原地唤醒但平台 bit 不可辨识/out_wake==0，归一为 UNKNOWN 的次数 */
    uint32_t deep_entries;     /* DEEP_SLEEP 被平台接受进入（返回 VB_OK 且 out_wake==0）的次数 */
    uint32_t boot_wakes;       /* init 读到 boot_wake != 0 的次数（深睡冷启动） */
} vb_pm_sm_stats_t;

typedef struct vb_pm_sm_cfg {
    const vb_pm_ops_t *ops;
    void *ops_ctx;

    /* 仅发 VB_EVENT_PM_WAKE；可为 NULL。回调在调用 vb_pm_sm_sleep 的任务上下文执行。 */
    void (*on_event)(void *cb_ctx, vb_event_t ev, const void *data);
    void *cb_ctx;
} vb_pm_sm_cfg_t;

typedef struct vb_pm_sm {
    const vb_pm_ops_t *ops;
    void *ops_ctx;
    void (*on_event)(void *cb_ctx, vb_event_t ev, const void *data);
    void *cb_ctx;

    vb_pm_sm_state_t state;
    vb_pm_info_t info;       /* init 时缓存的平台能力（boot_wake 已归一） */
    uint32_t boot_wake;      /* 本次启动的深睡唤醒源（0=非深睡启动/无法判定） */
    uint32_t last_wake;      /* 最近一次原地唤醒源位图（归一后） */
    uint32_t lock_mask;      /* 休眠锁位图（调用方定义 bit 含义，非 0 时禁止睡眠） */
    vb_pm_sm_stats_t stats;
} vb_pm_sm_t;

/* 初始化：校验 cfg 与必需 ops（get_info/enter），调用 get_info 缓存能力与 boot_wake。
 * boot_wake != 0 时 stats.boot_wakes++，不上报事件。
 * get_info 失败：原样返回错误码，sm 清零（ops=NULL，state=RUN，lock_mask=0）。 */
int vb_pm_sm_init(vb_pm_sm_t *sm, const vb_pm_sm_cfg_t *cfg);

/* 发起一次睡眠（参数校验顺序）：
 *   1) sm/ops 空、mode 非 LIGHT/STANDBY/DEEP、wake_mask==0 或含 VB_PM_WAKE_UNKNOWN/未定义位、
 *      含 RTC 但 timeout_ms==0、不含 RTC 但 timeout_ms!=0 → VB_ERR_INVALID_ARG
 *      （不调 ops，out_wake 置 0；timeout_ms 只允许随 VB_PM_WAKE_RTC 出现）；
 *   2) state != RUN → VB_ERR_BUSY（不调 ops、不计锁阻塞）；lock_mask != 0 → VB_ERR_BUSY
 *      （stats.blocked_by_lock +1，不调 ops）；
 *   3) mode 不在 mode_caps 或 wake_mask 超出 wake_caps[mode] → VB_ERR_NOT_SUPPORTED（不调 ops）；
 *   4) 调 ops->enter：
 *      - 失败：state=RUN，enter_failures++，out_wake=0，无事件，返回该错误码；
 *      - DEEP 且返回 VB_OK 且内部 out_wake==0：深睡已接受等待复位，deep_entries++，
 *        state 保持 SLEEPING，out_wake=0，无事件，返回 VB_OK；
 *      - 其余 VB_OK：归一唤醒源（未知/0 → VB_PM_WAKE_UNKNOWN 并计 wake_unknown），
 *        state=RUN，last_wake 更新，wake_events++，写 out_wake（若非空），
 *        上报 VB_EVENT_PM_WAKE；返回 VB_OK。
 * 注意：真机 DEEP_SLEEP 成功进入后不返回；返回 VB_OK 且 out_wake==0 仅用于 host/仿真。 */
int vb_pm_sm_sleep(vb_pm_sm_t *sm, vb_pm_mode_t mode, uint32_t wake_mask, uint32_t timeout_ms,
                   uint32_t *out_wake);

/* 休眠锁（位含义由调用方定义，可多次 lock 合并不同 bit）：
 *   sm/ops 空或 lock_bits==0 → VB_ERR_INVALID_ARG；state != RUN → VB_ERR_BUSY（锁不变）；
 *   lock 置位 lock_bits；unlock 清 lock_bits 中对已置位的 bit（对未置位 bit 幂等），返回 VB_OK。 */
int vb_pm_sm_lock(vb_pm_sm_t *sm, uint32_t lock_bits);
int vb_pm_sm_unlock(vb_pm_sm_t *sm, uint32_t lock_bits);

vb_pm_sm_state_t vb_pm_sm_state(const vb_pm_sm_t *sm); /* NULL → VB_PM_SM_RUN */
uint32_t vb_pm_sm_boot_wake(const vb_pm_sm_t *sm);     /* NULL → 0；归一后的启动唤醒源 */
uint32_t vb_pm_sm_last_wake(const vb_pm_sm_t *sm);     /* NULL → 0；最近一次原地唤醒源 */

#ifdef __cplusplus
}
#endif

#endif /* VB_PM_SM_H */
