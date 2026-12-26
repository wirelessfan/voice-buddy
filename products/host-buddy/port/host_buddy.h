/* host_buddy.h — host/CI 参考平台（M1）：mock OSAL / 音频 / AEC 的上下文与内部接口
 *
 * 只被 products/host-buddy 内部使用，不进入 sdk/；mock 只实现 sdk/common 的 ops 契约。
 * 线程模型：单线程、虚拟时钟；任务/mutex/sem/queue 在 M1 返回 VB_ERR_NOT_SUPPORTED，
 * 由 tests 通过定时器回调与显式推进时钟驱动（见 vb_host_osal_advance）。 */
#ifndef HOST_BUDDY_H
#define HOST_BUDDY_H

#include "vb_platform.h"
#include "vb_ringbuf.h"
#include "host_defaults.h"

#define VB_HOST_MAX_TIMERS 8

typedef struct vb_host_timer {
    bool used;
    bool running;
    uint32_t period_ms;
    uint32_t next_due_ms;
    void (*cb)(void *arg);
    void *arg;
} vb_host_timer_t;

typedef struct vb_host_osal {
    uint32_t now_ms;
    vb_host_timer_t timers[VB_HOST_MAX_TIMERS];
} vb_host_osal_t;

typedef struct vb_host_audio {
    bool initialized;
    bool started;
    vb_audio_cfg_t cfg;
    void (*on_frame)(void *ctx, const vb_audio_frame_t *frame);
    void *frame_ctx;
    int16_t played[VB_HOST_FRAME_SAMPLES]; /* 最近一次 play_ref 的样本 = 送 DAC 的最终 PCM */
    uint16_t played_samples;
    uint32_t play_calls;
    uint32_t play_dropped;
    uint32_t frames_emitted;
} vb_host_audio_t;

typedef struct vb_host_aec {
    bool initialized;
    bool enabled;
    uint16_t sample_rate;
    uint16_t frame_samples;
    uint16_t taps;
    float w[VB_HOST_AEC_TAPS];    /* NLMS 权重（对归一化 [−1,1) 参考） */
    float xbuf[VB_HOST_AEC_TAPS]; /* 参考样本环形历史 */
    uint32_t xpos;
    void (*on_event)(void *ctx, vb_event_t ev, const void *data);
    void *event_ctx;
    double mic_energy;
    double out_energy;
    uint32_t frames;
} vb_host_aec_t;

typedef struct vb_host_room {
    float h[VB_HOST_ROOM_TAPS];    /* 模拟声学回声冲激响应 */
    float hist[VB_HOST_ROOM_TAPS];
    uint32_t pos;
} vb_host_room_t;

typedef struct vb_host_ctx {
    vb_host_osal_t osal;
    vb_host_audio_t audio;
    vb_host_aec_t aec;
} vb_host_ctx_t;

/* 聚合 ops 与注册（mock 覆盖 osal/audio/aec；wifi/net/pm/ota/cloud 在 M1 为 NULL） */
const vb_platform_ops_t *vb_host_platform_ops(void);
void vb_host_ctx_init(vb_host_ctx_t *h);
int vb_host_register(vb_host_ctx_t *h);

/* osal mock：虚拟时钟与周期定时器 */
void vb_host_osal_init(vb_host_ctx_t *h);
void vb_host_osal_advance(vb_host_ctx_t *h, uint32_t ms);

/* audio mock：模拟 DMA 完成一帧麦克风采集并触发 on_frame 回调 */
int vb_host_audio_emit(vb_host_ctx_t *h, const int16_t *mic, uint16_t samples);
int vb_host_wav_write(const char *path, const int16_t *pcm, uint32_t samples, uint32_t sample_rate);

/* 房间回声模型与 AEC 指标 */
void vb_host_room_init(vb_host_room_t *r);
void vb_host_room_process(vb_host_room_t *r, const int16_t *ref, const int16_t *near,
                          int16_t *mic_out, uint32_t samples);
double vb_host_aec_erle_db(const vb_host_ctx_t *h);
void vb_host_aec_reset_metrics(vb_host_ctx_t *h);

extern const vb_osal_ops_t vb_host_osal_ops;
extern const vb_audio_ops_t vb_host_audio_ops;
extern const vb_aec_ops_t vb_host_aec_ops;

#endif /* HOST_BUDDY_H */
