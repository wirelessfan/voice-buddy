/* vb_wifi.h — WiFi 扫描/连接/状态抽象（屏蔽 XR872 WLAN 与 BK7258 bk_wifi_* 差异） */
#ifndef VB_WIFI_H
#define VB_WIFI_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vb_wifi_state {
    VB_WIFI_IDLE = 0,
    VB_WIFI_SCANNING,
    VB_WIFI_CONNECTING,
    VB_WIFI_CONNECTED,
    VB_WIFI_DISCONNECTED,
    VB_WIFI_AP_ACTIVE
} vb_wifi_state_t;

typedef struct vb_wifi_cfg {
    const char *ssid;
    const char *pass;
    uint32_t connect_timeout_ms; /* 0 表示使用平台默认 */
    bool auto_reconnect;
} vb_wifi_cfg_t;

/* on_event 在平台事件任务中调用（非 ISR）：
 * VB_EVENT_WIFI_SCAN_DONE / CONNECTED / DISCONNECTED；data 可为 NULL 或状态描述。
 * 平台不得在回调中执行阻塞网络或重量级业务逻辑。 */
typedef struct vb_wifi_ops {
    int (*init)(void *ctx, void (*on_event)(void *ctx, vb_event_t ev, const void *data), void *event_ctx);
    int (*scan)(void *ctx);
    int (*connect)(void *ctx, const vb_wifi_cfg_t *cfg);
    int (*disconnect)(void *ctx);
    vb_wifi_state_t (*get_state)(void *ctx);
} vb_wifi_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_WIFI_H */
