/* vb_osal.h — 设备无关 RTOS 抽象：XR872 FreeRTOS 与 BK7258 FreeRTOS SMP 的公共接口 */
#ifndef VB_OSAL_H
#define VB_OSAL_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 所有函数第一参数 ctx 为该平台上下文（由平台注册时传入）；超时单位统一 ms。
 * 禁止在 ISR 中调用 mutex/sem_wait/queue_recv 等可能阻塞的接口。
 *
 * v0.2 契约修正（M1 暴露）：每个同步对象都由 create 返回一个显式句柄（int，>=0 成功，
 * 负值为 vb_status_t），后续操作必须携带该句柄；此前 create 返回 int 而 lock/post/start
 * 不带句柄，无法区分多个 mutex/sem/queue/timer，实现端只能退化成单实例。 */
typedef struct vb_osal_ops {
    /* 任务：返回任务 id (>=0) 或负值错误 */
    int (*task_create)(void *ctx, void (*entry)(void *arg), void *arg,
                       const char *name, uint32_t stack_bytes, int priority);
    void (*task_delete)(void *ctx, int task_id);

    int (*mutex_create)(void *ctx); /* 返回 mutex id */
    int (*mutex_lock)(void *ctx, int mutex_id, uint32_t timeout_ms);
    void (*mutex_unlock)(void *ctx, int mutex_id);
    void (*mutex_delete)(void *ctx, int mutex_id);

    int (*sem_create)(void *ctx, uint32_t max_count, uint32_t init_count); /* 返回 sem id */
    int (*sem_post)(void *ctx, int sem_id); /* 可在 ISR 调用，仅投递计数 */
    int (*sem_wait)(void *ctx, int sem_id, uint32_t timeout_ms);
    void (*sem_delete)(void *ctx, int sem_id);

    int (*queue_create)(void *ctx, uint32_t item_size, uint32_t depth); /* 返回 queue id */
    int (*queue_send)(void *ctx, int queue_id, const void *item, uint32_t timeout_ms);
    int (*queue_recv)(void *ctx, int queue_id, void *item, uint32_t timeout_ms);
    void (*queue_delete)(void *ctx, int queue_id);

    int (*timer_create)(void *ctx, uint32_t period_ms, void (*cb)(void *arg), void *arg); /* 返回 timer id */
    int (*timer_start)(void *ctx, int timer_id);
    void (*timer_stop)(void *ctx, int timer_id);
    void (*timer_delete)(void *ctx, int timer_id);

    uint32_t (*millis)(void *ctx);     /* 单调时钟，单位 ms，供音频帧时间戳使用 */
    void (*sleep_ms)(void *ctx, uint32_t ms);
    size_t (*heap_free_bytes)(void *ctx); /* 用于 CI / 运行期内存统计；不支持可返回 0 */
} vb_osal_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* VB_OSAL_H */
