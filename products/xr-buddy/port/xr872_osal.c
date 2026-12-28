/* Shared real SDK OS adapter: QEMU also runs these FreeRTOS primitives.
 *
 * The semantics, limits and handle rules are documented in xr872_osal.h; this
 * file only maps them onto the vendor OS_* calls (kernel/os/os.h) and does not
 * copy any FreeRTOS code.
 */
#include "xr872_osal.h"
#include <string.h>

enum { TASK = 1, MUTEX, SEM, QUEUE, TIMER };
/* slot is the low 5 bits of a handle, generation the bits above it */
#define SLOT_BITS 5
#define SLOT_MASK (VB_XR872_OS_OBJECTS - 1)
#define GEN_MASK  0x0F
typedef char vb_osal_slots_power_of_two[((VB_XR872_OS_OBJECTS & (VB_XR872_OS_OBJECTS - 1)) == 0) ? 1 : -1];

static uint32_t millis(void *ctx);

/* id -> object, only when the slot holds the expected kind and generation */
static vb_xr872_os_object_t *get(void *ctx, int id, uint8_t kind)
{
    vb_xr872_osal_t *c = ctx;
    vb_xr872_os_object_t *o;

    if (c == NULL || id < 0) return NULL;
    if (((unsigned)id & ~(unsigned)((GEN_MASK << SLOT_BITS) | SLOT_MASK)) != 0) return NULL;
    o = &c->object[id & SLOT_MASK];
    if (o->kind != kind || o->generation != (uint8_t)(((unsigned)id >> SLOT_BITS) & GEN_MASK))
        return NULL;
    return o;
}

/* Take a free slot and advance its generation, so the handle differs from the
 * one the slot had before. Must be called with the scheduler suspended. */
static int reserve(vb_xr872_osal_t *c, uint8_t kind)
{
    int i;

    for (i = 0; i < VB_XR872_OS_OBJECTS; ++i) {
        vb_xr872_os_object_t *o = &c->object[i];
        if (o->kind == 0) {
            uint8_t generation = (uint8_t)((o->generation + 1u) & GEN_MASK);
            if (generation == 0) generation = 1;
            memset(o, 0, sizeof(*o));
            o->generation = generation;
            o->kind = kind;
            return (int)(((unsigned)o->generation << SLOT_BITS) | (unsigned)i);
        }
    }
    return VB_ERR_NO_MEM;
}

static void release(vb_xr872_osal_t *c, int id)
{
    vb_xr872_os_object_t *o = &c->object[id & SLOT_MASK];
    o->kind = 0;
    o->timer_running = false;
}

/* OS_Status -> vb_status_t for calls that can time out or fail without a
 * distinct timeout code (mutex lock and queue send/recv report OS_FAIL). */
static int timed_status(OS_Status rc, uint32_t timeout_ms)
{
    if (rc == OS_OK) return VB_OK;
    if (rc == OS_E_TIMEOUT)
        return timeout_ms == 0 ? VB_ERR_BUSY : VB_ERR_TIMEOUT;
    if (rc == OS_E_PARAM) return VB_ERR_INVALID_ARG;
    if (rc == OS_E_NOMEM) return VB_ERR_NO_MEM;
    if (rc == OS_E_ISR) return VB_ERR_STATE;
    if (timeout_ms == OS_WAIT_FOREVER) return VB_ERR_IO;
    return timeout_ms == 0 ? VB_ERR_BUSY : VB_ERR_TIMEOUT;
}

static int task_create(void *ctx, void (*fn)(void *), void *arg,
                       const char *name, uint32_t stack, int priority)
{
    vb_xr872_osal_t *c = ctx;
    vb_xr872_os_object_t *o;
    int id;
    OS_Status rc;

    /* FreeRTOS divides stack bytes by 4 and indexes its priority array with
     * the value: reject a misaligned/short stack or an out-of-range priority
     * instead of handing it to the kernel. */
    if (c == NULL || fn == NULL || name == NULL || stack < VB_XR872_OS_MIN_STACK ||
        (stack & 3u) != 0 || priority < 0 || priority > VB_XR872_OS_MAX_PRIO)
        return VB_ERR_INVALID_ARG;
    OS_ThreadSuspendScheduler();
    id = reserve(c, TASK);
    if (id >= 0) {
        o = &c->object[id & SLOT_MASK];
        rc = OS_ThreadCreate(&o->value.task, name, fn, arg, (OS_Priority)priority, stack);
        if (rc != OS_OK) {
            release(c, id);
            id = rc == OS_E_NOMEM ? VB_ERR_NO_MEM : VB_ERR_IO;
        }
    }
    OS_ThreadResumeScheduler();
    return id;
}

