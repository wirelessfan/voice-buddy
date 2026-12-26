/* vb_cloud.h — VPS 网关会话契约（平台无关服务层；HTTP/MQTT/WebSocket 传输可由 port 注入） */
#ifndef VB_CLOUD_H
#define VB_CLOUD_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vb_cloud_cfg {
    const char *gateway_url; /* VPS 网关地址，不含密钥；鉴权由构建参数/安全存储注入 */
    const char *device_id;
    uint32_t ping_interval_ms;
} vb_cloud_cfg_t;

/* 与网关的上下行消息均为 UTF-8 JSON 文本；长期记忆与模型后端（百炼/豆包/WorkBuddy）
 * 由 VPS 网关统一管理，端侧不感知模型切换。on_message 在平台网络任务中调用，不阻塞。 */
typedef struct vb_cloud_ops {
    int (*connect)(void *ctx, const vb_cloud_cfg_t *cfg,
                   void (*on_message)(void *ctx, vb_event_t ev, const void *data),
                   void *event_ctx);
    int (*send)(void *ctx, const char *json, uint16_t len);
    int (*ping)(void *ctx);
    void (*disconnect)(void *ctx);
} vb_cloud_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_CLOUD_H */
