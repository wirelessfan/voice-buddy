/* vb_osal.h — 设备无关 RTOS 抽象：XR872 FreeRTOS 与 BK7258 FreeRTOS SMP 的公共接口 */
#ifndef VB_OSAL_H
#define VB_OSAL_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 所有函数第一参数 ctx 为该模块上下文（由平台注册时传入）；超时单位统一 ms。
 * 禁止在 ISR 中调用 mutex/sem_wait/queue_recv 等可能阻塞的接口。 */
typedef struct vb_osal_ops {
    int (*task_create)(void *ctx, void (*entry)(void *arg), void *arg,
                       const char *name, uint32_t stack_bytes, int priority);
    void (*task_delete)(void *ctx);

    int (*mutex_create)(void *ctx);
    int (*mutex_lock)(void *ctx, uint32_t timeout_ms);
    void (*mutex_unlock)(void *ctx);
    void (*mutex_delete)(void *ctx);

    int (*sem_create)(void *ctx, uint32_t max_count);
    int (*sem_post)(void *ctx); /* 可在 ISR 调用，仅投递计数 */
    int (*sem_wait)(void *ctx, uint32_t timeout_ms);
    void (*sem_delete)(void *ctx);

    int (*queue_create)(void *ctx, uint32_t item_size, uint32_t depth);
    int (*queue_send)(void *ctx, const void *item, uint32_t timeout_ms);
    int (*queue_recv)(void *ctx, void *item, uint32_t timeout_ms);
    void (*queue_delete)(void *ctx);

    int (*timer_create)(void *ctx, uint32_t period_ms, void (*cb)(void *arg), void *arg);
    int (*timer_start)(void *ctx);
    void (*timer_stop)(void *ctx);
    void (*timer_delete)(void *ctx);

    uint32_t (*millis)(void *ctx);     /* 单调时钟，单位 ms，供音频帧时间戳使用 */
    void (*sleep_ms)(void *ctx, uint32_t ms);
    size_t (*heap_free_bytes)(void *ctx); /* 用于 CI / 运行期内存统计；不支持可返回 0 */
} vb_osal_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_OSAL_H */
