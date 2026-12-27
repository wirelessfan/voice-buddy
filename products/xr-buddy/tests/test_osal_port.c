/* test_osal_port.c — host regression of the XR872 OSAL port (port/xr872_osal.c)
 * against a fake of the vendor OS_* layer that mirrors the SDK's return codes
 * and failure modes (tests/fake_sdk_os.c). Covers:
 *   - task/mutex/sem/queue/timer create/use/delete and argument validation
 *   - timeout mapping: 0 -> VB_ERR_BUSY, finite -> VB_ERR_TIMEOUT, forever
 *   - handle generations: a stale handle after delete is rejected even after
 *     the slot has been reused
 *   - 100 create/destroy rounds per kind without leaking a slot
 *   - failing SDK creates give the slot back
 *   - timer coalescing, stop, delete and delete-inside-callback; wrap of the
 *     32-bit millisecond clock
 *   - task delete releases the slot before calling OS_ThreadDelete (the
 *     self-delete path never returns)
 */
#include "xr872_osal.h"
#include "fake_sdk_os.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static vb_xr872_osal_t osal;
static const vb_osal_ops_t *ops;

static unsigned task_calls;
static void task_entry(void *arg) { (void)arg; task_calls++; }

static unsigned timer_calls, timer_other_calls;
static int timer_delete_self = -1;
static vb_xr872_osal_t *timer_osal;
static void timer_cb(void *arg)
{
    (void)arg;
    timer_calls++;
    if (timer_delete_self >= 0) ops->timer_delete(timer_osal, timer_delete_self);
}
static void other_cb(void *arg) { (void)arg; timer_other_calls++; }

static unsigned hook_tasks_seen;
static int hook_calls;
static void counting_hook(OS_Thread_t *thread, void *arg)
{
    vb_xr872_osal_stats_t st;
    (void)thread;
    (void)arg;
    hook_calls++;
    /* the port must already have dropped the slot before OS_ThreadDelete */
    vb_xr872_osal_stats(&osal, &st);
    hook_tasks_seen = st.tasks;
}

static void test_tasks(void)
{
    vb_xr872_osal_stats_t st;
    int id, id2, keep;

    fake_os_reset();
    vb_xr872_osal_init(&osal);
    id = ops->task_create(&osal, task_entry, NULL, "t", 511, 3);
    assert(id == VB_ERR_INVALID_ARG);                       /* below min */
    assert(ops->task_create(&osal, task_entry, NULL, "t", 514, 3) == VB_ERR_INVALID_ARG); /* unaligned */
    assert(ops->task_create(&osal, task_entry, NULL, "t", 1024, -1) == VB_ERR_INVALID_ARG);
    assert(ops->task_create(&osal, task_entry, NULL, "t", 1024, VB_XR872_OS_MAX_PRIO + 1) == VB_ERR_INVALID_ARG);
    assert(ops->task_create(&osal, NULL, NULL, "t", 1024, 3) == VB_ERR_INVALID_ARG);
    assert(ops->task_create(&osal, task_entry, NULL, NULL, 1024, 3) == VB_ERR_INVALID_ARG);
    keep = ops->task_create(&osal, task_entry, NULL, "t", 1024, VB_XR872_OS_MAX_PRIO);
    assert(keep >= 0);
    vb_xr872_osal_stats(&osal, &st);
    assert(st.tasks == 1);
    /* delete releases the port slot before OS_ThreadDelete (self-delete never returns) */
    hook_calls = 0;
    hook_tasks_seen = 99;
    fake_os_thread_delete_hook = counting_hook;
    id = ops->task_create(&osal, task_entry, NULL, "t2", 1024, 3);
    assert(id >= 0);
    ops->task_delete(&osal, id);
    assert(hook_calls == 1 && hook_tasks_seen == 1); /* keep is still live, t2 is not */
    fake_os_thread_delete_hook = NULL;
    vb_xr872_osal_stats(&osal, &st);
    assert(st.tasks == 1);
    /* deleting an already-deleted handle is a no-op */
    ops->task_delete(&osal, id);
    vb_xr872_osal_stats(&osal, &st);
    assert(st.tasks == 1);

    /* SDK failing create returns the slot */
    fake_os_fail_next(FAKE_FAIL_THREAD_CREATE, OS_FAIL);
    assert(ops->task_create(&osal, task_entry, NULL, "t", 1024, 3) == VB_ERR_IO);
    vb_xr872_osal_stats(&osal, &st);
    assert(st.tasks == 1);
    fake_os_fail_next(FAKE_FAIL_THREAD_CREATE, OS_E_NOMEM);
    assert(ops->task_create(&osal, task_entry, NULL, "t", 1024, 3) == VB_ERR_NO_MEM);

    /* a slot that is reused gives a different handle, and the old handle is
     * rejected rather than naming the new task */
    id = ops->task_create(&osal, task_entry, NULL, "a", 1024, 3);
    assert(id >= 0);
    ops->task_delete(&osal, id);
    id2 = ops->task_create(&osal, task_entry, NULL, "b", 1024, 3);
    assert(id2 >= 0 && id2 != id);
    assert(fake_os_live(FAKE_KIND_THREAD) == 2);
    ops->task_delete(&osal, id);   /* stale: must not delete the new task */
    assert(fake_os_live(FAKE_KIND_THREAD) == 2);
    ops->task_delete(&osal, id2);
    assert(fake_os_live(FAKE_KIND_THREAD) == 1);
    /* stack high-water passthrough valid only for a live task */
    fake_os_stack_min_free = 36;
    id = ops->task_create(&osal, task_entry, NULL, "c", 1024, 3);
    assert(vb_xr872_osal_task_stack_min_free(&osal, id) == 36);
    ops->task_delete(&osal, id);
    assert(vb_xr872_osal_task_stack_min_free(&osal, id) == 0);

    ops->task_delete(&osal, keep);
    vb_xr872_osal_stats(&osal, &st);
    assert(st.tasks == 0);
    assert(fake_os_live(FAKE_KIND_THREAD) == 0);
}

