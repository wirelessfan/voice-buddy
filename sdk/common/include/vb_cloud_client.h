/* vb_cloud_client.h — shared gateway client state machine for vb_cloud_ops.
 *
 * Sits between vb_session and a port's HTTP(S) transport (vb_cloud_http +
 * vb_http_transport_t). Platform independent: the port supplies the worker
 * task (which calls vb_cloud_client_process() until idle) and a small
 * lock/wake/sleep callback table; sdk/common never creates threads.
 *
 * Contract (see vb_cloud.h):
 *   - connect() stores the gateway URL/device id and the message callback;
 *     the transport is HTTP-per-request, there is no persistent connection.
 *   - upload_audio() copies the metadata (including device/session ids) and
 *     queues one request; VB_OK means accepted and done_cb will be issued
 *     exactly once from the worker (vb_cloud_client_process()), with
 *     VB_ERR_CANCELED on accepted cancellation.
 *   - cancel_audio() sets the cancel flag; the HTTP transaction stops at the
 *     next transport slice and completes with VB_ERR_CANCELED. A late reply
 *     is never seen because the socket is closed.
 *   - Retry policy (docs/voice-buddy-p0-audio-protocol.md §4): HTTP 408
 *     retried once, HTTP 502 retried once after an exponential backoff;
 *     400/401/413/429 and every other non-200 status are final. A retry
 *     restarts the body at offset 0 on a new connection (new request, same
 *     seq; the gateway dedups identical device/session/seq).
 *   - One upload slot: a second upload_audio() while busy returns
 *     VB_ERR_BUSY. send()/ping() are synchronous in the caller's task and
 *     refuse to run while an upload is in flight.
 */
#ifndef VB_CLOUD_CLIENT_H
#define VB_CLOUD_CLIENT_H

#include "vb_cloud.h"
#include "vb_cloud_http.h"
#include "vb_http.h"
#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_CLOUD_CLIENT_RESPONSE_MAX (VB_CLOUD_VOICE_JSON_MAX + 1u)

typedef struct vb_cloud_client_ops {
    void (*lock)(void *ctx);              /* short critical section; may be NULL */
    void (*unlock)(void *ctx);
    void (*wake)(void *ctx);              /* called after upload_audio/cancel/disconnect queues work */
    void (*sleep_ms)(void *ctx, uint32_t ms); /* retry backoff wait; may be NULL */
} vb_cloud_client_ops_t;

typedef struct vb_cloud_client_stats {
    uint32_t uploads;          /* accepted upload_audio calls */
    uint32_t completed_ok;     /* done_cb with VB_OK */
    uint32_t completed_http;   /* done_cb with VB_ERR_CLOUD_HTTP(status) */
    uint32_t completed_fail;   /* done_cb with a transport/format error */
    uint32_t canceled;         /* done_cb with VB_ERR_CANCELED */
    uint32_t retries;          /* 408/502 retries started */
    uint32_t chats;
    uint32_t pings;
} vb_cloud_client_stats_t;

typedef enum vb_cloud_client_job_state {
    VB_CLOUD_JOB_IDLE = 0,
    VB_CLOUD_JOB_QUEUED,
    VB_CLOUD_JOB_RUNNING,
    VB_CLOUD_JOB_FINISHING
} vb_cloud_client_job_state_t;

typedef struct vb_cloud_client {
    const vb_http_transport_t *transport;
    void *transport_ctx;
    uint32_t (*millis)(void *ctx);
    void *millis_ctx;
    const vb_cloud_client_ops_t *ops;
    void *ops_ctx;
    char token[VB_CLOUD_HTTP_TOKEN_MAX];
    uint32_t timeout_ms;
    uint32_t retry_backoff_ms;

    vb_cloud_http_t http;      /* one transaction at a time; owns the raw reply staging */
    uint8_t connected;
    void (*on_message)(void *ctx, vb_event_t ev, const void *data);
    void *event_ctx;

    uint8_t job_state;         /* vb_cloud_client_job_state_t */
    uint8_t sync_busy;         /* 1 while send()/ping() owns http + resp */
    volatile uint8_t job_cancel;
    vb_cloud_audio_meta_t job_meta;
    char job_device_id[VB_CLOUD_DEVICE_ID_MAX + 1u];
    char job_session_id[VB_CLOUD_SESSION_ID_MAX + 1u];
    vb_cloud_audio_source_t job_source;
    vb_cloud_audio_done_cb job_done;
    void *job_event_ctx;

    char resp[VB_CLOUD_CLIENT_RESPONSE_MAX];
    vb_cloud_client_stats_t stats;
} vb_cloud_client_t;

/* Initialise the client. token may be NULL/"" (anonymous). timeout_ms is the
 * whole-request budget of one HTTP attempt. retry_backoff_ms is the wait
 * before a 408 retry (doubled for 502); 0 uses 500. */
int vb_cloud_client_init(vb_cloud_client_t *client,
                         const vb_http_transport_t *transport, void *transport_ctx,
                         const char *token, uint32_t timeout_ms,
                         uint32_t (*millis)(void *ctx), void *millis_ctx,
                         const vb_cloud_client_ops_t *ops, void *ops_ctx,
                         uint32_t retry_backoff_ms);

/* vb_cloud_ops_t implementation. */
int vb_cloud_client_connect(vb_cloud_client_t *client, const vb_cloud_cfg_t *cfg,
                            void (*on_message)(void *ctx, vb_event_t ev, const void *data),
                            void *event_ctx);
int vb_cloud_client_send(vb_cloud_client_t *client, const char *json, uint16_t len);
int vb_cloud_client_ping(vb_cloud_client_t *client);
void vb_cloud_client_disconnect(vb_cloud_client_t *client);
int vb_cloud_client_upload(vb_cloud_client_t *client, const vb_cloud_audio_meta_t *meta,
                           const vb_cloud_audio_source_t *source,
                           vb_cloud_audio_done_cb done_cb, void *event_ctx);
int vb_cloud_client_cancel(vb_cloud_client_t *client);

/* Worker side: run the queued upload (if any) to its single completion.
 * Returns VB_OK when a job ran, VB_ERR_NOT_READY when the queue was empty.
 * Call from the port's network worker task only. */
int vb_cloud_client_process(vb_cloud_client_t *client);

/* 1 while an upload slot is queued, running or finishing its callback. */
int vb_cloud_client_busy(vb_cloud_client_t *client);

void vb_cloud_client_stats(const vb_cloud_client_t *client,
                           vb_cloud_client_stats_t *stats);

#ifdef __cplusplus
}
#endif

#endif /* VB_CLOUD_CLIENT_H */
