/*
 * qtest_osal.c — XR872 OSAL port on the real SDK FreeRTOS primitives (guest).
 *
 * Runs in the main task after platform_init(), alongside the other qtest
 * checks. Exercises port/xr872_osal.c end to end on the scheduler that the
 * product uses: task create/self-delete, mutex lock/timeout, semaphore post/wait,
 * queue send/recv, software timers pumped by vb_xr872_osal_poll(), 100 rounds of
 * create/delete per kind without leaking a slot, and the stale-handle rule.
 *
 * Context: main thread (owner task for the polled timers). Timer callbacks run
 * in that same task from vb_xr872_osal_poll(); none of them blocks.
 * Failure semantics: returns 0 when every check passed, -1 otherwise.
 */
#include <stdio.h>
#include <string.h>

#include "kernel/os/os.h"
#include "xr872_osal.h"
#include "qtest.h"

static vb_xr872_osal_t osal;
static const vb_osal_ops_t *ops;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("[qtest] osal: FAIL %s (line %d)\n", #cond, __LINE__);      \
            return -1;                                                         \
        }                                                                      \
    } while (0)

/* ---- task: create a child that signals readiness, waits for a go, deletes itself ---- */
static int child_id;
static volatile unsigned child_started, child_finished;
static int child_sem = -1;

static void child_entry(void *arg)
{
    (void)arg;
    child_started++;
    /* wait until the main task has recorded child_id, then self-delete through
     * the port (the slot is released before OS_ThreadDelete, which never returns) */
    (void)ops->sem_wait(&osal, child_sem, OS_WAIT_FOREVER);
    child_finished++;
    ops->task_delete(&osal, child_id);
    for (;;) OS_MSleep(1000); /* not reached: self-delete never returns */
}

static int check_task(void)
{
    vb_xr872_osal_stats_t st;
    uint32_t start;

    child_sem = ops->sem_create(&osal, 1, 0);
    CHECK(child_sem >= 0);
    child_started = child_finished = 0;
    child_id = ops->task_create(&osal, child_entry, NULL, "osal_child", 1024, 3);
    CHECK(child_id >= 0);
    start = ops->millis(&osal);
    while (!child_started && ops->millis(&osal) - start < 2000) OS_MSleep(5);
    CHECK(child_started == 1);
    CHECK(ops->sem_post(&osal, child_sem) == VB_OK);
    while (!child_finished && ops->millis(&osal) - start < 2000) OS_MSleep(5);
    CHECK(child_finished == 1);
    OS_MSleep(20); /* let the self-delete finish on the child task */
    vb_xr872_osal_stats(&osal, &st);
    CHECK(st.tasks == 0);
    ops->task_delete(&osal, child_id); /* stale handle: no-op */
    vb_xr872_osal_stats(&osal, &st);
    CHECK(st.tasks == 0);
    ops->sem_delete(&osal, child_sem);
    child_sem = -1;
    return 0;
}

/* ---- mutex / semaphore / queue on real primitives ---- */
static int check_sync(void)
{
    int m, s, q;
    uint32_t v = 0, got = 0;

    m = ops->mutex_create(&osal);
    CHECK(m >= 0);
    CHECK(ops->mutex_lock(&osal, m, 0) == VB_OK);
    CHECK(ops->mutex_lock(&osal, m, 0) == VB_ERR_BUSY);
    CHECK(ops->mutex_lock(&osal, m, 10) == VB_ERR_TIMEOUT);
    ops->mutex_unlock(&osal, m);
    ops->mutex_delete(&osal, m);
    CHECK(ops->mutex_lock(&osal, m, 0) == VB_ERR_INVALID_ARG);

    s = ops->sem_create(&osal, 2, 0);
    CHECK(s >= 0);
    CHECK(ops->sem_wait(&osal, s, 0) == VB_ERR_BUSY);
    CHECK(ops->sem_wait(&osal, s, 5) == VB_ERR_TIMEOUT);
    CHECK(ops->sem_post(&osal, s) == VB_OK);
    CHECK(ops->sem_post(&osal, s) == VB_OK);
    CHECK(ops->sem_post(&osal, s) == VB_ERR_BUSY); /* max reached */
    CHECK(ops->sem_wait(&osal, s, 0) == VB_OK);
    CHECK(ops->sem_wait(&osal, s, 0) == VB_OK);
    ops->sem_delete(&osal, s);

    q = ops->queue_create(&osal, 4, 2);
    CHECK(q >= 0);
    v = 11;
    CHECK(ops->queue_send(&osal, q, &v, 0) == VB_OK);
    v = 22;
    CHECK(ops->queue_send(&osal, q, &v, 0) == VB_OK);
    CHECK(ops->queue_send(&osal, q, &v, 0) == VB_ERR_BUSY);
    CHECK(ops->queue_recv(&osal, q, &got, 0) == VB_OK && got == 11);
    CHECK(ops->queue_recv(&osal, q, &got, 0) == VB_OK && got == 22);
    CHECK(ops->queue_recv(&osal, q, &got, 0) == VB_ERR_BUSY);
    v = 33;
    CHECK(ops->queue_send(&osal, q, &v, 0) == VB_OK);
    ops->queue_delete(&osal, q); /* discard the queued item and delete */
    CHECK(ops->queue_send(&osal, q, &v, 0) == VB_ERR_INVALID_ARG);
    return 0;
}

