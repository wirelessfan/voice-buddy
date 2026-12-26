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
    VB_AEC_PARAM_REF_DELAY   /* 播放参考与拾音对齐延迟（采样点）；仅 port 内部使用 */
} vb_aec_param_t;

/* ── 参考通道契约（强制，直接约束硬件选型与 port 实现）──────────────────────
 * 1) AEC 需要两路「信号」：mic（近端人声 + 回声）与 ref（播放参考），
 *    但**不需要两路 ADC**。ref 默认走数字旁路（tee），不是第二路 ADC 采样。
 * 2) ref 必须取自「最终送 DAC 的同一份 PCM」：混音、数字音量、EQ、提示音、RTC 下行流
 *    全部施加之后，与 mic 同采样时钟、同采样率、同帧长、同帧边界；ref 与送 DAC 的
 *    样本逐点一致，port 不得对 ref 再加增益/滤波/重采样。
 * 3) 不得用第二路 ADC 回采扬声器/功放输出替代数字参考：模拟回采会引入 ADC2 的量化
 *    与底噪、ADC1/ADC2 的增益·相位·时延失配，并多占引脚与功耗，ERLE 反而更差。
 * 4) 仅当「参考信号只存在于模拟域」时才接第二路 ADC（需平台带 2 路 Audio ADC）：
 *    模拟 AUX / Line-in 直通、发声单元由本 SoC 之外的前级驱动、模拟电话线（line echo）。
 *    此时必须校准两路 gain/phase、测量固定时延并用 VB_AEC_PARAM_REF_DELAY 对齐。
 * 5) 线性 AEC 只能消除线性回声；功放削波、扬声器大振幅失真、音腔漏气属非线性回声，
 *    由平台库的残差抑制（NLP/RE）兜底。因此整机须给功放留约 6 dB headroom，禁止贴 0 dBFS。
 * 6) 帧契约：mic 与 ref 等长（frame_samples），同帧序号一一对应；out 允许与 mic 同址。
 *    平台库（如 BK7258 预编译 libaec.a）只在本 ops 内适配，公共层不假设算法源码可修改。
 * 7) 待实机验证指标（单讲 ERLE ≥ 20–25 dB、双讲不伤语音、播放并发唤醒率、打断时延）：
 *    无硬件阶段一律标注，不在 sdk/ 内做数值承诺。
 */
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
