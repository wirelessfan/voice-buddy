/* vb_wifi.h — WiFi 扫描/连接/断开/SoftAP 能力抽象（屏蔽 XR872 WLAN 与 BK7258 bk_wifi_* 差异）
 *
 * v0.3.0 修订（依据 docs/wifi_port_mapping.md 对两颗芯片实际 API 的核对）：
 *   - 新增 get_scan_result / start_ap / stop_ap（此前有 AP_ACTIVE 状态却无入口，扫描也拿不到结果）
 *   - 新增 vb_wifi_scan_ap_t / vb_wifi_security_t / vb_wifi_reason_t / vb_wifi_event_info_t
 *   - 明确：CONNECTED 指 L3 就绪（已获 IP）；重连与超时属 vb_wifi_sm，port 必须关闭驱动内建重连
 *
 * 语义边界（port 只做「能力翻译」，不做策略）：
 *   - 本 ops 的每个函数只映射到芯片原语；退避、重试、超时、事件去重、手动断开保护都在 vb_wifi_sm。
 *   - 事件回调上下文由 port 注明（任务上下文，非 ISR）；回调内只做投递，不得阻塞或分配。
 *   - 所有字符串参数在调用返回后不再要求调用方保持有效（port 需自行拷贝）。
 */
#ifndef VB_WIFI_H
#define VB_WIFI_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_WIFI_SSID_MAX 32 /* 不含结尾 NUL */
#define VB_WIFI_PASS_MAX 64 /* 不含结尾 NUL */

typedef enum vb_wifi_state {
    VB_WIFI_IDLE = 0,
    VB_WIFI_SCANNING,
    VB_WIFI_CONNECTING,
    VB_WIFI_CONNECTED, /* L3 就绪：已获得可用 IP（不仅仅是 L2 关联） */
    VB_WIFI_DISCONNECTED,
    VB_WIFI_AP_ACTIVE
} vb_wifi_state_t;

typedef enum vb_wifi_security {
    VB_WIFI_SEC_OPEN = 0,
    VB_WIFI_SEC_WEP,
    VB_WIFI_SEC_WPA_PSK,
    VB_WIFI_SEC_WPA2_PSK,
    VB_WIFI_SEC_WPA_WPA2_MIXED,
    VB_WIFI_SEC_WPA3_SAE,
    VB_WIFI_SEC_OTHER
} vb_wifi_security_t;

/* 断线/失败原因（port 必须把平台原因码翻译到本枚举，不得泄漏平台私有值） */
typedef enum vb_wifi_reason {
    VB_WIFI_REASON_NONE = 0,
    VB_WIFI_REASON_AUTH_FAIL,       /* 密码/认证/四次握手失败 */
    VB_WIFI_REASON_NO_AP_FOUND,     /* 找不到目标 AP */
    VB_WIFI_REASON_TIMEOUT,         /* 由 vb_wifi_sm 超时判定 */
    VB_WIFI_REASON_CONNECTION_LOST, /* 在线后被断开/链路丢失 */
    VB_WIFI_REASON_USER_DISCONNECT, /* 由 vb_wifi_sm 本地生成 */
    VB_WIFI_REASON_OTHER
} vb_wifi_reason_t;

/* 事件 data 统一指向该结构；仅在回调期间有效，调用方需拷贝。
 * 允许 data == NULL（等价于 reason = NONE、scan_count = 0）。 */
typedef struct vb_wifi_event_info {
    vb_wifi_reason_t reason;
    uint8_t scan_count; /* SCAN_DONE 时扫描到的 AP 总数（截断到 255） */
    uint8_t reserved[3];
} vb_wifi_event_info_t;

/* 扫描结果项：由 get_scan_result 写入调用方数组，port 不分配内存。ssid 保证 NUL 结尾。 */
typedef struct vb_wifi_scan_ap {
    char ssid[VB_WIFI_SSID_MAX + 1];
    uint8_t bssid[6];
    uint8_t channel;
    int8_t rssi; /* dBm，<= 0 */
    vb_wifi_security_t security;
} vb_wifi_scan_ap_t;

/* STA 连接参数。connect_timeout_ms 与 auto_reconnect 由 vb_wifi_sm 消费，port 忽略。 */
typedef struct vb_wifi_cfg {
    const char *ssid;
    const char *pass; /* 空字符串 / NULL = 开放网络 */
    uint32_t connect_timeout_ms;
    bool auto_reconnect;
} vb_wifi_cfg_t;

/* SoftAP（配网/本地直连）参数：pass 为空 = 开放；channel = 0 用平台默认 */
typedef struct vb_wifi_ap_cfg {
    const char *ssid;
    const char *pass;
    uint8_t channel;
} vb_wifi_ap_cfg_t;

/* on_event 在平台任务上下文中调用（非 ISR），data 为 vb_wifi_event_info_t* 或 NULL。
 * 事件约定：
 *   - VB_EVENT_WIFI_SCAN_DONE：每次 scan 完成时上报一次；失败时 info->reason != NONE。
 *   - VB_EVENT_WIFI_CONNECTED：仅当已获得可用 IP（L3 就绪）时上报；L2 关联不算。
 *   - VB_EVENT_WIFI_DISCONNECTED：连接失败或在线后断开；info->reason 给出原因。
 * 平台不得在回调中执行阻塞网络或重量级业务逻辑。 */
typedef struct vb_wifi_ops {
    /* 幂等：重复调用返回 VB_OK，不得重复注册回调。 */
    int (*init)(void *ctx, void (*on_event)(void *ctx, vb_event_t ev, const void *data), void *event_ctx);

    /* 发起扫描；进行中重复调用返回 VB_ERR_BUSY。完成时上报 SCAN_DONE。 */
    int (*scan)(void *ctx);

    /* 取最近一次完成的扫描结果，写入 out[0..cap-1]，*out_count = 实际写入条数（<= cap）。
     * 允许为 NULL（返回 VB_ERR_NOT_SUPPORTED）。
     * out == NULL 或 cap == 0 时只查询总数并写入 *out_count，不写 out。
     * 无可用扫描结果返回 VB_ERR_STATE；port 不分配、不持有跨调用内存。 */
    int (*get_scan_result)(void *ctx, vb_wifi_scan_ap_t *out, uint8_t cap, uint8_t *out_count);

    /* 配置并连接目标 AP。取消进行中的尝试/切换目标由 port 处理；port 不启动内建自动重连。
     * 完成时上报 CONNECTED 或 DISCONNECTED。 */
    int (*connect)(void *ctx, const vb_wifi_cfg_t *cfg);

    /* 主动断开 / 取消进行中的连接；幂等。 */
    int (*disconnect)(void *ctx);

    /* 启动/停止 SoftAP（配网）；允许为 NULL（返回 VB_ERR_NOT_SUPPORTED）。
     * 调用前 STA 必须空闲（由 vb_wifi_sm 保证）。 */
    int (*start_ap)(void *ctx, const vb_wifi_ap_cfg_t *cfg);
    int (*stop_ap)(void *ctx);

    /* 归一化平台状态；VB_WIFI_CONNECTED 仅代表 L3 就绪。可选（可为 NULL）。 */
    vb_wifi_state_t (*get_state)(void *ctx);
} vb_wifi_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_WIFI_H */
