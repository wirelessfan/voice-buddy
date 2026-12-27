#ifndef VB_XR872_OSAL_H
#define VB_XR872_OSAL_H
#include "vb_osal.h"
#include "kernel/os/os.h"

/* Fixed handle table. Initialize before registration. One context per firmware;
 * it must outlive all objects. Delete only after users have stopped. OS threads
 * must not return from their entry function (SDK/FreeRTOS requirement).
 */
#define VB_XR872_OS_OBJECTS 32
typedef struct vb_xr872_os_object {
    uint8_t kind;
    bool timer_running;
    uint32_t timer_period;
    uint32_t timer_deadline;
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
} vb_xr872_osal_t;
void vb_xr872_osal_init(vb_xr872_osal_t *ctx);
/* Software timers are driven by the real RTOS monotonic clock and pumped on
 * one designated owner task. Create/start/stop/delete timers on that task too.
 * Delayed periods coalesce. No FreeRTOS daemon callback can outlive deletion
 * or reenter a public state machine from a second task. */
void vb_xr872_osal_poll(vb_xr872_osal_t *ctx);
const vb_osal_ops_t *vb_xr872_osal_ops(void);
#endif