static void test_mutex_sem_queue(void)
{
    int m, s, q;
    uint32_t v = 0, got = 0;

    fake_os_reset();
    vb_xr872_osal_init(&osal);

    m = ops->mutex_create(&osal);
    assert(m >= 0);
    assert(ops->mutex_lock(&osal, m, 0) == VB_OK);
    assert(ops->mutex_lock(&osal, m, 0) == VB_ERR_BUSY);
    assert(ops->mutex_lock(&osal, m, 50) == VB_ERR_TIMEOUT);
    /* the SDK reports OS_FAIL for every lock failure: with no deadline left it is
     * an SDK error (VB_ERR_IO), a finite wait is a timeout */
    assert(ops->mutex_lock(&osal, m, OS_WAIT_FOREVER) == VB_ERR_IO);
    ops->mutex_unlock(&osal, m);
    assert(ops->mutex_lock(&osal, m, 50) == VB_OK);
    ops->mutex_unlock(&osal, m);
    ops->mutex_delete(&osal, m);
    assert(ops->mutex_lock(&osal, m, 0) == VB_ERR_INVALID_ARG);
    assert(fake_os_live(FAKE_KIND_MUTEX) == 0);

    assert(ops->sem_create(&osal, 0, 0) == VB_ERR_INVALID_ARG);
    assert(ops->sem_create(&osal, 1, 2) == VB_ERR_INVALID_ARG);
    s = ops->sem_create(&osal, 1, 0);
    assert(s >= 0);
    assert(ops->sem_wait(&osal, s, 0) == VB_ERR_BUSY);
    assert(ops->sem_wait(&osal, s, 10) == VB_ERR_TIMEOUT);
    assert(ops->sem_post(&osal, s) == VB_OK);
    assert(ops->sem_post(&osal, s) == VB_ERR_BUSY);   /* full */
    assert(ops->sem_wait(&osal, s, 0) == VB_OK);
    ops->sem_delete(&osal, s);
    assert(ops->sem_post(&osal, s) == VB_ERR_INVALID_ARG);
    assert(fake_os_live(FAKE_KIND_SEM) == 0);

    assert(ops->queue_create(&osal, 0, 1) == VB_ERR_INVALID_ARG);
    assert(ops->queue_create(&osal, 4, 0) == VB_ERR_INVALID_ARG);
    assert(ops->queue_create(&osal, VB_XR872_OS_QUEUE_ITEM_MAX + 1, 2) == VB_ERR_INVALID_ARG);
    q = ops->queue_create(&osal, 4, 2);
    assert(q >= 0);
    v = 7;
    assert(ops->queue_send(&osal, q, &v, 0) == VB_OK);
    v = 9;
    assert(ops->queue_send(&osal, q, &v, 0) == VB_OK);
    v = 11;
    assert(ops->queue_send(&osal, q, &v, 0) == VB_ERR_BUSY);  /* full */
    assert(ops->queue_send(&osal, q, &v, 10) == VB_ERR_TIMEOUT); /* full, waited */
    assert(ops->queue_recv(&osal, q, &got, 0) == VB_OK && got == 7);
    /* delete of a non-empty queue drains it (the SDK refuses a non-empty queue) */
    ops->queue_delete(&osal, q);
    assert(fake_os_live(FAKE_KIND_QUEUE) == 0);
    assert(ops->queue_recv(&osal, q, &got, 0) == VB_ERR_INVALID_ARG);
}

