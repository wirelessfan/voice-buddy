/* fake_sdk_os.c — in-process fake of the xradio SDK kernel/os/os.h calls. */
#include "fake_sdk_os.h"
#include <stdlib.h>
#include <string.h>

uint32_t OS_TickRateHz = 1000;
static uint32_t g_ticks;

#define FAKE_POOL 48
#define FAKE_QUEUE_DEPTH 32

struct fake_obj {
    int kind;
    int in_use;
    union {
        struct { OS_ThreadEntry_t entry; void *arg; OS_Priority prio; uint32_t stack; } thread;
        struct { int locked; } mutex;
        struct { uint32_t count, max; } sem;
        struct { uint32_t item, depth, count, head; uint8_t data[FAKE_QUEUE_DEPTH][256]; } queue;
    } u;
};
static struct fake_obj g_pool[FAKE_POOL];
static OS_Status g_fail_rc;
static fake_os_fail_t g_fail_what;

void (*fake_os_thread_delete_hook)(OS_Thread_t *thread, void *arg);
void *fake_os_thread_delete_hook_arg;
uint32_t fake_os_stack_min_free = 64;
int fake_os_in_isr;

void fake_os_reset(void)
{
    memset(g_pool, 0, sizeof(g_pool));
    g_ticks = 0;
    g_fail_rc = OS_OK;
    g_fail_what = FAKE_FAIL_NONE;
    fake_os_thread_delete_hook = NULL;
    fake_os_thread_delete_hook_arg = NULL;
    fake_os_stack_min_free = 64;
    fake_os_in_isr = 0;
}

void fake_os_set_ticks(uint32_t ticks) { g_ticks = ticks; }
void fake_os_advance(uint32_t ms) { g_ticks += ms * OS_TickRateHz / 1000u; }
void fake_os_enter_isr(int on) { fake_os_in_isr = on; }

void fake_os_fail_next(fake_os_fail_t what, OS_Status rc)
{
    g_fail_what = what;
    g_fail_rc = rc;
}

static OS_Status take_fail(fake_os_fail_t what)
{
    if (g_fail_what == what) {
        g_fail_what = FAKE_FAIL_NONE;
        return g_fail_rc;
    }
    return OS_OK;
}

static struct fake_obj *alloc_obj(int kind)
{
    int i;
    for (i = 0; i < FAKE_POOL; ++i) {
        if (!g_pool[i].in_use) {
            memset(&g_pool[i], 0, sizeof(g_pool[i]));
            g_pool[i].kind = kind;
            g_pool[i].in_use = 1;
            return &g_pool[i];
        }
    }
    return NULL;
}

static struct fake_obj *from_handle(OS_Handle_t h, int kind)
{
    struct fake_obj *o = (struct fake_obj *)h;
    if (o == NULL || o < &g_pool[0] || o >= &g_pool[FAKE_POOL]) return NULL;
    if (!o->in_use || o->kind != kind) return NULL;
    return o;
}

static void free_obj(struct fake_obj *o)
{
    if (o != NULL) o->in_use = 0;
}

int fake_os_live(fake_os_kind_t kind)
{
    int i, n = 0;
    for (i = 0; i < FAKE_POOL; ++i)
        if (g_pool[i].in_use && g_pool[i].kind == (int)kind) n++;
    return n;
}

OS_Time_t OS_GetTicks(void) { return g_ticks; }
void OS_MSleep(OS_Time_t msec) { fake_os_advance(msec); }
void OS_ThreadSuspendScheduler(void) {}
void OS_ThreadResumeScheduler(void) {}

OS_Status OS_ThreadCreate(OS_Thread_t *thread, const char *name,
                          OS_ThreadEntry_t entry, void *arg,
                          OS_Priority priority, uint32_t stackSize)
{
    struct fake_obj *o;
    OS_Status rc;
    (void)name;
    if (thread == NULL || entry == NULL) return OS_E_PARAM;
    rc = take_fail(FAKE_FAIL_THREAD_CREATE);
    if (rc != OS_OK) return rc;
    o = alloc_obj(FAKE_KIND_THREAD);
    if (o == NULL) return OS_E_NOMEM;
    o->u.thread.entry = entry;
    o->u.thread.arg = arg;
    o->u.thread.prio = priority;
    o->u.thread.stack = stackSize;
    thread->handle = o;
    return OS_OK;
}

OS_Status OS_ThreadDelete(OS_Thread_t *thread)
{
    struct fake_obj *o;
    if (thread == NULL || thread->handle == NULL) return OS_FAIL;
    o = from_handle(thread->handle, FAKE_KIND_THREAD);
    if (o == NULL) return OS_FAIL;
    if (fake_os_thread_delete_hook != NULL)
        fake_os_thread_delete_hook(thread, fake_os_thread_delete_hook_arg);
    free_obj(o);
    thread->handle = NULL;
    return OS_OK;
}

uint32_t OS_ThreadGetStackMinFreeSize(OS_Thread_t *thread)
{
    if (thread == NULL || from_handle(thread->handle, FAKE_KIND_THREAD) == NULL) return 0;
    return fake_os_stack_min_free;
}

OS_Status OS_MutexCreate(OS_Mutex_t *mutex)
{
    struct fake_obj *o;
    OS_Status rc;
    if (mutex == NULL) return OS_E_PARAM;
    rc = take_fail(FAKE_FAIL_MUTEX_CREATE);
    if (rc != OS_OK) return rc;
    o = alloc_obj(FAKE_KIND_MUTEX);
    if (o == NULL) return OS_FAIL;
    mutex->handle = o;
    return OS_OK;
}

