/* vb_cloud_client.c — shared gateway client state machine (see vb_cloud_client.h). */
#include "vb_cloud_client.h"
#include "vb_cloud_proto.h"

#include <string.h>

static void lock(vb_cloud_client_t *c)
{
    if (c->ops != NULL && c->ops->lock != NULL) c->ops->lock(c->ops_ctx);
}

static void unlock(vb_cloud_client_t *c)
{
    if (c->ops != NULL && c->ops->unlock != NULL) c->ops->unlock(c->ops_ctx);
}

static void wake(vb_cloud_client_t *c)
{
    if (c->ops != NULL && c->ops->wake != NULL) c->ops->wake(c->ops_ctx);
}

static int job_active(const vb_cloud_client_t *c)
{
    return c->job_state != VB_CLOUD_JOB_IDLE || c->sync_busy != 0u;
}

static int stop_flag(void *ctx)
{
    vb_cloud_client_t *c = ctx;
    return c->job_cancel != 0u;
}

int vb_cloud_client_init(vb_cloud_client_t *client,
                         const vb_http_transport_t *transport, void *transport_ctx,
                         const char *token, uint32_t timeout_ms,
                         uint32_t (*millis)(void *ctx), void *millis_ctx,
                         const vb_cloud_client_ops_t *ops, void *ops_ctx,
                         uint32_t retry_backoff_ms)
{
    size_t tok_len;

    if (client == NULL || transport == NULL || transport->open == NULL ||
        transport->write == NULL || transport->read == NULL ||
        transport->close == NULL || timeout_ms == 0u)
        return VB_ERR_INVALID_ARG;
    tok_len = token != NULL ? strlen(token) : 0u;
    if (tok_len >= sizeof(client->token)) return VB_ERR_INVALID_ARG;
    memset(client, 0, sizeof(*client));
    client->transport = transport;
    client->transport_ctx = transport_ctx;
    if (tok_len > 0u) memcpy(client->token, token, tok_len + 1u);
    client->timeout_ms = timeout_ms;
    client->millis = millis;
    client->millis_ctx = millis_ctx;
    client->ops = ops;
    client->ops_ctx = ops_ctx;
    client->retry_backoff_ms = retry_backoff_ms != 0u ? retry_backoff_ms : 500u;
    client->http.transport = transport;
    client->http.transport_ctx = transport_ctx;
    client->http.timeout_ms = timeout_ms;
    client->http.millis = millis;
    client->http.time_ctx = millis_ctx;
    client->http.should_stop = stop_flag;
    client->http.stop_ctx = client;
    client->job_state = VB_CLOUD_JOB_IDLE;
    return VB_OK;
}

int vb_cloud_client_connect(vb_cloud_client_t *client, const vb_cloud_cfg_t *cfg,
                            void (*on_message)(void *ctx, vb_event_t ev, const void *data),
                            void *event_ctx)
{
    vb_cloud_http_t *h;
    size_t dev_len;
    int rc = VB_OK;

    if (client == NULL || cfg == NULL || cfg->gateway_url == NULL ||
        cfg->device_id == NULL) return VB_ERR_INVALID_ARG;
    dev_len = strlen(cfg->device_id);
    if (dev_len == 0u || dev_len > VB_CLOUD_DEVICE_ID_MAX) return VB_ERR_INVALID_ARG;
    lock(client);
    if (job_active(client)) {
        unlock(client);
        return VB_ERR_BUSY;
    }
    h = &client->http;
    /* vb_cloud_http_init validates the URL and fills host/port/tls/prefix */
    if (vb_cloud_http_init(h, client->transport, client->transport_ctx,
                           cfg->gateway_url, cfg->device_id, NULL,
                           client->timeout_ms) != VB_OK) {
        rc = VB_ERR_INVALID_ARG;
    } else {
        /* re-bind the abort hook and token lost by vb_cloud_http_init's memset */
        h->millis = client->millis;
        h->time_ctx = client->millis_ctx;
        h->should_stop = stop_flag;
        h->stop_ctx = client;
        if (client->token[0] != '\0')
            memcpy(h->token, client->token, strlen(client->token) + 1u);
        client->on_message = on_message;
        client->event_ctx = event_ctx;
        client->connected = 1u;
    }
    unlock(client);
    return rc;
}

