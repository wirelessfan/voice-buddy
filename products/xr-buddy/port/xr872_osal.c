/* Shared real SDK OS adapter: QEMU also runs these FreeRTOS primitives. */
#include "xr872_osal.h"
#include <string.h>

enum { TASK = 1, MUTEX, SEM, QUEUE, TIMER };
static uint32_t millis(void *ctx);

static int reserve(vb_xr872_osal_t *c, uint8_t kind)
{
    int i;
    OS_ThreadSuspendScheduler();
    for (i = 0; i < VB_XR872_OS_OBJECTS; ++i)
        if (!c->object[i].kind) { c->object[i].kind = kind; break; }
    OS_ThreadResumeScheduler();
    return i == VB_XR872_OS_OBJECTS ? VB_ERR_NO_MEM : i;
}
static vb_xr872_os_object_t *get(void *ctx, int id, uint8_t kind)
{
    vb_xr872_osal_t *c = ctx;
    if (id < 0 || id >= VB_XR872_OS_OBJECTS || c->object[id].kind != kind)
        return NULL;
    return &c->object[id];
}
static int created(vb_xr872_osal_t *c, int id, OS_Status rc)
{
    if (rc == OS_OK) return id;
    c->object[id].kind = 0;
    return VB_ERR_NO_MEM;
}
static int status(OS_Status rc)
{
    switch (rc) {
    case OS_OK: return VB_OK;
    case OS_E_TIMEOUT: return VB_ERR_TIMEOUT;
    case OS_E_PARAM: return VB_ERR_INVALID_ARG;
    case OS_E_NOMEM: return VB_ERR_NO_MEM;
    case OS_E_ISR: return VB_ERR_STATE;
    default: return VB_ERR_IO;
    }
}
static int task_create(void *ctx, void (*fn)(void *), void *arg,
                        const char *name, uint32_t stack, int priority)
{
    vb_xr872_osal_t *c = ctx;
    int id;
    if (!fn || !stack) return VB_ERR_INVALID_ARG;
    id = reserve(c, TASK);
    if (id < 0) return id;
    return created(c, id, OS_ThreadCreate(&c->object[id].value.task, name,
                    fn, arg, (OS_Priority)priority, stack));
}
static void task_delete(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, TASK);
    OS_Thread_t task;
    if (!o) return;
    task = o->value.task;
    /* Clear before self-delete, which never returns. Caller prevents reuse
     * races by stopping all users before deleting an object. */
    o->kind = 0;
    OS_ThreadDelete(&task);
}
static int mutex_create(void *ctx)
{
    vb_xr872_osal_t *c = ctx;
    int id = reserve(c, MUTEX);
    if (id < 0) return id;
    return created(c, id, OS_MutexCreate(&c->object[id].value.mutex));
}
static int mutex_lock(void *ctx, int id, uint32_t ms)
{
    vb_xr872_os_object_t *o = get(ctx, id, MUTEX);
    return o ? status(OS_MutexLock(&o->value.mutex, ms)) : VB_ERR_INVALID_ARG;
}
static void mutex_unlock(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, MUTEX);
    if (o) OS_MutexUnlock(&o->value.mutex);
}
static void mutex_delete(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, MUTEX);
    if (o && OS_MutexDelete(&o->value.mutex) == OS_OK) o->kind = 0;
}
static int sem_create(void *ctx, uint32_t max, uint32_t initial)
{
    vb_xr872_osal_t *c = ctx;
    int id;
    if (!max || initial > max) return VB_ERR_INVALID_ARG;
    id = reserve(c, SEM);
    if (id < 0) return id;
    return created(c, id, OS_SemaphoreCreate(&c->object[id].value.sem, initial, max));
}
static int sem_post(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, SEM);
    return !o ? VB_ERR_INVALID_ARG :
        (OS_SemaphoreRelease(&o->value.sem) == OS_OK ? VB_OK : VB_ERR_BUSY);
}
static int sem_wait(void *ctx, int id, uint32_t ms)
{
    vb_xr872_os_object_t *o = get(ctx, id, SEM);
    return o ? status(OS_SemaphoreWait(&o->value.sem, ms)) : VB_ERR_INVALID_ARG;
}
static void sem_delete(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, SEM);
    if (o && OS_SemaphoreDelete(&o->value.sem) == OS_OK) o->kind = 0;
}
static int queue_create(void *ctx, uint32_t item, uint32_t depth)
{
    vb_xr872_osal_t *c = ctx;
    int id;
    if (!item || !depth) return VB_ERR_INVALID_ARG;
    id = reserve(c, QUEUE);
    if (id < 0) return id;
    return created(c, id, OS_QueueCreate(&c->object[id].value.queue, depth, item));
}
static int queue_send(void *ctx, int id, const void *item, uint32_t ms)
{
    vb_xr872_os_object_t *o = get(ctx, id, QUEUE);
    return o ? status(OS_QueueSend(&o->value.queue, item, ms)) : VB_ERR_INVALID_ARG;
}
static int queue_recv(void *ctx, int id, void *item, uint32_t ms)
{
    vb_xr872_os_object_t *o = get(ctx, id, QUEUE);
    return o ? status(OS_QueueReceive(&o->value.queue, item, ms)) : VB_ERR_INVALID_ARG;
}
static void queue_delete(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, QUEUE);
    if (o && OS_QueueDelete(&o->value.queue) == OS_OK) o->kind = 0;
}
static int timer_create(void *ctx, uint32_t period, void (*fn)(void *), void *arg)
{
    vb_xr872_osal_t *c = ctx;
    int id;
    if (!period || period > 0x7fffffffu || !fn) return VB_ERR_INVALID_ARG;
    id = reserve(c, TIMER);
    if (id < 0) return id;
    c->object[id].timer_cb = fn;
    c->object[id].timer_arg = arg;
    c->object[id].timer_period = period;
    c->object[id].timer_running = false;
    return id;
}
static int timer_start(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, TIMER);
    if (!o) return VB_ERR_INVALID_ARG;
    o->timer_deadline = millis(ctx) + o->timer_period;
    o->timer_running = true;
    return VB_OK;
}
static void timer_stop(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, TIMER);
    if (o) {
        o->timer_running = false;
    }
}
static void timer_delete(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, TIMER);
    if (o) {
        o->timer_running = false;
        o->kind = 0;
    }
}
static uint32_t millis(void *ctx)
{
    (void)ctx;
    return (uint32_t)((uint64_t)OS_GetTicks() * 1000u / OS_TickRateHz);
}
static void sleep_ms(void *ctx, uint32_t ms) { (void)ctx; OS_MSleep(ms); }
/* This ROM/newlib heap does not export xPortGetFreeHeapSize. Zero explicitly
 * means unsupported under vb_osal; never report a guessed free-RAM figure. */
