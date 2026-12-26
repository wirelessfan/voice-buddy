/* osal_mock.c — host 侧 OSAL mock：虚拟时钟 + 周期定时器（M1 单线程）
 * M1 范围：millis/sleep_ms/定时器可用；任务、mutex、sem、queue 返回 VB_ERR_NOT_SUPPORTED。 */
#include "host_buddy.h"
#include <string.h>

static int host_task_create(void *ctx, void (*entry)(void *arg), void *arg,
                            const char *name, uint32_t stack_bytes, int priority)
{
    (void)ctx;
    (void)entry;
    (void)arg;
    (void)name;
    (void)stack_bytes;
    (void)priority;
    return VB_ERR_NOT_SUPPORTED;
}

static void host_task_delete(void *ctx, int task_id)
{
    (void)ctx;
    (void)task_id;
}

static int host_mutex_create(void *ctx) { (void)ctx; return VB_ERR_NOT_SUPPORTED; }
static int host_mutex_lock(void *ctx, int mutex_id, uint32_t timeout_ms)
{
    (void)ctx;
    (void)mutex_id;
    (void)timeout_ms;
    return VB_ERR_NOT_SUPPORTED;
}
static void host_mutex_unlock(void *ctx, int mutex_id) { (void)ctx; (void)mutex_id; }
static void host_mutex_delete(void *ctx, int mutex_id) { (void)ctx; (void)mutex_id; }

static int host_sem_create(void *ctx, uint32_t max_count, uint32_t init_count)
{
    (void)ctx;
    (void)max_count;
    (void)init_count;
    return VB_ERR_NOT_SUPPORTED;
}
static int host_sem_post(void *ctx, int sem_id) { (void)ctx; (void)sem_id; return VB_ERR_NOT_SUPPORTED; }
static int host_sem_wait(void *ctx, int sem_id, uint32_t timeout_ms)
{
    (void)ctx;
    (void)sem_id;
    (void)timeout_ms;
    return VB_ERR_NOT_SUPPORTED;
}
static void host_sem_delete(void *ctx, int sem_id) { (void)ctx; (void)sem_id; }

static int host_queue_create(void *ctx, uint32_t item_size, uint32_t depth)
{
    (void)ctx;
    (void)item_size;
    (void)depth;
    return VB_ERR_NOT_SUPPORTED;
}
static int host_queue_send(void *ctx, int queue_id, const void *item, uint32_t timeout_ms)
{
    (void)ctx;
    (void)queue_id;
    (void)item;
    (void)timeout_ms;
    return VB_ERR_NOT_SUPPORTED;
}
static int host_queue_recv(void *ctx, int queue_id, void *item, uint32_t timeout_ms)
{
    (void)ctx;
    (void)queue_id;
    (void)item;
    (void)timeout_ms;
    return VB_ERR_NOT_SUPPORTED;
}
static void host_queue_delete(void *ctx, int queue_id) { (void)ctx; (void)queue_id; }

static vb_host_timer_t *host_timer_at(vb_host_ctx_t *h, int timer_id)
{
    if (h == NULL || timer_id < 0 || timer_id >= VB_HOST_MAX_TIMERS) {
        return NULL;
    }
    if (!h->osal.timers[timer_id].used) {
        return NULL;
    }
    return &h->osal.timers[timer_id];
}

static int host_timer_create(void *ctx, uint32_t period_ms, void (*cb)(void *arg), void *arg)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;
    int i;

    if (h == NULL || cb == NULL || period_ms == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    for (i = 0; i < VB_HOST_MAX_TIMERS; i++) {
        vb_host_timer_t *t = &h->osal.timers[i];
        if (!t->used) {
            memset(t, 0, sizeof(*t));
            t->used = true;
            t->period_ms = period_ms;
            t->cb = cb;
            t->arg = arg;
            return i;
        }
    }
    return VB_ERR_NO_MEM;
}

static int host_timer_start(void *ctx, int timer_id)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;
    vb_host_timer_t *t = host_timer_at(h, timer_id);

    if (t == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    t->running = true;
    t->next_due_ms = h->osal.now_ms + t->period_ms;
    return VB_OK;
}

static void host_timer_stop(void *ctx, int timer_id)
{
    vb_host_timer_t *t = host_timer_at((vb_host_ctx_t *)ctx, timer_id);
    if (t != NULL) {
        t->running = false;
    }
}

static void host_timer_delete(void *ctx, int timer_id)
{
    vb_host_timer_t *t = host_timer_at((vb_host_ctx_t *)ctx, timer_id);
    if (t != NULL) {
        memset(t, 0, sizeof(*t));
    }
}

static uint32_t host_millis(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;
    return (h == NULL) ? 0u : h->osal.now_ms;
}

static void host_sleep_ms(void *ctx, uint32_t ms)
{
    vb_host_osal_advance((vb_host_ctx_t *)ctx, ms);
}

static size_t host_heap_free_bytes(void *ctx)
{
    (void)ctx;
    return 0u; /* 不支持堆统计：sdk 约定可返回 0 */
}

const vb_osal_ops_t vb_host_osal_ops = {
    .task_create = host_task_create,
    .task_delete = host_task_delete,
    .mutex_create = host_mutex_create,
    .mutex_lock = host_mutex_lock,
    .mutex_unlock = host_mutex_unlock,
    .mutex_delete = host_mutex_delete,
    .sem_create = host_sem_create,
    .sem_post = host_sem_post,
    .sem_wait = host_sem_wait,
    .sem_delete = host_sem_delete,
    .queue_create = host_queue_create,
    .queue_send = host_queue_send,
    .queue_recv = host_queue_recv,
    .queue_delete = host_queue_delete,
    .timer_create = host_timer_create,
    .timer_start = host_timer_start,
    .timer_stop = host_timer_stop,
    .timer_delete = host_timer_delete,
    .millis = host_millis,
    .sleep_ms = host_sleep_ms,
    .heap_free_bytes = host_heap_free_bytes
};

void vb_host_osal_init(vb_host_ctx_t *h)
{
    if (h == NULL) {
        return;
    }
    memset(&h->osal, 0, sizeof(h->osal));
}

void vb_host_osal_advance(vb_host_ctx_t *h, uint32_t ms)
{
    uint32_t elapsed;

    if (h == NULL) {
        return;
    }
    for (elapsed = 0u; elapsed < ms; elapsed++) {
        int i;
        h->osal.now_ms++;
        for (i = 0; i < VB_HOST_MAX_TIMERS; i++) {
            vb_host_timer_t *t = &h->osal.timers[i];
            if (t->used && t->running && t->next_due_ms <= h->osal.now_ms) {
                /* 先推进到期时间再回调：回调内 delete 自身的定时器也安全 */
                t->next_due_ms += t->period_ms;
                t->cb(t->arg);
            }
        }
    }
}
