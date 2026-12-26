/* vb_aec.h — AEC / NS / VAD / KWS 控制与事件抽象（算法实现不进入 sdk/） */
#ifndef VB_AEC_H
#define VB_AEC_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vb_aec_param {
    VB_AEC_PARAM_ENABLE = 0, /* value: 0/1 */
    VB_AEC_PARAM_EC_DEPTH,   /* 回声消除深度，平台自定义档位 0..10 */
    VB_AEC_PARAM_NS_LEVEL,   /* 降噪等级，平台自定义档位 0..10 */
    VB_AEC_PARAM_REF_DELAY   /* 播放参考与拾音对齐延迟（采样点） */
} vb_aec_param_t;

/* on_event 在平台事件任务中调用：
 * VB_EVENT_AEC_VAD (uint8_t)、VB_EVENT_AEC_KWS (const char*)、VB_EVENT_AEC_BARGE_IN。
 * 平台库（如 BK7258 预编译 libaec.a）只在本 ops 内适配，公共层不假设算法源码可修改。 */
typedef struct vb_aec_ops {
    int (*init)(void *ctx, uint16_t sample_rate, uint16_t frame_samples,
                void (*on_event)(void *ctx, vb_event_t ev, const void *data), void *event_ctx);
    int (*process)(void *ctx, const vb_audio_frame_t *mic,
                   const vb_audio_frame_t *ref, vb_audio_frame_t *out);
    int (*set_param)(void *ctx, vb_aec_param_t param, int value);
    void (*deinit)(void *ctx);
} vb_aec_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_AEC_H */