static void test_timers(void)
{
    int t, t2;

    fake_os_reset();
    vb_xr872_osal_init(&osal);
    timer_osal = &osal;
    timer_calls = timer_other_calls = 0;
    timer_delete_self = -1;

    assert(ops->timer_create(&osal, 0, timer_cb, NULL) == VB_ERR_INVALID_ARG);
    assert(ops->timer_create(&osal, 10, NULL, NULL) == VB_ERR_INVALID_ARG);
    t = ops->timer_create(&osal, 100, timer_cb, NULL);
    assert(t >= 0);
    assert(ops->timer_start(&osal, t) == VB_OK);
    fake_os_set_ticks(50);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 0);
    /* poll at exactly the deadline, and far past it: one callback per poll */
    fake_os_set_ticks(100);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 1);
    fake_os_set_ticks(1000);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 2);
    /* phase kept: next deadline 1100, not 2000 */
    fake_os_set_ticks(1099);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 2);
    fake_os_set_ticks(1100);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 3);
    /* stop prevents further callbacks; restart re-arms from now */
    ops->timer_stop(&osal, t);
    fake_os_set_ticks(5000);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 3);
    ops->timer_start(&osal, t);
    fake_os_set_ticks(5099);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 3);
    fake_os_set_ticks(5100);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 4);

    /* delete from inside the callback: no later poll runs it */
    timer_delete_self = t;
    fake_os_set_ticks(5200);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 5);
    timer_delete_self = -1;
    fake_os_set_ticks(9000);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 5);
    assert(ops->timer_start(&osal, t) == VB_ERR_INVALID_ARG);

    /* a stopped timer still exists until deleted */
    t2 = ops->timer_create(&osal, 25, other_cb, NULL);
    assert(t2 >= 0);
    ops->timer_stop(&osal, t2);
    fake_os_set_ticks(20000);
    vb_xr872_osal_poll(&osal);
    assert(timer_other_calls == 0);
    ops->timer_delete(&osal, t2);

    /* 32-bit millisecond clock wrap (2^32 ms ~ 49.7 days). OS_TickRateHz is
     * 1000 here, so ticks == milliseconds. */
    fake_os_reset();
    vb_xr872_osal_init(&osal);
    timer_calls = 0;
    fake_os_set_ticks(0xFFFFFF00u);
    t = ops->timer_create(&osal, 200, timer_cb, NULL);
    assert(t >= 0 && ops->timer_start(&osal, t) == VB_OK); /* deadline 0xFFFFFFC8 */
    fake_os_set_ticks(0xFFFFFFC7u);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 0);
    fake_os_set_ticks(0xFFFFFFC8u);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 1);                              /* next deadline 0x90 (past the wrap) */
    fake_os_set_ticks(0xFFFFFFF0u);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 1);                              /* 72 ms before the wrapped deadline */
    fake_os_set_ticks(0x89u);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 1);
    fake_os_set_ticks(0x90u);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 2);                              /* deadline 0x90+200 = 0x158 */
    fake_os_set_ticks(0x262u);                             /* 266 ms late: 2 periods coalesce, next 0x2E8 */
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 3);
    fake_os_set_ticks(0x2E7u);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 3);
    fake_os_set_ticks(0x2E8u);
    vb_xr872_osal_poll(&osal);
    assert(timer_calls == 4);
    ops->timer_delete(&osal, t);
}

