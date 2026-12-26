/* vb_wifi_sm.h — WiFi 连接策略状态机（平台无关；基于 vb_wifi_ops + vb_osal 定时器）
 *
 * 职责（全在公共层，port 不得重复实现）：
 *   - 扫描发起 + 扫描超时；连接超时；
 *   - 断线/失败后的自动重连：指数退避 + 抖动 + 上限；
 *   - 手动 disconnect 后禁止自动重连；
 *   - 平台事件去重/乱序过滤（重复 CONNECTED、孤立 DISCONNECTED、迟到 SCAN_DONE 一律忽略并计数）；
 *   - SoftAP 配网模式切换（AP 与 STA 互斥）。
 *
 * 线程/重入约定：所有公开入口与平台回调必须在同一任务上下文调用（非 ISR）。
 * 平台侧回调（port 调 on_event）只允许把事件转发到该任务，不得在 ISR 直接调用本模块。
 * 定时器使用 osal 周期 tick（VB_WIFI_SM_TICK_MS）+ 截止时间比较，不依赖 one-shot 定时器。
 */
#ifndef VB_WIFI_SM_H
#define VB_WIFI_SM_H

#include "vb_types.h"
#include "vb_wifi.h"
#include "vb_osal.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_WIFI_SM_SSID_MAX 32
#define VB_WIFI_SM_PASS_MAX 64

#define VB_WIFI_SM_DEFAULT_CONNECT_TIMEOUT_MS 15000u
#define VB_WIFI_SM_DEFAULT_SCAN_TIMEOUT_MS 10000u
#define VB_WIFI_SM_DEFAULT_BACKOFF_MIN_MS 1000u
#define VB_WIFI_SM_DEFAULT_BACKOFF_MAX_MS 60000u
#define VB_WIFI_SM_DEFAULT_JITTER_PCT 20u /* 建议值；cfg 填 0 = 关闭抖动 */
#define VB_WIFI_SM_TICK_MS 100u

typedef enum vb_wifi_sm_state {
    VB_WIFI_SM_IDLE = 0,     /* 空闲：可 scan / connect / start_ap */
    VB_WIFI_SM_SCANNING,     /* 扫描中，等 VB_EVENT_WIFI_SCAN_DONE 或超时 */
    VB_WIFI_SM_CONNECTING,   /* 已请求连接，等 VB_EVENT_WIFI_CONNECTED（L3 就绪）或失败/超时 */
    VB_WIFI_SM_ONLINE,       /* 已连接且 L3 就绪 */
    VB_WIFI_SM_BACKOFF,      /* 断线后等待退避到期，再自动重连 */
    VB_WIFI_SM_AP            /* SoftAP 模式（配网） */
} vb_wifi_sm_state_t;

typedef struct vb_wifi_sm_stats {
    uint32_t connect_calls;     /* 调 ops->connect 次数（含首次与重试） */
    uint32_t connected_events;  /* 进入 ONLINE 次数 */
    uint32_t connect_timeouts;  /* 连接超时次数 */
    uint32_t backoff_starts;    /* 进入 BACKOFF 次数 */
    uint32_t retries;           /* 退避到期发起的重连次数 */
    uint32_t scan_requests;     /* 成功发起的扫描次数 */
    uint32_t scan_done_events;  /* 正常处理的 SCAN_DONE 次数 */
    uint32_t scan_timeouts;     /* 扫描超时次数 */
    uint32_t events_ignored;    /* 当前状态下不接受而被忽略的平台事件数 */
} vb_wifi_sm_stats_t;

typedef struct vb_wifi_sm_cfg {
    const vb_wifi_ops_t *ops;
    void *ops_ctx;
    const vb_osal_ops_t *osal;
    void *osal_ctx;

    /* 归一化事件上报给上层：VB_EVENT_WIFI_SCAN_DONE / CONNECTED / DISCONNECTED。
     * info 仅在回调期间有效；可为 NULL（回调不关心原因/计数时）。 */
    void (*on_event)(void *cb_ctx, vb_event_t ev, const vb_wifi_event_info_t *info);
    void *cb_ctx;

    uint32_t connect_timeout_ms; /* 0 -> VB_WIFI_SM_DEFAULT_CONNECT_TIMEOUT_MS */
    uint32_t scan_timeout_ms;    /* 0 -> VB_WIFI_SM_DEFAULT_SCAN_TIMEOUT_MS */
    uint32_t backoff_min_ms;     /* 0 -> VB_WIFI_SM_DEFAULT_BACKOFF_MIN_MS */
    uint32_t backoff_max_ms;     /* 0 -> VB_WIFI_SM_DEFAULT_BACKOFF_MAX_MS */
    uint8_t backoff_jitter_pct;  /* 0..50；0 = 无抖动（确定性，测试用） */
    uint32_t rng_seed;           /* 0 -> 内置固定种子；测试可注入 */
} vb_wifi_sm_cfg_t;