static void task_delete(void *ctx, int id)
{
    vb_xr872_osal_t *o_ctx = ctx;
    vb_xr872_os_object_t *o;
    OS_Thread_t task;

    if (o_ctx == NULL) return;
    OS_ThreadSuspendScheduler();
    o = get(ctx, id, TASK);
    if (o == NULL) {
        OS_ThreadResumeScheduler();
        return;
    }
    task = o->value.task;
    /* Release the slot before deleting: a self-delete never returns. */
    release(o_ctx, id);
    OS_ThreadResumeScheduler();
    OS_ThreadDelete(&task);
}

static int mutex_create(void *ctx)
{
    vb_xr872_osal_t *c = ctx;
    int id;
    OS_Status rc;

    if (c == NULL) return VB_ERR_INVALID_ARG;
    OS_ThreadSuspendScheduler();
    id = reserve(c, MUTEX);
    if (id >= 0) {
        rc = OS_MutexCreate(&c->object[id & SLOT_MASK].value.mutex);
        if (rc != OS_OK) {
            release(c, id);
            id = VB_ERR_NO_MEM;
        }
    }
    OS_ThreadResumeScheduler();
    return id;
}

static int mutex_lock(void *ctx, int id, uint32_t ms)
{
    vb_xr872_os_object_t *o = get(ctx, id, MUTEX);
    return o ? timed_status(OS_MutexLock(&o->value.mutex, ms), ms) : VB_ERR_INVALID_ARG;
}

static void mutex_unlock(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, MUTEX);
    if (o) (void)OS_MutexUnlock(&o->value.mutex);
}

static void mutex_delete(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, MUTEX);
    if (o && OS_MutexDelete(&o->value.mutex) == OS_OK) {
        OS_ThreadSuspendScheduler();
        release(ctx, id);
        OS_ThreadResumeScheduler();
    }
}

static int sem_create(void *ctx, uint32_t max, uint32_t initial)
{
    vb_xr872_osal_t *c = ctx;
    int id;
    OS_Status rc;

    if (c == NULL || !max || initial > max) return VB_ERR_INVALID_ARG;
    OS_ThreadSuspendScheduler();
    id = reserve(c, SEM);
    if (id >= 0) {
        rc = OS_SemaphoreCreate(&c->object[id & SLOT_MASK].value.sem, initial, max);
        if (rc != OS_OK) {
            release(c, id);
            id = VB_ERR_NO_MEM;
        }
    }
    OS_ThreadResumeScheduler();
    return id;
}

static int sem_post(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, SEM);
    if (o == NULL) return VB_ERR_INVALID_ARG;
    /* OS_SemaphoreRelease takes the FromISR path by itself when called in an
     * ISR; a full counting semaphore fails and is reported as busy. */
    return OS_SemaphoreRelease(&o->value.sem) == OS_OK ? VB_OK : VB_ERR_BUSY;
}

static int sem_wait(void *ctx, int id, uint32_t ms)
{
    vb_xr872_os_object_t *o = get(ctx, id, SEM);
    return o ? timed_status(OS_SemaphoreWait(&o->value.sem, ms), ms) : VB_ERR_INVALID_ARG;
}

static void sem_delete(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, SEM);
    if (o && OS_SemaphoreDelete(&o->value.sem) == OS_OK) {
        OS_ThreadSuspendScheduler();
        release(ctx, id);
        OS_ThreadResumeScheduler();
    }
}

static int queue_create(void *ctx, uint32_t item, uint32_t depth)
{
    vb_xr872_osal_t *c = ctx;
    vb_xr872_os_object_t *o;
    int id;
    OS_Status rc;

    if (c == NULL || !item || !depth || item > VB_XR872_OS_QUEUE_ITEM_MAX)
        return VB_ERR_INVALID_ARG;
    OS_ThreadSuspendScheduler();
    id = reserve(c, QUEUE);
    if (id >= 0) {
        o = &c->object[id & SLOT_MASK];
        o->item_size = item;
        o->queue_depth = depth;
        rc = OS_QueueCreate(&o->value.queue, depth, item);
        if (rc != OS_OK) {
            release(c, id);
            id = VB_ERR_NO_MEM;
        }
    }
    OS_ThreadResumeScheduler();
    return id;
}

static int queue_send(void *ctx, int id, const void *item, uint32_t ms)
{
    vb_xr872_os_object_t *o = get(ctx, id, QUEUE);
    return o ? timed_status(OS_QueueSend(&o->value.queue, item, ms), ms) : VB_ERR_INVALID_ARG;
}

static int queue_recv(void *ctx, int id, void *item, uint32_t ms)
{
    vb_xr872_os_object_t *o = get(ctx, id, QUEUE);
    return o ? timed_status(OS_QueueReceive(&o->value.queue, item, ms), ms) : VB_ERR_INVALID_ARG;
}