static void test_leaks_and_failures(void)
{
    vb_xr872_osal_stats_t st;
    int i, ids[VB_XR872_OS_OBJECTS];
    int fill;

    fake_os_reset();
    vb_xr872_osal_init(&osal);

    for (i = 0; i < 100; ++i) {
        int m = ops->mutex_create(&osal);
        int s = ops->sem_create(&osal, 1, 0);
        int q = ops->queue_create(&osal, 4, 2);
        int t = ops->timer_create(&osal, 10, other_cb, NULL);
        int k = ops->task_create(&osal, task_entry, NULL, "x", 512, 0);
        assert(m >= 0 && s >= 0 && q >= 0 && t >= 0 && k >= 0);
        ops->mutex_delete(&osal, m);
        ops->sem_delete(&osal, s);
        ops->queue_delete(&osal, q);
        ops->timer_delete(&osal, t);
        ops->task_delete(&osal, k);
    }
    vb_xr872_osal_stats(&osal, &st);
    assert(st.tasks == 0 && st.mutexes == 0 && st.sems == 0 && st.queues == 0 && st.timers == 0);
    assert(fake_os_live(FAKE_KIND_THREAD) == 0 && fake_os_live(FAKE_KIND_MUTEX) == 0 &&
           fake_os_live(FAKE_KIND_SEM) == 0 && fake_os_live(FAKE_KIND_QUEUE) == 0);

    /* the table fills up and reports VB_ERR_NO_MEM; freeing one slot allows one more */
    fill = 0;
    for (i = 0; i < VB_XR872_OS_OBJECTS + 4; ++i) {
        int m = ops->mutex_create(&osal);
        if (m < 0) { assert(m == VB_ERR_NO_MEM); break; }
        ids[fill++] = m;
    }
    assert(fill == VB_XR872_OS_OBJECTS);
    ops->mutex_delete(&osal, ids[0]);
    ids[0] = ops->mutex_create(&osal);
    assert(ids[0] >= 0);
    for (i = 0; i < fill; ++i) ops->mutex_delete(&osal, ids[i]);

    /* failing creates of every kind do not leak a slot */
    fake_os_fail_next(FAKE_FAIL_MUTEX_CREATE, OS_FAIL);
    assert(ops->mutex_create(&osal) == VB_ERR_NO_MEM);
    fake_os_fail_next(FAKE_FAIL_SEM_CREATE, OS_FAIL);
    assert(ops->sem_create(&osal, 1, 0) == VB_ERR_NO_MEM);
    fake_os_fail_next(FAKE_FAIL_QUEUE_CREATE, OS_FAIL);
    assert(ops->queue_create(&osal, 4, 2) == VB_ERR_NO_MEM);
    vb_xr872_osal_stats(&osal, &st);
    assert(st.mutexes == 0 && st.sems == 0 && st.queues == 0);

    /* heap free bytes is "unsupported" (0), millis/sleep travel through OS_GetTicks/OS_MSleep */
    assert(ops->heap_free_bytes(&osal) == 0);
    fake_os_set_ticks(3);
    assert(ops->millis(&osal) == 3);
    ops->sleep_ms(&osal, 20);
    assert(ops->millis(&osal) == 23);
}

int main(void)
{
    ops = vb_xr872_osal_ops();
    vb_xr872_osal_init(&osal);

    test_tasks();
    test_mutex_sem_queue();
    test_timers();
    test_leaks_and_failures();

    puts("PASS: XR872 OSAL port (args, timeouts, stale handles, 100 rounds, timers, wrap, failures)");
    return 0;
}
