/* vb_cloud_http.c — one synchronous HTTP transaction on a transport callback table.
 *
 * Request path: base path prefix from the gateway URL (e.g. "/voice-buddy")
 * followed by the endpoint ("/v1/audio", "/v1/chat"). The body of an audio
 * upload is streamed from the vb_cloud_audio_source_t in increasing offsets;
 * it is never buffered whole on the device. The reply is collected into a
 * bounded buffer until Content-Length bytes arrived, the peer closed, the
 * buffer is full or the whole-request deadline passed.
 */
#include "vb_cloud_http.h"
#include "vb_cloud_proto.h"
#include "vb_http.h"

#include <stdio.h>
#include <string.h>

#define VB_CLOUD_HTTP_CHUNK 512u

static int parse_host_port(const char *s, const char *end, char *host, uint16_t host_cap,
                           uint16_t *port, int default_port)
{
    const char *colon = NULL;
    const char *p;
    size_t n;
    uint32_t v = 0;

    for (p = s; p < end; ++p) {
        if (*p == ':') colon = p;
    }
    if (colon != NULL) {
        if (colon == s || colon + 1 >= end) return VB_ERR_INVALID_ARG;
        for (p = colon + 1; p < end; ++p) {
            if (*p < '0' || *p > '9') return VB_ERR_INVALID_ARG;
            v = v * 10u + (uint32_t)(*p - '0');
            if (v > 65535u) return VB_ERR_INVALID_ARG;
        }
        if (v == 0u) return VB_ERR_INVALID_ARG;
        n = (size_t)(colon - s);
        *port = (uint16_t)v;
    } else {
        n = (size_t)(end - s);
        *port = (uint16_t)default_port;
    }
    if (n == 0u || n >= host_cap) return VB_ERR_INVALID_ARG;
    memcpy(host, s, n);
    host[n] = '\0';
    return VB_OK;
}

/* url split: scheme, host[:port], optional path prefix (no query/fragment). */
static int parse_url(const char *url, char *host, uint16_t host_cap, uint16_t *port,
                     int *tls, char *prefix, uint16_t prefix_cap)
{
    const char *p;
    const char *slash;
    int is_tls;

    if (url == NULL || host == NULL || port == NULL || tls == NULL)
        return VB_ERR_INVALID_ARG;
    host[0] = '\0';
    if (prefix != NULL && prefix_cap > 0u) prefix[0] = '\0';
    if (strncmp(url, "https://", 8) == 0) { is_tls = 1; p = url + 8; }
    else if (strncmp(url, "http://", 7) == 0) { is_tls = 0; p = url + 7; }
    else return VB_ERR_INVALID_ARG;
    slash = strchr(p, '/');
    if (slash == NULL) slash = p + strlen(p);
    if (parse_host_port(p, slash, host, host_cap, port, is_tls ? 443 : 80) != VB_OK)
        return VB_ERR_INVALID_ARG;
    if (prefix != NULL && prefix_cap > 0u) {
        size_t n = strlen(slash);
        while (n > 0u && slash[n - 1u] == '/') n--;
        if (n >= prefix_cap) return VB_ERR_INVALID_ARG;
        if (strchr(slash, '?') != NULL || strchr(slash, '#') != NULL) return VB_ERR_INVALID_ARG;
        memcpy(prefix, slash, n);
        prefix[n] = '\0';
    } else {
        /* no prefix wanted: the URL may only end in "/" (or nothing) */
        while (*slash == '/') ++slash;
        if (*slash != '\0') return VB_ERR_INVALID_ARG;
    }
    *tls = is_tls;
    return VB_OK;
}

int vb_cloud_http_parse_url(const char *url, char *host, uint16_t host_cap,
                            uint16_t *port, int *tls)
{
    if (host == NULL || host_cap == 0u) return VB_ERR_INVALID_ARG;
    return parse_url(url, host, host_cap, port, tls, NULL, 0u);
}

int vb_cloud_http_init(vb_cloud_http_t *client, const vb_http_transport_t *transport,
                       void *transport_ctx, const char *base_url,
                       const char *device_id, const char *token, uint32_t timeout_ms)
{
    size_t dev_len, tok_len;
    uint16_t port;
    int tls;

    if (client == NULL || transport == NULL || transport->open == NULL ||
        transport->write == NULL || transport->read == NULL || transport->close == NULL ||
        base_url == NULL || device_id == NULL || timeout_ms == 0u)
        return VB_ERR_INVALID_ARG;
    dev_len = strlen(device_id);
    tok_len = token != NULL ? strlen(token) : 0u;
    if (dev_len == 0u || dev_len > VB_CLOUD_DEVICE_ID_MAX ||
        tok_len >= sizeof(client->token)) return VB_ERR_INVALID_ARG;
    memset(client, 0, sizeof(*client));
    if (parse_url(base_url, client->host, (uint16_t)sizeof(client->host), &port, &tls,
                  client->prefix, (uint16_t)sizeof(client->prefix)) != VB_OK)
        return VB_ERR_INVALID_ARG;
    client->transport = transport;
    client->transport_ctx = transport_ctx;
    client->port = port;
    client->tls = (uint8_t)tls;
    memcpy(client->device_id, device_id, dev_len + 1u);
    if (tok_len > 0u) memcpy(client->token, token, tok_len + 1u);
    client->timeout_ms = timeout_ms;
    return VB_OK;
}