typedef struct vb_wifi_sm {
    const vb_wifi_ops_t *ops;
    void *ops_ctx;
    const vb_osal_ops_t *osal;
    void *osal_ctx;
    void (*on_event)(void *cb_ctx, vb_event_t ev, const vb_wifi_event_info_t *info);
    void *cb_ctx;

    vb_wifi_sm_state_t state;

    /* 内部定时调度：osal 周期 tick + 截止时间（purpose 见 .c） */
    int timer_id;
    bool timer_running;
    uint8_t timer_purpose;
    uint32_t deadline_ms;

    uint32_t connect_timeout_ms;
    uint32_t scan_timeout_ms;
    uint32_t backoff_min_ms;
    uint32_t backoff_max_ms;
    uint8_t backoff_jitter_pct;
    uint32_t backoff_cur_ms; /* 当前退避基数，成功后回落 min，失败翻倍至 max */

    char ssid[VB_WIFI_SM_SSID_MAX + 1];
    char pass[VB_WIFI_SM_PASS_MAX + 1];
    bool have_target;      /* 存在有效目标凭据 */
    bool auto_reconnect;   /* 本次连接是否允许自动重连 */
    bool user_disconnect;  /* 手动 disconnect 后置位，connect 清除 */

    uint32_t rng_state;
    vb_wifi_sm_stats_t stats;
} vb_wifi_sm_t;

/* 初始化（每个 sm 只调用一次；内部创建 osal 定时器并调用 ops->init 注册平台回调）。
 * 校验：ops/osal 必需函数不得为 NULL；jitter 不得超过 50。 */
int vb_wifi_sm_init(vb_wifi_sm_t *sm, const vb_wifi_sm_cfg_t *cfg);

/* 发起扫描：仅 IDLE 允许（其他状态返回 VB_ERR_BUSY）；ops->scan 不可用返回 VB_ERR_NOT_SUPPORTED。
 * 结果经 VB_EVENT_WIFI_SCAN_DONE 通知后，用 vb_wifi_sm_get_scan_result 读取。 */
int vb_wifi_sm_scan(vb_wifi_sm_t *sm);
int vb_wifi_sm_get_scan_result(vb_wifi_sm_t *sm, vb_wifi_scan_ap_t *out, uint8_t cap, uint8_t *out_count);

/* 配置并连接目标 AP：
 *   - IDLE / BACKOFF：直接发起（重置退避）；
 *   - ONLINE：凭据与 auto_reconnect 相同则幂等返回 VB_OK；不同则先断开旧连接再连新目标；
 *   - SCANNING / CONNECTING / AP：返回 VB_ERR_BUSY。
 * 返回 VB_OK 表示连接流程已启动（或已在目标上），最终结果由事件给出。 */
int vb_wifi_sm_connect(vb_wifi_sm_t *sm, const char *ssid, const char *pass, bool auto_reconnect);

/* 手动断开：取消进行中的尝试/退避/在线连接，进入 IDLE，并禁止自动重连（直到下次 connect）。
 * 仅 ONLINE 时向上层补发一条 DISCONNECTED（reason = USER_DISCONNECT）；AP 模式下返回 VB_ERR_STATE。 */
int vb_wifi_sm_disconnect(vb_wifi_sm_t *sm);

/* SoftAP（配网）：仅 IDLE 允许启动；AP 模式下 stop_ap 成功才回到 IDLE。 */
int vb_wifi_sm_start_ap(vb_wifi_sm_t *sm, const vb_wifi_ap_cfg_t *cfg);
int vb_wifi_sm_stop_ap(vb_wifi_sm_t *sm);

vb_wifi_sm_state_t vb_wifi_sm_state(const vb_wifi_sm_t *sm);

#ifdef __cplusplus
}
#endif

#endif /* VB_WIFI_SM_H */