int vb_cloud_client_send(vb_cloud_client_t *client, const char *json, uint16_t len)
{
    uint16_t resp_len = 0u, status = 0u;
    vb_cloud_chat_result_t result;
    void (*on_message)(void *ctx, vb_event_t ev, const void *data);
    void *event_ctx;
    int rc;

    if (client == NULL || json == NULL || len == 0u) return VB_ERR_INVALID_ARG;
    lock(client);
    if (job_active(client)) {
        unlock(client);
        return VB_ERR_BUSY;
    }
    if (!client->connected) {
        unlock(client);
        return VB_ERR_NOT_READY;
    }
    client->sync_busy = 1u;
    on_message = client->on_message;
    event_ctx = client->event_ctx;
    unlock(client);

    rc = vb_cloud_http_chat(&client->http, json, len, client->resp,
                            (uint16_t)sizeof(client->resp), &resp_len, &status);
    if (rc == VB_OK) {
        lock(client);
        client->stats.chats++;
        unlock(client);
        if (status != 200u) {
            rc = VB_ERR_CLOUD_HTTP(status);
        } else if (vb_cloud_chat_parse_result(client->resp, resp_len, &result) != VB_OK) {
            rc = VB_ERR_IO;
        } else if (on_message != NULL && event_ctx != NULL) {
            on_message(event_ctx, VB_EVENT_CLOUD_MESSAGE, client->resp);
        }
    }
    lock(client);
    client->sync_busy = 0u;
    unlock(client);
    return rc;
}

int vb_cloud_client_ping(vb_cloud_client_t *client)
{
    const char *json = "{\"version\":1,\"type\":\"ping\"}";
    uint16_t resp_len = 0u, status = 0u;
    int rc;

    if (client == NULL) return VB_ERR_INVALID_ARG;
    lock(client);
    if (job_active(client)) {
        unlock(client);
        return VB_ERR_BUSY;
    }
    if (!client->connected) {
        unlock(client);
        return VB_ERR_NOT_READY;
    }
    client->sync_busy = 1u;
    unlock(client);

    rc = vb_cloud_http_chat(&client->http, json, (uint16_t)strlen(json),
                            client->resp, (uint16_t)sizeof(client->resp),
                            &resp_len, &status);
    lock(client);
    if (rc == VB_OK) client->stats.pings++;
    client->sync_busy = 0u;
    unlock(client);
    if (rc != VB_OK) return rc;
    return status == 200u ? VB_OK : VB_ERR_CLOUD_HTTP(status);
}

void vb_cloud_client_disconnect(vb_cloud_client_t *client)
{
    int need_wake = 0;

    if (client == NULL) return;
    lock(client);
    if (client->job_state != VB_CLOUD_JOB_IDLE) {
        client->job_cancel = 1u;
        need_wake = 1;
    }
    client->connected = 0u;
    unlock(client);
    if (need_wake) wake(client);
}

int vb_cloud_client_upload(vb_cloud_client_t *client, const vb_cloud_audio_meta_t *meta,
                           const vb_cloud_audio_source_t *source,
                           vb_cloud_audio_done_cb done_cb, void *event_ctx)
{
    vb_cloud_audio_meta_t copy;
    int rc = VB_OK;

    if (client == NULL || meta == NULL || source == NULL || source->read == NULL ||
        done_cb == NULL) return VB_ERR_INVALID_ARG;
    if (!client->connected) return VB_ERR_NOT_READY;
    copy = *meta;
    if (copy.device_id == NULL || copy.session_id == NULL ||
        !vb_http_audio_meta_valid(&copy)) return VB_ERR_INVALID_ARG;
    lock(client);
    if (job_active(client)) {
        rc = VB_ERR_BUSY;
    } else {
        /* metadata is copied (vb_cloud.h): the strings live in the client */
        memcpy(client->job_device_id, copy.device_id, strlen(copy.device_id) + 1u);
        memcpy(client->job_session_id, copy.session_id, strlen(copy.session_id) + 1u);
        copy.device_id = NULL;
        copy.session_id = NULL;
        client->job_meta = copy;
        client->job_source = *source;
        client->job_done = done_cb;
        client->job_event_ctx = event_ctx;
        client->job_cancel = 0u;
        client->job_state = VB_CLOUD_JOB_QUEUED;
        client->stats.uploads++;
    }
    unlock(client);
    if (rc == VB_OK) wake(client);
    return rc;
}

int vb_cloud_client_cancel(vb_cloud_client_t *client)
{
    int rc = VB_OK;

    if (client == NULL) return VB_ERR_INVALID_ARG;
    lock(client);
    if (client->job_state == VB_CLOUD_JOB_QUEUED ||
        client->job_state == VB_CLOUD_JOB_RUNNING) {
        client->job_cancel = 1u;
        wake(client);
    } else if (client->job_state != VB_CLOUD_JOB_FINISHING) {
        rc = VB_ERR_STATE;
    }
    unlock(client);
    return rc;
}

