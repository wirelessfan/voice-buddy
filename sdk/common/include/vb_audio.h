/* vb_audio.h — 音频帧采集/播放抽象（DMIC / Audio ADC / I2S / Codec 差异留在 port/） */
#ifndef VB_AUDIO_H
#define VB_AUDIO_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vb_audio_route {
    VB_AUDIO_ROUTE_DMIC = 0,   /* 数字麦克风，两平台均支持 */
    VB_AUDIO_ROUTE_ADC,        /* 内置 Audio ADC + 外部 MIC 偏置 */
    VB_AUDIO_ROUTE_I2S,        /* 外挂 I2S Codec；注意 BK7258QN6855 无 I2S */
    VB_AUDIO_ROUTE_LOOPBACK    /* host/CI 自检用回环 */
} vb_audio_route_t;

typedef struct vb_audio_cfg {
    vb_audio_route_t route;
    uint16_t sample_rate;  /* 16000 为语音前端常用值 */
    uint8_t channels;
    uint8_t bits;
    uint16_t frame_samples; /* 每帧每声道采样点，如 160 (10ms@16k) */
} vb_audio_cfg_t;

/* on_frame 在平台音频任务/DMA 完成回调中调用（非阻塞上下文）：
 * frame->data 仅在回调返回前有效，不得缓存裸指针跨帧使用；不做 malloc 或阻塞。 */
typedef struct vb_audio_ops {
    int (*init)(void *ctx, const vb_audio_cfg_t *cfg,
                void (*on_frame)(void *ctx, const vb_audio_frame_t *frame), void *frame_ctx);
    int (*start)(void *ctx);
    void (*stop)(void *ctx);
    /* 播放，并把「送入 DAC 的同一份样本」锁存为 AEC 参考（数字旁路 tee）。
     * pcm 须是混音/音量/EQ/提示音处理后的最终样本；port 必须保证 ref 与 DAC 样本逐点
     * 一致、同帧对齐、零额外延迟。AEC 不需要第二路 ADC 回采（见 vb_aec.h 参考通道契约）。 */
    int (*play_ref)(void *ctx, const void *pcm, uint16_t samples);
} vb_audio_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_AUDIO_H */