static size_t heap_free(void *ctx) { (void)ctx; return 0; }
void vb_xr872_osal_init(vb_xr872_osal_t *ctx) { memset(ctx, 0, sizeof(*ctx)); }
void vb_xr872_osal_poll(vb_xr872_osal_t *ctx)
{
    int i;
    for (i = 0; i < VB_XR872_OS_OBJECTS; ++i) {
        vb_xr872_os_object_t *o = &ctx->object[i];
        uint32_t time = millis(ctx);
        if (o->kind == TIMER && o->timer_running &&
            (int32_t)(time - o->timer_deadline) >= 0) {
            uint32_t periods = (time - o->timer_deadline) / o->timer_period + 1u;
            void (*cb)(void *) = o->timer_cb;
            void *arg = o->timer_arg;
            o->timer_deadline += periods * o->timer_period;
            cb(arg);
        }
    }
}
const vb_osal_ops_t *vb_xr872_osal_ops(void)
{
    static const vb_osal_ops_t ops = {
        task_create, task_delete, mutex_create, mutex_lock, mutex_unlock,
        mutex_delete, sem_create, sem_post, sem_wait, sem_delete,
        queue_create, queue_send, queue_recv, queue_delete,
        timer_create, timer_start, timer_stop, timer_delete,
        millis, sleep_ms, heap_free
    };
    return &ops;
}