int vb_cloud_client_busy(vb_cloud_client_t *client)
{
    int busy;

    if (client == NULL) return 0;
    lock(client);
    busy = job_active(client);
    unlock(client);
    return busy;
}

void vb_cloud_client_stats(const vb_cloud_client_t *client,
                           vb_cloud_client_stats_t *stats)
{
    if (stats == NULL) return;
    memset(stats, 0, sizeof(*stats));
    if (client != NULL) {
        vb_cloud_client_t *c = (vb_cloud_client_t *)client;
        lock(c);
        *stats = c->stats;
        unlock(c);
    }
}

static void finish_job(vb_cloud_client_t *c, int status, const char *json, uint16_t len)
{
    vb_cloud_audio_done_cb done;
    void *ctx;

    lock(c);
    c->job_state = VB_CLOUD_JOB_FINISHING;
    done = c->job_done;
    ctx = c->job_event_ctx;
    c->job_done = NULL;
    unlock(c);
    if (status == VB_OK) c->stats.completed_ok++;
    else if (status == VB_ERR_CANCELED) c->stats.canceled++;
    else if (status < VB_ERR_CLOUD_BASE && status >= VB_ERR_CLOUD_BASE - 999)
        c->stats.completed_http++;
    else c->stats.completed_fail++;
    if (done != NULL) done(ctx, status, json, len);
    lock(c);
    c->job_state = VB_CLOUD_JOB_IDLE;
    unlock(c);
}

int vb_cloud_client_process(vb_cloud_client_t *client)
{
    vb_cloud_audio_meta_t meta;
    vb_cloud_audio_source_t source;
    uint16_t status = 0u, resp_len = 0u;
    uint32_t backoff;
    int tries = 0;
    int rc;

    if (client == NULL) return VB_ERR_INVALID_ARG;
    lock(client);
    if (client->job_state != VB_CLOUD_JOB_QUEUED) {
        unlock(client);
        return VB_ERR_NOT_READY;
    }
    client->job_state = VB_CLOUD_JOB_RUNNING;
    meta = client->job_meta;
    source = client->job_source;
    unlock(client);

    backoff = client->retry_backoff_ms;
    for (;;) {
        int sleep_ms;
        int retryable = 0;

        if (client->job_cancel) {
            finish_job(client, VB_ERR_CANCELED, NULL, 0u);
            return VB_OK;
        }
        /* the copied ids live in the client, so meta may be handed to HTTP */
        meta.device_id = client->job_device_id;
        meta.session_id = client->job_session_id;
        rc = vb_cloud_http_audio(&client->http, &meta, &source, client->resp,
                                 (uint16_t)sizeof(client->resp), &resp_len, &status);
        if (rc == VB_ERR_CANCELED || client->job_cancel) {
            finish_job(client, VB_ERR_CANCELED, NULL, 0u);
            return VB_OK;
        }
        if (rc == VB_OK && status == 200u) {
            finish_job(client, VB_OK, client->resp, resp_len);
            return VB_OK;
        }
        if (rc == VB_OK) {
            if (status == 408u || status == 502u) retryable = 1;
        }
        if (retryable && tries == 0) {
            tries++;
            client->stats.retries++;
            /* 408 waits one backoff unit, 502 twice as long; the next retry
             * (if any) doubles the unit */
            sleep_ms = (int)(status == 502u ? backoff * 2u : backoff);
            backoff *= 2u;
            if (client->ops != NULL && client->ops->sleep_ms != NULL) {
                /* wait in slices so cancel can stop the backoff early */
                while (sleep_ms > 0 && !client->job_cancel) {
                    uint32_t step = sleep_ms > 50 ? 50u : (uint32_t)sleep_ms;
                    client->ops->sleep_ms(client->ops_ctx, step);
                    sleep_ms -= (int)step;
                }
            }
            if (client->job_cancel) {
                finish_job(client, VB_ERR_CANCELED, NULL, 0u);
                return VB_OK;
            }
            continue;
        }
        if (rc == VB_OK) {
            finish_job(client, VB_ERR_CLOUD_HTTP(status),
                       resp_len > 0u ? client->resp : NULL, resp_len);
        } else {
            finish_job(client, rc, NULL, 0u);
        }
        return VB_OK;
    }
}
