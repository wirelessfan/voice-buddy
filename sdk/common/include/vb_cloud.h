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
#define VB_CLOUD_PROFILE_LOW_COST 0u
#define VB_CLOUD_PROFILE_STANDARD 1u

typedef struct vb_cloud_audio_meta {
    uint32_t sample_rate;
    uint32_t sample_count;
    uint32_t duration_ms;
    uint32_t payload_bytes;
    uint32_t seq;
    const char *session_id;
    const char *device_id;
    uint8_t channels;
    uint8_t profile; /* 0=low_cost, 1=standard */
} vb_cloud_audio_meta_t;

typedef int (*vb_cloud_audio_read_cb)(void *source_ctx, uint32_t offset,
                                      uint8_t *dst, uint16_t capacity,
                                      uint16_t *out_len);
typedef void (*vb_cloud_audio_done_cb)(void *event_ctx, int status,
                                       const char *json, uint16_t json_len);

/*
 * Audio upload is one asynchronous HTTP request with a known Content-Length;
 * this is NOT HTTP chunked transfer encoding. The transport calls read() in
 * increasing offsets from its network task. Each read returns VB_OK and bytes
 * until meta.payload_bytes have been delivered; it may be called again for
 * the same offset after a transport retry. The transport copies metadata before
 * returning. source_ctx and its backing bytes stay owned by the caller and
 * must remain valid until done_cb is called.
 * A failed request may be retried by starting a new upload; offsets restart at
 * zero. read() must not block. If upload_audio returns non-VB_OK, no completion
 * callback is issued; after VB_OK, done_cb is issued exactly once (possibly
 * synchronously) on success, failure, or accepted cancellation. Its JSON is
 * borrowed only for the callback. Callbacks must enqueue work and must not run
 * capture, model, or other long operations inline.
 */
typedef struct vb_cloud_audio_source {
    vb_cloud_audio_read_cb read;
    void *ctx;
} vb_cloud_audio_source_t;

/* done_cb status values used by the shared HTTP cloud client:
 *   VB_OK                       complete 200 voice_result in json
 *   VB_ERR_CANCELED             cancel_audio accepted; json is NULL
 *   VB_ERR_CLOUD_HTTP(status)   the gateway answered with a non-200 HTTP
 *                               status (json still holds its error body)
 *   other negative vb_status_t  transport/format failure (no reply) */
#define VB_ERR_CLOUD_HTTP(status) (VB_ERR_CLOUD_BASE - (int)(status))

typedef struct vb_cloud_ops {
    int (*connect)(void *ctx, const vb_cloud_cfg_t *cfg,
                   void (*on_message)(void *ctx, vb_event_t ev, const void *data),
                   void *event_ctx);
    int (*send)(void *ctx, const char *json, uint16_t len);
    int (*ping)(void *ctx);
    void (*disconnect)(void *ctx);
    int (*upload_audio)(void *ctx, const vb_cloud_audio_meta_t *meta,
                        const vb_cloud_audio_source_t *source,
                        vb_cloud_audio_done_cb done_cb, void *event_ctx);
    /* Request cancellation; completion callback still fires exactly once. */
    int (*cancel_audio)(void *ctx);
} vb_cloud_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_CLOUD_H */