OS_Status OS_MutexDelete(OS_Mutex_t *mutex)
{
    struct fake_obj *o = from_handle(mutex ? mutex->handle : NULL, FAKE_KIND_MUTEX);
    if (o == NULL) return OS_FAIL;
    free_obj(o);
    mutex->handle = NULL;
    return OS_OK;
}

OS_Status OS_MutexLock(OS_Mutex_t *mutex, OS_Time_t waitMS)
{
    struct fake_obj *o = from_handle(mutex ? mutex->handle : NULL, FAKE_KIND_MUTEX);
    (void)waitMS;
    if (o == NULL) return OS_FAIL;
    if (o->u.mutex.locked) return OS_FAIL; /* SDK: plain OS_FAIL on timeout */
    o->u.mutex.locked = 1;
    return OS_OK;
}

OS_Status OS_MutexUnlock(OS_Mutex_t *mutex)
{
    struct fake_obj *o = from_handle(mutex ? mutex->handle : NULL, FAKE_KIND_MUTEX);
    if (o == NULL || !o->u.mutex.locked) return OS_FAIL;
    o->u.mutex.locked = 0;
    return OS_OK;
}

OS_Status OS_SemaphoreCreate(OS_Semaphore_t *sem, uint32_t initCount, uint32_t maxCount)
{
    struct fake_obj *o;
    OS_Status rc;
    if (sem == NULL || initCount > maxCount) return OS_E_PARAM;
    rc = take_fail(FAKE_FAIL_SEM_CREATE);
    if (rc != OS_OK) return rc;
    o = alloc_obj(FAKE_KIND_SEM);
    if (o == NULL) return OS_FAIL;
    o->u.sem.count = initCount;
    o->u.sem.max = maxCount;
    sem->handle = o;
    return OS_OK;
}

OS_Status OS_SemaphoreDelete(OS_Semaphore_t *sem)
{
    struct fake_obj *o = from_handle(sem ? sem->handle : NULL, FAKE_KIND_SEM);
    if (o == NULL) return OS_FAIL;
    free_obj(o);
    sem->handle = NULL;
    return OS_OK;
}

OS_Status OS_SemaphoreWait(OS_Semaphore_t *sem, OS_Time_t waitMS)
{
    struct fake_obj *o = from_handle(sem ? sem->handle : NULL, FAKE_KIND_SEM);
    (void)waitMS;
    if (o == NULL) return OS_FAIL;
    if (o->u.sem.count == 0) return OS_E_TIMEOUT; /* SDK reports OS_E_TIMEOUT */
    o->u.sem.count--;
    return OS_OK;
}

OS_Status OS_SemaphoreRelease(OS_Semaphore_t *sem)
{
    struct fake_obj *o = from_handle(sem ? sem->handle : NULL, FAKE_KIND_SEM);
    if (o == NULL) return OS_FAIL;
    if (o->u.sem.count >= o->u.sem.max) return OS_FAIL;
    o->u.sem.count++;
    return OS_OK;
}

OS_Status OS_QueueCreate(OS_Queue_t *queue, uint32_t queueLen, uint32_t itemSize)
{
    struct fake_obj *o;
    OS_Status rc;
    if (queue == NULL || queueLen == 0 || queueLen > FAKE_QUEUE_DEPTH || itemSize == 0 ||
        itemSize > sizeof(o->u.queue.data[0]))
        return OS_E_PARAM;
    rc = take_fail(FAKE_FAIL_QUEUE_CREATE);
    if (rc != OS_OK) return rc;
    o = alloc_obj(FAKE_KIND_QUEUE);
    if (o == NULL) return OS_FAIL;
    o->u.queue.item = itemSize;
    o->u.queue.depth = queueLen;
    queue->handle = o;
    return OS_OK;
}

OS_Status OS_QueueDelete(OS_Queue_t *queue)
{
    struct fake_obj *o = from_handle(queue ? queue->handle : NULL, FAKE_KIND_QUEUE);
    if (o == NULL || o->u.queue.count != 0) return OS_FAIL; /* SDK refuses a non-empty queue */
    free_obj(o);
    queue->handle = NULL;
    return OS_OK;
}

OS_Status OS_QueueSend(OS_Queue_t *queue, const void *item, OS_Time_t waitMS)
{
    struct fake_obj *o = from_handle(queue ? queue->handle : NULL, FAKE_KIND_QUEUE);
    uint32_t tail;
    (void)waitMS;
    if (o == NULL || item == NULL) return OS_FAIL;
    if (o->u.queue.count >= o->u.queue.depth) return OS_FAIL;
    tail = (o->u.queue.head + o->u.queue.count) % o->u.queue.depth;
    memcpy(o->u.queue.data[tail], item, o->u.queue.item);
    o->u.queue.count++;
    return OS_OK;
}

OS_Status OS_QueueReceive(OS_Queue_t *queue, void *item, OS_Time_t waitMS)
{
    struct fake_obj *o = from_handle(queue ? queue->handle : NULL, FAKE_KIND_QUEUE);
    (void)waitMS;
    if (o == NULL || item == NULL) return OS_FAIL;
    if (o->u.queue.count == 0) return OS_FAIL;
    memcpy(item, o->u.queue.data[o->u.queue.head], o->u.queue.item);
    o->u.queue.head = (o->u.queue.head + 1) % o->u.queue.depth;
    o->u.queue.count--;
    return OS_OK;
}