static void queue_delete(void *ctx, int id)
{
    vb_xr872_osal_t *c = ctx;
    vb_xr872_os_object_t *o = get(ctx, id, QUEUE);
    unsigned drained = 0;
    OS_Status rc;

    if (o == NULL) return;
    /* The SDK refuses to delete a non-empty queue; items still queued are
     * discarded into the context scratch buffer (never on a small task stack)
     * so the delete always succeeds once no user is left. */
    while (drained < o->queue_depth &&
           OS_QueueReceive(&o->value.queue, c->queue_drain, 0) == OS_OK)
        drained++;
    rc = OS_QueueDelete(&o->value.queue);
    if (rc == OS_OK) {
        OS_ThreadSuspendScheduler();
        release(c, id);
        OS_ThreadResumeScheduler();
    }
}

static int timer_create(void *ctx, uint32_t period, void (*fn)(void *), void *arg)
{
    vb_xr872_osal_t *c = ctx;
    vb_xr872_os_object_t *o;
    int id;

    if (c == NULL || !period || period > 0x7fffffffu || !fn) return VB_ERR_INVALID_ARG;
    OS_ThreadSuspendScheduler();
    id = reserve(c, TIMER);
    if (id >= 0) {
        o = &c->object[id & SLOT_MASK];
        o->timer_cb = fn;
        o->timer_arg = arg;
        o->timer_period = period;
        o->timer_running = false;
    }
    OS_ThreadResumeScheduler();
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
    if (o) o->timer_running = false;
}

static void timer_delete(void *ctx, int id)
{
    vb_xr872_os_object_t *o = get(ctx, id, TIMER);
    if (o) {
        OS_ThreadSuspendScheduler();
        release(ctx, id);
        OS_ThreadResumeScheduler();
    }
}

static uint32_t millis(void *ctx)
{
    (void)ctx;
    /* OS_GetTicks is a 32-bit tick count; convert through 64 bits so the
     * scaling cannot wrap early. The result wraps after 2^32 ms (49.7 days);
     * all deadline math uses the signed difference form so the wrap is handled. */
    return (uint32_t)((uint64_t)OS_GetTicks() * 1000u / OS_TickRateHz);
}

static void sleep_ms(void *ctx, uint32_t ms)
{
    (void)ctx;
    OS_MSleep(ms);
}

/* This ROM/newlib heap does not export a free-size query. Zero explicitly
 * means unsupported under vb_osal; never report a guessed free-RAM figure. */
static size_t heap_free(void *ctx)
{
    (void)ctx;
    return 0;
}

void vb_xr872_osal_init(vb_xr872_osal_t *ctx)
{
    memset(ctx, 0, sizeof(*ctx));
}

void vb_xr872_osal_poll(vb_xr872_osal_t *ctx)
{
    int i;
    uint32_t time;

    if (ctx == NULL) return;
    time = millis(ctx);
    for (i = 0; i < VB_XR872_OS_OBJECTS; ++i) {
        vb_xr872_os_object_t *o = &ctx->object[i];
        void (*cb)(void *);
        void *arg;

        if (o->kind != TIMER || !o->timer_running) continue;
        if ((int32_t)(time - o->timer_deadline) < 0) continue;
        /* Advance by whole periods to the first deadline after `time` so the
         * phase is kept; missed periods coalesce into this one callback. */
        {
            uint32_t late = time - o->timer_deadline;
            uint32_t periods = late / o->timer_period + 1u;
            o->timer_deadline += periods * o->timer_period;
        }
        cb = o->timer_cb;
        arg = o->timer_arg;
        /* The callback may stop or delete this timer (or another slot, or
         * create a new one): the deadline was updated first and nothing below
         * touches o again; a deleted slot has kind 0 and is skipped later. */
        cb(arg);
    }
}

void vb_xr872_osal_stats(const vb_xr872_osal_t *ctx, vb_xr872_osal_stats_t *stats)
{
    int i;

    if (stats == NULL) return;
    memset(stats, 0, sizeof(*stats));
    if (ctx == NULL) return;
    for (i = 0; i < VB_XR872_OS_OBJECTS; ++i) {
        switch (ctx->object[i].kind) {
        case TASK: stats->tasks++; break;
        case MUTEX: stats->mutexes++; break;
        case SEM: stats->sems++; break;
        case QUEUE: stats->queues++; break;
        case TIMER: stats->timers++; break;
        default: break;
        }
    }
}

uint32_t vb_xr872_osal_task_stack_min_free(const vb_xr872_osal_t *ctx, int task_id)
{
    vb_xr872_os_object_t *o = get((void *)ctx, task_id, TASK);

    if (o == NULL) return 0;
    return OS_ThreadGetStackMinFreeSize(&o->value.task);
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