static uint32_t remaining(const vb_cloud_http_t *c, uint32_t start)
{
    uint32_t used;

    if (c->millis == NULL) return c->timeout_ms;
    used = c->millis(c->time_ctx) - start;
    return used >= c->timeout_ms ? 0u : c->timeout_ms - used;
}

/* "host" or "host:port" for the Host request header. */
static int host_header(const vb_cloud_http_t *c, char *out, uint16_t cap)
{
    int n;
    uint16_t def = c->tls ? 443u : 80u;

    if (c->port == def) n = snprintf(out, cap, "%s", c->host);
    else n = snprintf(out, cap, "%s:%u", c->host, (unsigned)c->port);
    return (n > 0 && n < cap) ? VB_OK : VB_ERR_NO_MEM;
}

static int full_path(const vb_cloud_http_t *c, const char *endpoint, char *out, uint16_t cap)
{
    int n;

    if (endpoint == NULL || endpoint[0] != '/') return VB_ERR_INVALID_ARG;
    n = snprintf(out, cap, "%s%s", c->prefix, endpoint);
    return (n > 0 && n < cap) ? VB_OK : VB_ERR_NO_MEM;
}

static int stop_requested(const vb_cloud_http_t *c)
{
    return c->should_stop != NULL && c->should_stop(c->stop_ctx) != 0;
}

int vb_cloud_http_post(vb_cloud_http_t *c, const char *headers, uint16_t headers_len,
                       const vb_cloud_audio_source_t *source,
                       const void *body, uint16_t body_len,
                       char *resp, uint16_t resp_cap, uint16_t *resp_len,
                       uint16_t *status)
{
    void *conn = NULL;
    vb_http_response_t parsed;
    uint32_t start = 0u, total = 0u;
    char *raw = c->raw;
    int rc, eof = 0, done = 0;

    if (c == NULL || c->transport == NULL || headers == NULL || headers_len == 0u ||
        resp == NULL || resp_cap == 0u || resp_len == NULL || status == NULL ||
        (source == NULL && body == NULL && body_len > 0u))
        return VB_ERR_INVALID_ARG;
    *status = 0u;
    *resp_len = 0u;
    resp[0] = '\0';
    if (stop_requested(c)) return VB_ERR_CANCELED;
    if (c->millis != NULL) start = c->millis(c->time_ctx);

    rc = c->transport->open(c->transport_ctx, c->host, c->port, c->tls,
                            c->timeout_ms, &conn);
    if (rc != VB_OK) return rc;

    rc = c->transport->write(c->transport_ctx, conn, headers, headers_len);
    if (rc == VB_OK && source == NULL && body_len > 0u)
        rc = c->transport->write(c->transport_ctx, conn, body, body_len);
    if (rc == VB_OK && source != NULL) {
        uint32_t offset = 0u;
        uint8_t chunk[VB_CLOUD_HTTP_CHUNK];

        while (offset < body_len) {
            uint16_t want = (uint16_t)((body_len - offset) < sizeof(chunk) ?
                                       (body_len - offset) : sizeof(chunk));
            uint16_t got = 0u;

            if (stop_requested(c)) { rc = VB_ERR_CANCELED; break; }
            rc = source->read(source->ctx, offset, chunk, want, &got);
            if (rc != VB_OK) break;
            if (got == 0u || got > want) { rc = VB_ERR_IO; break; }
            rc = c->transport->write(c->transport_ctx, conn, chunk, got);
            if (rc != VB_OK) break;
            offset += got;
        }
        if (rc == VB_OK && offset != body_len) rc = VB_ERR_IO;
    }
    if (rc != VB_OK) {
        c->transport->close(c->transport_ctx, conn);
        return rc;
    }

    /* collect the reply until a complete response is in `raw` */
    for (;;) {
        uint32_t left = remaining(c, start);
        int r, prc;

        if (stop_requested(c)) {
            c->transport->close(c->transport_ctx, conn);
            return VB_ERR_CANCELED;
        }
        if (c->millis != NULL && left == 0u) {
            c->transport->close(c->transport_ctx, conn);
            return VB_ERR_TIMEOUT;
        }
        if (total >= VB_CLOUD_HTTP_RESPONSE_MAX) {
            c->transport->close(c->transport_ctx, conn);
            return VB_ERR_NO_MEM;
        }
        eof = 0;
        r = c->transport->read(c->transport_ctx, conn, raw + total,
                               (uint16_t)(VB_CLOUD_HTTP_RESPONSE_MAX - total),
                               c->millis != NULL ? left : c->timeout_ms, &eof);
        if (r > 0) {
            total += (uint32_t)r;
            raw[total] = '\0';
        } else if (r == 0 && eof) {
            done = 1;   /* peer closed: parse what arrived */
        } else if (r == 0 || r == VB_ERR_TIMEOUT) {
            /* nothing yet: the loop re-checks the whole-request deadline */
        } else {
            c->transport->close(c->transport_ctx, conn);
            return r;
        }
        prc = vb_http_response_parse(raw, total, &parsed);
        if (prc == VB_ERR_IO) {
            c->transport->close(c->transport_ctx, conn);
            return VB_ERR_IO;
        }
        if (prc == VB_OK && vb_http_response_complete(&parsed, total, done)) break;
        if (done) break;
    }
    c->transport->close(c->transport_ctx, conn);

    rc = vb_http_response_parse(raw, total, &parsed);
    if (rc != VB_OK || !parsed.headers_done) return VB_ERR_IO;
    if (parsed.chunked) return VB_ERR_NOT_SUPPORTED;
    if (parsed.has_content_length && parsed.body_len < parsed.content_length) {
        /* EOF/limit before the announced body: a broken reply */
        return VB_ERR_IO;
    }
    {
        uint32_t n = parsed.has_content_length ? parsed.content_length : parsed.body_len;
        if (n > (uint32_t)resp_cap - 1u) return VB_ERR_NO_MEM;
        memcpy(resp, raw + parsed.body_offset, n);
        resp[n] = '\0';
        *resp_len = (uint16_t)n;
        *status = parsed.status;
    }
    return VB_OK;
}

