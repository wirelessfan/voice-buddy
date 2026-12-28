#ifndef VB_XR872_OSAL_H
#define VB_XR872_OSAL_H
#include "vb_osal.h"
#include "kernel/os/os.h"

/* Fixed handle table. Initialize before registration. One context per firmware;
 * it must outlive all objects.
 *
 * Handles: int of the form [generation:4][slot:5]. A slot's generation advances
 * on every allocation, so a handle kept past delete fails with
 * VB_ERR_INVALID_ARG instead of naming the next object that reuses the slot.
 *
 * Threads (FreeRTOS rules enforced here):
 *   - stack_bytes >= VB_XR872_OS_MIN_STACK and a multiple of 4 (SDK/FreeRTOS
 *     converts bytes to StackType_t words by division);
 *   - priority 0..VB_XR872_OS_MAX_PRIO (OS_PRIORITY_IDLE..OS_PRIORITY_REAL_TIME,
 *     configMAX_PRIORITIES is 7);
 *   - an entry function must not return: call task_delete(ctx, own_id) or
 *     OS_ThreadDelete(NULL) at the end. Self-delete never returns;
 *   - delete after every user of the object has stopped. Deleting a task does
 *     not release mutexes/semaphores/queues it held.
 *
 * Blocking calls: timeout_ms 0 fails immediately with VB_ERR_BUSY when the
 * object is not available, a finite timeout fails with VB_ERR_TIMEOUT after
 * waiting, and 0xffffffff (OS_WAIT_FOREVER) waits without a deadline.
 * sem_post() may be called from an ISR (the SDK takes the FromISR path);
 * queue_send/queue_recv with timeout 0 are also ISR-safe. No other call may
 * run in an ISR.
 *
 * Software timers are driven by the real RTOS monotonic clock (OS_GetTicks,
 * OS_TickRateHz) and pumped on one designated owner task: vb_xr872_osal_poll().
 * Create/start/stop/delete timers on that task too. Task order:
 *   - a timer fires at most once per poll, however many periods elapsed
 *     (delayed periods coalesce; the next deadline is advanced by whole periods);
 *   - after timer_stop()/timer_delete() no further callback runs, including a
 *     delete issued from the timer's own callback;
 *   - a timer callback must not block: run network DNS/socket, TLS and PCM
 *     read/write in their own worker task, never in the owner that pumps timers.
 * Each call to vb_xr872_osal_poll() visits every slot once; it has no time bound
 * of its own beyond the callbacks it runs.
 *
 * heap_free_bytes() returns 0: this ROM/newlib heap has no free-size query, and
 * 0 under vb_osal means "not supported" (never a measured zero).
 */
#define VB_XR872_OS_OBJECTS     32
#define VB_XR872_OS_MIN_STACK   512u  /* configMINIMAL_STACK_SIZE (128 words) * 4 */
#define VB_XR872_OS_MAX_PRIO    6     /* OS_PRIORITY_REAL_TIME */
#define VB_XR872_OS_QUEUE_ITEM_MAX 256u /* item_size bound of queue_create */

typedef struct vb_xr872_os_object {
    uint8_t kind;
    uint8_t generation;
    bool timer_running;
    uint32_t timer_period;
    uint32_t timer_deadline;
    uint32_t item_size;
    uint32_t queue_depth;
    void (*timer_cb)(void *);
    void *timer_arg;
    union {
        OS_Thread_t task;
        OS_Mutex_t mutex;
        OS_Semaphore_t sem;
        OS_Queue_t queue;
        OS_Timer_t timer;
    } value;
} vb_xr872_os_object_t;

typedef struct vb_xr872_osal {
    vb_xr872_os_object_t object[VB_XR872_OS_OBJECTS];
    /* Scratch buffer for draining a queue on delete without allocating
     * VB_XR872_OS_QUEUE_ITEM_MAX bytes on a minimal-stack caller task. */
    uint8_t queue_drain[VB_XR872_OS_QUEUE_ITEM_MAX];
} vb_xr872_osal_t;

/* Number of live objects per kind (slot usage diagnostics). */
typedef struct vb_xr872_osal_stats {
    uint16_t tasks;
    uint16_t mutexes;
    uint16_t sems;
    uint16_t queues;
    uint16_t timers;
} vb_xr872_osal_stats_t;

void vb_xr872_osal_init(vb_xr872_osal_t *ctx);
void vb_xr872_osal_poll(vb_xr872_osal_t *ctx);
void vb_xr872_osal_stats(const vb_xr872_osal_t *ctx, vb_xr872_osal_stats_t *stats);
/* Bytes left at the task's stack high-water mark; 0 for an invalid handle or
 * when the SDK cannot report it. */
uint32_t vb_xr872_osal_task_stack_min_free(const vb_xr872_osal_t *ctx, int task_id);
const vb_osal_ops_t *vb_xr872_osal_ops(void);
#endif
