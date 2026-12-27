/* fake_sdk_os.h — controls of the host fake of the xradio SDK OS_* layer.
 *
 * The fake keeps the same observable semantics the XR872 port relies on:
 * OS_MutexLock / OS_QueueSend / OS_QueueReceive report plain OS_FAIL on
 * timeout, OS_SemaphoreWait reports OS_E_TIMEOUT, OS_QueueDelete refuses a
 * non-empty queue. Tests advance the tick counter by hand.
 */
#ifndef VB_TEST_FAKE_SDK_OS_H
#define VB_TEST_FAKE_SDK_OS_H

#include <stdint.h>
#include "kernel/os/os.h"

typedef enum fake_os_kind {
    FAKE_KIND_THREAD = 1,
    FAKE_KIND_MUTEX,
    FAKE_KIND_SEM,
    FAKE_KIND_QUEUE
} fake_os_kind_t;

typedef enum fake_os_fail {
    FAKE_FAIL_NONE = 0,
    FAKE_FAIL_THREAD_CREATE,
    FAKE_FAIL_MUTEX_CREATE,
    FAKE_FAIL_SEM_CREATE,
    FAKE_FAIL_QUEUE_CREATE
} fake_os_fail_t;

void fake_os_reset(void);
void fake_os_set_ticks(uint32_t ticks);
void fake_os_advance(uint32_t ms);
/* one-shot: the next matching create returns this status instead of succeeding */
void fake_os_fail_next(fake_os_fail_t what, OS_Status rc);
int fake_os_live(fake_os_kind_t kind);
/* thread delete hook: called inside OS_ThreadDelete before the object is freed;
 * used to observe whether the port released its slot before deleting. */
extern void (*fake_os_thread_delete_hook)(OS_Thread_t *thread, void *arg);
extern void *fake_os_thread_delete_hook_arg;
/* stack high-water value returned by OS_ThreadGetStackMinFreeSize */
extern uint32_t fake_os_stack_min_free;
/* number of OS_SemaphoreRelease calls made while a fake ISR context was entered */
extern int fake_os_in_isr;
void fake_os_enter_isr(int on);

#endif /* VB_TEST_FAKE_SDK_OS_H */
