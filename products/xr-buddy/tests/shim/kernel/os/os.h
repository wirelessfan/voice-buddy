/* Host shim of the xradio SDK kernel/os/os.h for the OSAL port tests.
 *
 * Declares the same types and calls the XR872 port uses, backed by
 * tests/fake_sdk_os.c (a controllable in-process fake with failure
 * injection). Never used by firmware builds: the real SDK is on the include
 * path there and this shim is only added by tests/Makefile.
 */
#ifndef VB_TEST_SHIM_KERNEL_OS_H
#define VB_TEST_SHIM_KERNEL_OS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_PRIORITY_IDLE = 0,
    OS_PRIORITY_LOW = 1,
    OS_PRIORITY_BELOW_NORMAL = 2,
    OS_PRIORITY_NORMAL = 3,
    OS_PRIORITY_ABOVE_NORMAL = 4,
    OS_PRIORITY_HIGH = 5,
    OS_PRIORITY_REAL_TIME = 6
} OS_Priority;

typedef enum {
    OS_OK = 0,
    OS_FAIL = -1,
    OS_E_NOMEM = -2,
    OS_E_PARAM = -3,
    OS_E_TIMEOUT = -4,
    OS_E_ISR = -5
} OS_Status;

typedef void *OS_Handle_t;
typedef uint32_t OS_Time_t;
#define OS_INVALID_HANDLE NULL
#define OS_WAIT_FOREVER 0xffffffffU

typedef struct OS_Thread { OS_Handle_t handle; } OS_Thread_t;
typedef struct OS_Mutex { OS_Handle_t handle; } OS_Mutex_t;
typedef struct OS_Semaphore { OS_Handle_t handle; } OS_Semaphore_t;
typedef struct OS_Queue { OS_Handle_t handle; } OS_Queue_t;
typedef struct OS_Timer { OS_Handle_t handle; } OS_Timer_t;

typedef void (*OS_ThreadEntry_t)(void *);

extern uint32_t OS_TickRateHz;
OS_Time_t OS_GetTicks(void);
void OS_MSleep(OS_Time_t msec);

OS_Status OS_ThreadCreate(OS_Thread_t *thread, const char *name,
                          OS_ThreadEntry_t entry, void *arg,
                          OS_Priority priority, uint32_t stackSize);
OS_Status OS_ThreadDelete(OS_Thread_t *thread);
uint32_t OS_ThreadGetStackMinFreeSize(OS_Thread_t *thread);
void OS_ThreadSuspendScheduler(void);
void OS_ThreadResumeScheduler(void);

OS_Status OS_MutexCreate(OS_Mutex_t *mutex);
OS_Status OS_MutexDelete(OS_Mutex_t *mutex);
OS_Status OS_MutexLock(OS_Mutex_t *mutex, OS_Time_t waitMS);
OS_Status OS_MutexUnlock(OS_Mutex_t *mutex);

OS_Status OS_SemaphoreCreate(OS_Semaphore_t *sem, uint32_t initCount, uint32_t maxCount);
OS_Status OS_SemaphoreDelete(OS_Semaphore_t *sem);
OS_Status OS_SemaphoreWait(OS_Semaphore_t *sem, OS_Time_t waitMS);
OS_Status OS_SemaphoreRelease(OS_Semaphore_t *sem);

OS_Status OS_QueueCreate(OS_Queue_t *queue, uint32_t queueLen, uint32_t itemSize);
OS_Status OS_QueueDelete(OS_Queue_t *queue);
OS_Status OS_QueueSend(OS_Queue_t *queue, const void *item, OS_Time_t waitMS);
OS_Status OS_QueueReceive(OS_Queue_t *queue, void *item, OS_Time_t waitMS);

#ifdef __cplusplus
}
#endif

#endif /* VB_TEST_SHIM_KERNEL_OS_H */
