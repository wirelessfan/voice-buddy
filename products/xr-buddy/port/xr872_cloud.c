/* xr872_cloud.c — vb_cloud_ops_t on the XR872 network port (see xr872_cloud.h).
 *
 * Threading:
 *   - application task: connect/send/ping/disconnect/upload_audio/cancel_audio
 *     (all short; upload_audio only queues and wakes the worker)
 *   - cloud worker: vb_cloud_client_process() runs one HTTP(S) request and
 *     calls done_cb exactly once. A wake semaphore (max 1) is released by
 *     upload_audio/cancel/disconnect; the worker drains it on each loop pass.
 *   - the client lock protects job state between the two tasks; the worker
 *     never holds it during network I/O (cancel only sets a flag that the
 *     transport checks between ~100 ms slices).
 */
#include "xr872_cloud.h"

#include <string.h>

static uint32_t cloud_millis(void *ctx)
{
    (void)ctx;
    return (uint32_t)((uint64_t)OS_GetTicks() * 1000u / OS_TickRateHz);
}

static void cloud_lock(void *ctx)
{
    vb_xr872_cloud_t *c = ctx;
    OS_MutexLock(&c->lock, OS_WAIT_FOREVER);
}

static void cloud_unlock(void *ctx)
{
    vb_xr872_cloud_t *c = ctx;
    OS_MutexUnlock(&c->lock);
}

static void cloud_wake(void *ctx)
{
    vb_xr872_cloud_t *c = ctx;
    (void)OS_SemaphoreRelease(&c->wake); /* max 1: an already pending wake is fine */
}

static void cloud_sleep(void *ctx, uint32_t ms)
{
    (void)ctx;
    OS_MSleep(ms > 0u ? ms : 1u);
}

static const vb_cloud_client_ops_t g_client_ops = {
    cloud_lock, cloud_unlock, cloud_wake, cloud_sleep
};

/* Abort hook for the TLS transport: stop its blocking BIO waits within one
 * 100 ms slice once the client's upload slot is canceled/disconnected. */
static int cloud_should_stop(void *ctx)
{
    vb_xr872_cloud_t *c = ctx;
    return c->stop || c->client.job_cancel != 0u;
}

static void cloud_worker(void *arg)
{
    vb_xr872_cloud_t *c = arg;

    while (!c->stop) {
        if (OS_SemaphoreWait(&c->wake, 100) == OS_OK) {
            /* drain: any queued/queued-canceled job is handled by process() */
            while (!c->stop && vb_cloud_client_process(&c->client) == VB_OK) { }
        }
    }
    c->worker_exited = true;
    OS_ThreadDelete(NULL);
}

int vb_xr872_cloud_init(vb_xr872_cloud_t *cloud,
                        const vb_net_ops_t *net, void *net_ctx,
                        const char *token, const char *ca_pem, uint32_t ca_len,
                        const char *server_name, uint32_t timeout_ms)
{
    int rc;

    if (cloud == NULL || net == NULL || net->tcp_connect == NULL ||
        net->tcp_send == NULL || net->tcp_recv == NULL || net->tcp_close == NULL)
        return VB_ERR_INVALID_ARG;
    memset(cloud, 0, sizeof(*cloud));
    cloud->net = net;
    cloud->net_ctx = net_ctx;
    cloud->ca_pem = ca_pem;
    cloud->ca_len = ca_len;
    cloud->timeout_ms = timeout_ms != 0u ? timeout_ms : VB_XR872_CLOUD_TIMEOUT_MS;
    if (server_name != NULL) {
        if (strlen(server_name) >= sizeof(cloud->server_name)) return VB_ERR_INVALID_ARG;
        strcpy(cloud->server_name, server_name);
    }
    vb_xr872_tls_transport_init(&cloud->tls, net, net_ctx);
    cloud->tls.millis = cloud_millis;
    cloud->tls.millis_ctx = cloud;
    cloud->tls.should_stop = cloud_should_stop;
    cloud->tls.stop_ctx = cloud;
    if (ca_pem != NULL && ca_len > 0u) {
        rc = vb_xr872_tls_set_ca(&cloud->tls, server_name, ca_pem, ca_len);
        if (rc != VB_OK) return rc;
    }
    rc = vb_cloud_client_init(&cloud->client, vb_xr872_tls_transport_ops(), &cloud->tls,
                              token, cloud->timeout_ms, cloud_millis, cloud,
                              &g_client_ops, cloud, 0u);
    if (rc != VB_OK) return rc;
    if (OS_MutexCreate(&cloud->lock) != OS_OK) return VB_ERR_NO_MEM;
    if (OS_SemaphoreCreate(&cloud->wake, 0, 1) != OS_OK) {
        OS_MutexDelete(&cloud->lock);
        return VB_ERR_NO_MEM;
    }
    cloud->initialized = true;
    return VB_OK;
}

