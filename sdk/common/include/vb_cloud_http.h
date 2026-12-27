/* vb_cloud_http.h — one HTTP request/response transaction to the voice-buddy
 * gateway on top of a small transport callback table (lwIP, TLS or a test
 * fake). Device side, synchronous: one call runs one request in the caller's
 * task; a port worker task makes it asynchronous for vb_cloud_ops.
 *
 * Covers the shared protocol work only:
 *   - gateway base URL parsing (http://host[:port] | https://host[:port]);
 *   - POST /v1/audio (headers from vb_http_audio_headers, body streamed from a
 *     vb_cloud_audio_source_t with increasing offsets, never buffered whole);
 *   - POST /v1/chat (JSON body);
 *   - bounded response collection (headers + Content-Length body) into a
 *     caller buffer, with a whole-request deadline.
 */
#ifndef VB_CLOUD_HTTP_H
#define VB_CLOUD_HTTP_H

#include "vb_cloud.h"
#include "vb_cloud_proto.h"
#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Largest response the device accepts: complete voice_result JSON is bounded
 * to VB_CLOUD_VOICE_JSON_MAX (5000) plus room for status line and headers. */
#define VB_CLOUD_HTTP_RESPONSE_MAX 6144u
#define VB_CLOUD_HTTP_TOKEN_MAX 128u
#define VB_CLOUD_HTTP_HOST_MAX 64u
#define VB_CLOUD_HTTP_PREFIX_MAX 32u   /* base URL path prefix, e.g. "/voice-buddy" */

/* Transport callbacks; all calls happen in the caller's task.
 * open(ctx, host, port, tls, timeout_ms, &conn): connect (and handshake when
 *   tls != 0). Returns VB_OK or a negative vb_status.
 * write(ctx, conn, data, len): send all len bytes or fail.
 * read(ctx, conn, buf, cap, timeout_ms, &eof): return bytes read (>0), 0 with
 *   *eof = 1 at end of stream, or a negative vb_status (VB_ERR_TIMEOUT when
 *   no data arrived within timeout_ms).
 * close(ctx, conn): release the connection; conn may be NULL. */
typedef struct vb_http_transport {
    int (*open)(void *ctx, const char *host, uint16_t port, int tls,
                uint32_t timeout_ms, void **conn);
    int (*write)(void *ctx, void *conn, const void *data, uint16_t len);
    int (*read)(void *ctx, void *conn, void *buf, uint16_t cap,
                uint32_t timeout_ms, int *eof);
    void (*close)(void *ctx, void *conn);
} vb_http_transport_t;

typedef struct vb_cloud_http {
    const vb_http_transport_t *transport;
    void *transport_ctx;
    char host[VB_CLOUD_HTTP_HOST_MAX];
    uint16_t port;
    uint8_t tls;
    char prefix[VB_CLOUD_HTTP_PREFIX_MAX];  /* base URL path prefix; "" or "/voice-buddy" */
    char device_id[VB_CLOUD_DEVICE_ID_MAX + 1u];
    char token[VB_CLOUD_HTTP_TOKEN_MAX];   /* bearer token; empty = anonymous */
    uint32_t timeout_ms;                   /* whole request budget */
    uint32_t (*millis)(void *ctx);         /* optional; deadline enforced when set */
    void *time_ctx;
    /* Optional cooperative abort: polled before opening, between body chunks
     * and around every read; non-zero makes the transaction return
     * VB_ERR_CANCELED (the connection is closed). */
    int (*should_stop)(void *ctx);
    void *stop_ctx;
    /* Response staging buffer (kept in the client, not on the caller's
     * stack: the device network worker has a small stack). */
    char raw[VB_CLOUD_HTTP_RESPONSE_MAX + 1u];
} vb_cloud_http_t;

/* Parse "http://host[:port]" or "https://host[:port]" (optional trailing '/';
 * the URL must not carry a path prefix here). Returns VB_OK or
 * VB_ERR_INVALID_ARG. */
int vb_cloud_http_parse_url(const char *url, char *host, uint16_t host_cap,
                            uint16_t *port, int *tls);

/* Initialise a client. base_url may carry a path prefix for a gateway behind
 * a sub-path (e.g. "http://203.0.113.5/voice-buddy"); the prefix is prepended
 * to "/v1/audio" and "/v1/chat". token may be NULL or "" (no Authorization
 * header). timeout_ms is the whole-request budget. */
int vb_cloud_http_init(vb_cloud_http_t *client, const vb_http_transport_t *transport,
                       void *transport_ctx, const char *base_url,
                       const char *device_id, const char *token, uint32_t timeout_ms);

/* One POST transaction: `path` ("/v1/audio" or "/v1/chat"). headers/headers_len
 * are the full request header block (from vb_http_audio_headers /
 * vb_http_json_headers); `source` (or `body`/`body_len` when source is NULL) is
 * streamed after the headers. On return *status is the HTTP status (0 when no
 * reply arrived), resp[0..*resp_len) holds the response body (NUL terminated).
 * Returns VB_OK when a complete response was received (any status),
 * VB_ERR_CANCELED when should_stop asked to stop, or another negative
 * vb_status for a transport/format failure. */
int vb_cloud_http_post(vb_cloud_http_t *client, const char *headers, uint16_t headers_len,
                       const vb_cloud_audio_source_t *source,
                       const void *body, uint16_t body_len,
                       char *resp, uint16_t resp_cap, uint16_t *resp_len,
                       uint16_t *status);

/* Convenience wrappers: build headers and post. */
int vb_cloud_http_audio(vb_cloud_http_t *client, const vb_cloud_audio_meta_t *meta,
                        const vb_cloud_audio_source_t *source,
                        char *resp, uint16_t resp_cap, uint16_t *resp_len,
                        uint16_t *status);
int vb_cloud_http_chat(vb_cloud_http_t *client, const char *json, uint16_t json_len,
                       char *resp, uint16_t resp_cap, uint16_t *resp_len,
                       uint16_t *status);

#ifdef __cplusplus
}
#endif

#endif /* VB_CLOUD_HTTP_H */