/* ---- timers: period, stop, delete inside callback ---- */
static volatile unsigned t_fired, t_self_fired;
static int t_self = -1;

static void timer_cb(void *arg)
{
    (void)arg;
    t_fired++;
}

static void timer_self_cb(void *arg)
{
    (void)arg;
    t_self_fired++;
    ops->timer_delete(&osal, t_self);
}

static int check_timers(void)
{
    int t;
    uint32_t start;

    t_fired = 0;
    t = ops->timer_create(&osal, 20, timer_cb, NULL);
    CHECK(t >= 0);
    CHECK(ops->timer_start(&osal, t) == VB_OK);
    start = ops->millis(&osal);
    while (ops->millis(&osal) - start < 105) {
        vb_xr872_osal_poll(&osal);
        ops->sleep_ms(&osal, 5);
    }
    CHECK(t_fired >= 3 && t_fired <= 7);
    ops->timer_stop(&osal, t);
    {
        unsigned n = t_fired;
        start = ops->millis(&osal);
        while (ops->millis(&osal) - start < 50) {
            vb_xr872_osal_poll(&osal);
            ops->sleep_ms(&osal, 5);
        }
        CHECK(t_fired == n); /* stopped timer does not fire */
    }
    ops->timer_delete(&osal, t);
    CHECK(ops->timer_start(&osal, t) == VB_ERR_INVALID_ARG);

    /* a timer that deletes itself inside its callback stops firing */
    t_self_fired = 0;
    t_self = ops->timer_create(&osal, 10, timer_self_cb, NULL);
    CHECK(t_self >= 0 && ops->timer_start(&osal, t_self) == VB_OK);
    start = ops->millis(&osal);
    while (ops->millis(&osal) - start < 80) {
        vb_xr872_osal_poll(&osal);
        ops->sleep_ms(&osal, 5);
    }
    CHECK(t_self_fired == 1);
    return 0;
}

/* ---- 100 create/delete rounds per kind: no slot leaks, real objects freed ---- */
static int check_churn(void)
{
    vb_xr872_osal_stats_t st;
    int i;

    for (i = 0; i < 100; ++i) {
        int m = ops->mutex_create(&osal);
        int s = ops->sem_create(&osal, 1, 1);
        int q = ops->queue_create(&osal, 4, 2);
        int t = ops->timer_create(&osal, 5, timer_cb, NULL);
        CHECK(m >= 0 && s >= 0 && q >= 0 && t >= 0);
        CHECK(ops->mutex_lock(&osal, m, 0) == VB_OK);
        ops->mutex_unlock(&osal, m);
        CHECK(ops->sem_wait(&osal, s, 0) == VB_OK);
        CHECK(ops->sem_post(&osal, s) == VB_OK);
        ops->mutex_delete(&osal, m);
        ops->sem_delete(&osal, s);
        ops->queue_delete(&osal, q);
        ops->timer_delete(&osal, t);
    }
    vb_xr872_osal_stats(&osal, &st);
    CHECK(st.tasks == 0 && st.mutexes == 0 && st.sems == 0 && st.queues == 0 && st.timers == 0);
    return 0;
}

int vb_qtest_osal_run(void)
{
    int rc = 0;

    printf("[qtest] osal: tick rate %u Hz, heap_free=%u (0 = not supported)\n",
           (unsigned)OS_TickRateHz, (unsigned)vb_xr872_osal_ops()->heap_free_bytes(&osal));
    if (rc == 0) rc = check_task();
    if (rc == 0) rc = check_sync();
    if (rc == 0) rc = check_timers();
    if (rc == 0) rc = check_churn();
    printf("[qtest] osal %s\n", rc == 0 ? "ok" : "FAILED");
    return rc;
}

/* Called from main() once, after platform_init(), before vb_qtest_run(). */
void vb_qtest_osal_setup(void)
{
    ops = vb_xr872_osal_ops();
    vb_xr872_osal_init(&osal);
}