int vb_cloud_http_audio(vb_cloud_http_t *c, const vb_cloud_audio_meta_t *meta,
                        const vb_cloud_audio_source_t *source,
                        char *resp, uint16_t resp_cap, uint16_t *resp_len,
                        uint16_t *status)
{
    char host[VB_CLOUD_HTTP_HOST_MAX + 8u];
    char path[VB_CLOUD_HTTP_PREFIX_MAX + 16u];
    char headers[VB_HTTP_REQUEST_HEADERS_MAX];
    vb_http_audio_request_t req;
    uint16_t headers_len = 0u;
    int rc;

    if (c == NULL || meta == NULL || source == NULL) return VB_ERR_INVALID_ARG;
    if (host_header(c, host, (uint16_t)sizeof(host)) != VB_OK) return VB_ERR_INVALID_ARG;
    if (full_path(c, "/v1/audio", path, (uint16_t)sizeof(path)) != VB_OK)
        return VB_ERR_INVALID_ARG;
    req.host = host;
    req.path = path;
    req.authorization = c->token[0] != '\0' ? c->token : NULL;
    req.meta = meta;
    rc = vb_http_audio_headers(&req, headers, (uint16_t)sizeof(headers), &headers_len);
    if (rc != VB_OK) return rc;
    return vb_cloud_http_post(c, headers, headers_len, source, NULL, meta->payload_bytes,
                              resp, resp_cap, resp_len, status);
}

int vb_cloud_http_chat(vb_cloud_http_t *c, const char *json, uint16_t json_len,
                       char *resp, uint16_t resp_cap, uint16_t *resp_len,
                       uint16_t *status)
{
    char host[VB_CLOUD_HTTP_HOST_MAX + 8u];
    char path[VB_CLOUD_HTTP_PREFIX_MAX + 16u];
    char headers[VB_HTTP_REQUEST_HEADERS_MAX];
    uint16_t headers_len = 0u;
    int rc;

    if (c == NULL || json == NULL || json_len == 0u) return VB_ERR_INVALID_ARG;
    if (host_header(c, host, (uint16_t)sizeof(host)) != VB_OK) return VB_ERR_INVALID_ARG;
    if (full_path(c, "/v1/chat", path, (uint16_t)sizeof(path)) != VB_OK)
        return VB_ERR_INVALID_ARG;
    rc = vb_http_json_headers(host, path, c->token[0] != '\0' ? c->token : NULL,
                              json_len, headers, (uint16_t)sizeof(headers), &headers_len);
    if (rc != VB_OK) return rc;
    return vb_cloud_http_post(c, headers, headers_len, NULL, json, json_len,
                              resp, resp_cap, resp_len, status);
}