static int ensure_worker(vb_xr872_cloud_t *c)
{
    if (c->started) return VB_OK;
    c->stop = false;
    c->worker_exited = false;
    if (OS_ThreadCreate(&c->worker, "vb_cloud", cloud_worker, c,
                        VB_XR872_CLOUD_WORKER_PRIO, VB_XR872_CLOUD_WORKER_STACK) != OS_OK)
        return VB_ERR_NO_MEM;
    c->started = true;
    return VB_OK;
}

static int ops_connect(void *ctx, const vb_cloud_cfg_t *cfg,
                       void (*on_message)(void *ctx, vb_event_t ev, const void *data),
                       void *event_ctx)
{
    vb_xr872_cloud_t *c = ctx;
    int rc;

    if (c == NULL || !c->initialized || cfg == NULL) return VB_ERR_INVALID_ARG;
    if (cfg->gateway_url == NULL || strlen(cfg->gateway_url) >= sizeof(c->url))
        return VB_ERR_INVALID_ARG;
    rc = ensure_worker(c);
    if (rc != VB_OK) return rc;
    rc = vb_cloud_client_connect(&c->client, cfg, on_message, event_ctx);
    if (rc == VB_OK) {
        /* keep the current token: vb_cloud_client_connect re-reads client.token */
        strcpy(c->url, cfg->gateway_url);
    }
    return rc;
}

static int ops_send(void *ctx, const char *json, uint16_t len)
{
    vb_xr872_cloud_t *c = ctx;
    if (c == NULL || !c->initialized) return VB_ERR_INVALID_ARG;
    return vb_cloud_client_send(&c->client, json, len);
}

static int ops_ping(void *ctx)
{
    vb_xr872_cloud_t *c = ctx;
    if (c == NULL || !c->initialized) return VB_ERR_INVALID_ARG;
    return vb_cloud_client_ping(&c->client);
}

static void ops_disconnect(void *ctx)
{
    vb_xr872_cloud_t *c = ctx;
    if (c == NULL || !c->initialized) return;
    vb_cloud_client_disconnect(&c->client);
    (void)OS_SemaphoreRelease(&c->wake);
}

static int ops_upload_audio(void *ctx, const vb_cloud_audio_meta_t *meta,
                            const vb_cloud_audio_source_t *source,
                            vb_cloud_audio_done_cb done_cb, void *event_ctx)
{
    vb_xr872_cloud_t *c = ctx;
    int rc;

    if (c == NULL || !c->initialized) return VB_ERR_INVALID_ARG;
    rc = ensure_worker(c);
    if (rc != VB_OK) return rc;
    return vb_cloud_client_upload(&c->client, meta, source, done_cb, event_ctx);
}

static int ops_cancel_audio(void *ctx)
{
    vb_xr872_cloud_t *c = ctx;
    if (c == NULL || !c->initialized) return VB_ERR_INVALID_ARG;
    return vb_cloud_client_cancel(&c->client);
}

static const vb_cloud_ops_t g_cloud_ops = {
    ops_connect, ops_send, ops_ping, ops_disconnect, ops_upload_audio, ops_cancel_audio
};

const vb_cloud_ops_t *vb_xr872_cloud_ops(void)
{
    return &g_cloud_ops;
}

void vb_xr872_cloud_deinit(vb_xr872_cloud_t *cloud)
{
    uint32_t waited;

    if (cloud == NULL || !cloud->initialized) return;
    if (cloud->started) {
        cloud->stop = true;
        vb_cloud_client_disconnect(&cloud->client);
        (void)OS_SemaphoreRelease(&cloud->wake);
        for (waited = 0; waited < 500u && !cloud->worker_exited; waited += 5u)
            OS_MSleep(5);
        if (!cloud->worker_exited) {
            OS_ThreadDelete(&cloud->worker);
            cloud->worker_exited = true;
        }
        OS_ThreadSetInvalid(&cloud->worker);
        cloud->started = false;
    }
    vb_xr872_tls_transport_deinit(&cloud->tls);
    OS_SemaphoreDelete(&cloud->wake);
    OS_MutexDelete(&cloud->lock);
    cloud->initialized = false;
}

void vb_xr872_cloud_stats(const vb_xr872_cloud_t *cloud,
                          vb_xr872_cloud_stats_t *stats)
{
    vb_cloud_client_stats_t cs;

    if (stats == NULL) return;
    memset(stats, 0, sizeof(*stats));
    if (cloud == NULL) return;
    vb_cloud_client_stats(&cloud->client, &cs);
    stats->uploads = cs.uploads;
    stats->completed_ok = cs.completed_ok;
    stats->completed_http = cs.completed_http;
    stats->completed_fail = cs.completed_fail;
    stats->canceled = cs.canceled;
    stats->retries = cs.retries;
}

int vb_xr872_cloud_busy(const vb_xr872_cloud_t *cloud)
{
    if (cloud == NULL || !cloud->initialized) return 0;
    return vb_cloud_client_busy(&((vb_xr872_cloud_t *)cloud)->client);
}

uint32_t vb_xr872_cloud_worker_stack_min_free(const vb_xr872_cloud_t *cloud)
{
    if (cloud == NULL || !cloud->started) return 0u;
    return OS_ThreadGetStackMinFreeSize(&((vb_xr872_cloud_t *)cloud)->worker);
}
