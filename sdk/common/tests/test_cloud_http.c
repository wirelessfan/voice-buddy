/* test_cloud_http.c — host regression for vb_cloud_http: URL parsing, request
 * framing (headers + streamed source body), response collection, deadlines,
 * failures. The fake transport acts as a tiny gateway: it records the request
 * bytes and replies with a scripted reply (whole, fragmented or truncated). */
#include <stdio.h>
#include <string.h>

#include "vb_cloud_http.h"
#include "vb_http.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL:%d: %s\n", __LINE__, #x); return 1; } } while (0)

typedef struct fake {
    /* request capture */
    char host[64];
    uint16_t port;
    int tls;
    char req[4096];
    unsigned req_len;
    /* scripted reply */
    const char *reply;
    unsigned reply_len;
    unsigned reply_pos;
    unsigned chunk;            /* max bytes per read call; 0 = whole rest */
    unsigned timeouts;         /* read calls that return VB_ERR_TIMEOUT first */
    int open_rc;
    int write_fail_at;         /* fail when a write would exceed this many bytes; 0 = never */
    unsigned open_calls, read_calls, writes;
    /* fake clock: millis() returns clock_ms; each read advances it by advance_ms */
    uint32_t clock_ms;
    uint32_t advance_ms;
} fake_t;

static int fake_open(void *ctx, const char *host, uint16_t port, int tls,
                     uint32_t timeout_ms, void **conn)
{
    fake_t *f = ctx;
    (void)timeout_ms;
    f->open_calls++;
    if (f->open_rc != VB_OK) return f->open_rc;
    memcpy(f->host, host, strlen(host) + 1u);
    f->port = port;
    f->tls = tls;
    f->req_len = 0u;
    f->reply_pos = 0u;
    *conn = f;
    return VB_OK;
}

static int fake_write(void *ctx, void *conn, const void *data, uint16_t len)
{
    fake_t *f = ctx;
    (void)conn;
    f->writes++;
    if (f->write_fail_at && (int)(f->req_len + len) > f->write_fail_at) return VB_ERR_IO;
    if (f->req_len + len >= sizeof(f->req)) return VB_ERR_NO_MEM;
    memcpy(f->req + f->req_len, data, len);
    f->req_len += len;
    f->req[f->req_len] = '\0';
    return VB_OK;
}

static int fake_read(void *ctx, void *conn, void *buf, uint16_t cap, uint32_t timeout_ms, int *eof)
{
    fake_t *f = ctx;
    unsigned n, left;
    (void)conn;
    (void)timeout_ms;
    f->read_calls++;
    f->clock_ms += f->advance_ms;
    if (f->timeouts > 0u) { f->timeouts--; return VB_ERR_TIMEOUT; }
    left = f->reply_len - f->reply_pos;
    if (left == 0u) { *eof = 1; return 0; }
    n = left;
    if (f->chunk && n > f->chunk) n = f->chunk;
    if (n > cap) n = cap;
    memcpy(buf, f->reply + f->reply_pos, n);
    f->reply_pos += n;
    return (int)n;
}

static void fake_close(void *ctx, void *conn)
{
    (void)ctx;
    (void)conn;
}

static const vb_http_transport_t fake_transport = { fake_open, fake_write, fake_read, fake_close };

static uint32_t fake_millis(void *ctx)
{
    fake_t *f = ctx;
    return f->clock_ms;
}

typedef struct src {
    const uint8_t *data;
    uint32_t len;
    uint32_t reads;
} src_t;

static int src_read(void *ctx, uint32_t offset, uint8_t *dst, uint16_t cap, uint16_t *out_len)
{
    src_t *s = ctx;
    uint32_t n;

    s->reads++;
    if (offset > s->len) return VB_ERR_INVALID_ARG;
    n = s->len - offset;
    if (n > cap) n = cap;
    memcpy(dst, s->data + offset, n);
    *out_len = (uint16_t)n;
    return VB_OK;
}

static const char ok_reply[] =
    "HTTP/1.0 200 OK\r\nServer: voice-buddy-gateway/0.2\r\n"
    "Content-Type: application/json; charset=utf-8\r\nContent-Length: 5\r\n\r\nhello";
static const char err_reply[] =
    "HTTP/1.0 401 Unauthorized\r\nContent-Length: 7\r\n\r\n{\"e\":1}";

int main(void)
{
    vb_cloud_http_t client;
    fake_t f;
    char host[64], resp[256];
    uint16_t port = 0, resp_len = 0, status = 0;
    int tls = -1;
    uint8_t payload[21];
    vb_cloud_audio_meta_t meta;
    vb_cloud_audio_source_t source;
    src_t src;
    unsigned i;
    int rc;
    const char *body;

    for (i = 0; i < sizeof(payload); ++i) payload[i] = (uint8_t)(0x11u * i);
    memset(&meta, 0, sizeof(meta));
    meta.sample_rate = 8000u;
    meta.sample_count = 41u;             /* 21 bytes, odd count */
    meta.duration_ms = 6u;               /* ceil(41*1000/8000) = 6 */
    meta.payload_bytes = sizeof(payload);
    meta.seq = 3u;
    meta.session_id = "sess-1";
    meta.device_id = "xr872-0001";
    meta.channels = 1u;
    meta.profile = VB_CLOUD_PROFILE_LOW_COST;
    src.data = payload; src.len = sizeof(payload); src.reads = 0u;
    source.read = src_read; source.ctx = &src;

    /* URL parsing */
    CHECK(vb_cloud_http_parse_url("http://203.0.113.5", host, sizeof(host), &port, &tls) == VB_OK);
    CHECK(strcmp(host, "203.0.113.5") == 0 && port == 80u && tls == 0);
    CHECK(vb_cloud_http_parse_url("https://gw.example.com/", host, sizeof(host), &port, &tls) == VB_OK);
    CHECK(strcmp(host, "gw.example.com") == 0 && port == 443u && tls == 1);
    CHECK(vb_cloud_http_parse_url("https://gw.example.com:8443", host, sizeof(host), &port, &tls) == VB_OK);
    CHECK(port == 8443u && tls == 1);
    CHECK(vb_cloud_http_parse_url("ftp://x", host, sizeof(host), &port, &tls) == VB_ERR_INVALID_ARG);
    CHECK(vb_cloud_http_parse_url("http://host:0", host, sizeof(host), &port, &tls) == VB_ERR_INVALID_ARG);
    CHECK(vb_cloud_http_parse_url("http://host:99999", host, sizeof(host), &port, &tls) == VB_ERR_INVALID_ARG);
    CHECK(vb_cloud_http_parse_url("http://", host, sizeof(host), &port, &tls) == VB_ERR_INVALID_ARG);

    /* init: prefix from the base URL, token, bad args */
    memset(&f, 0, sizeof(f));
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://203.0.113.5/voice-buddy",
                             "xr872-0001", "tok123", 5000u) == VB_OK);
    CHECK(strcmp(client.host, "203.0.113.5") == 0 && client.port == 80u && client.tls == 0u);
    CHECK(strcmp(client.prefix, "/voice-buddy") == 0);
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h", "d", NULL, 100u) == VB_OK);
    CHECK(vb_cloud_http_init(NULL, &fake_transport, &f, "http://h", "d", NULL, 100u) == VB_ERR_INVALID_ARG);
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h", "d", NULL, 0u) == VB_ERR_INVALID_ARG);
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "https://h:444/x", "d", NULL, 100u) == VB_OK);
    CHECK(client.port == 444u && client.tls == 1u && strcmp(client.prefix, "/x") == 0);

    /* audio upload with a sub-path gateway: headers + streamed body, reply collected */
    memset(&f, 0, sizeof(f));
    f.reply = ok_reply; f.reply_len = (unsigned)strlen(ok_reply);
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://203.0.113.5/voice-buddy",
                             "xr872-0001", "tok123", 5000u) == VB_OK);
    rc = vb_cloud_http_audio(&client, &meta, &source, resp, sizeof(resp), &resp_len, &status);
    CHECK(rc == VB_OK && status == 200u && resp_len == 5u && strcmp(resp, "hello") == 0);
    CHECK(f.open_calls == 1u && f.tls == 0 && f.host[0] != '\0' && strcmp(f.host, "203.0.113.5") == 0 && f.port == 80u);
    CHECK(strncmp(f.req, "POST /voice-buddy/v1/audio HTTP/1.1\r\n", 37) == 0);
    CHECK(strstr(f.req, "Host: 203.0.113.5\r\n") != NULL);
    CHECK(strstr(f.req, "Authorization: Bearer tok123\r\n") != NULL);
    CHECK(strstr(f.req, "Content-Length: 21\r\n") != NULL);
    CHECK(strstr(f.req, "X-VB-Sample-Count: 41\r\n") != NULL);
    body = strstr(f.req, "\r\n\r\n");
    CHECK(body != NULL);
    body += 4;
    CHECK(f.req_len == (unsigned)(body - f.req) + sizeof(payload));
    CHECK(memcmp(body, payload, sizeof(payload)) == 0);

    /* a payload larger than the 512-byte chunk is streamed over several reads */
    {
        static uint8_t big[2000];
        src_t bigsrc;
        vb_cloud_audio_meta_t bigmeta;

        for (i = 0; i < sizeof(big); ++i) big[i] = (uint8_t)(i * 7u);
        bigsrc.data = big; bigsrc.len = sizeof(big); bigsrc.reads = 0u;
        source.read = src_read; source.ctx = &bigsrc;
        memset(&bigmeta, 0, sizeof(bigmeta));
        bigmeta.sample_rate = 16000u;
        bigmeta.sample_count = 4000u;
        bigmeta.duration_ms = 250u;
        bigmeta.payload_bytes = sizeof(big);
        bigmeta.seq = 4u;
        bigmeta.session_id = "sess-1";
        bigmeta.device_id = "xr872-0001";
        bigmeta.channels = 1u;
        bigmeta.profile = VB_CLOUD_PROFILE_STANDARD;
        memset(&f, 0, sizeof(f));
        f.reply = ok_reply; f.reply_len = (unsigned)strlen(ok_reply);
        CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h/voice-buddy",
                                 "xr872-0001", NULL, 5000u) == VB_OK);
        rc = vb_cloud_http_audio(&client, &bigmeta, &source, resp, sizeof(resp), &resp_len, &status);
        CHECK(rc == VB_OK && status == 200u);
        CHECK(bigsrc.reads >= 4u);  /* 2000 bytes / 512-byte chunks */
        body = strstr(f.req, "\r\n\r\n");
        CHECK(body != NULL);
        body += 4;
        CHECK(f.req_len == (unsigned)(body - f.req) + sizeof(big));
        CHECK(memcmp(body, big, sizeof(big)) == 0);
        /* restore the small fixture for the later cases */
        source.read = src_read; source.ctx = &src;
    }

    /* non-2xx reply is still a completed transaction with its body */
    memset(&f, 0, sizeof(f));
    f.reply = err_reply; f.reply_len = (unsigned)strlen(err_reply);
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://203.0.113.5", "d", NULL, 5000u) == VB_OK);
    memset(&src, 0, sizeof(src)); src.data = payload; src.len = sizeof(payload);
    rc = vb_cloud_http_audio(&client, &meta, &source, resp, sizeof(resp), &resp_len, &status);
    CHECK(rc == VB_OK && status == 401u && strcmp(resp, "{\"e\":1}") == 0);
    CHECK(vb_http_find(f.req, f.req_len, "Authorization", 13) < 0);  /* anonymous */

    /* a fragmented reply (one short read at a time) still completes */
    memset(&f, 0, sizeof(f));
    f.reply = ok_reply; f.reply_len = (unsigned)strlen(ok_reply); f.chunk = 7u;
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h", "d", NULL, 5000u) == VB_OK);
    memset(&src, 0, sizeof(src)); src.data = payload; src.len = sizeof(payload);
    rc = vb_cloud_http_audio(&client, &meta, &source, resp, sizeof(resp), &resp_len, &status);
    CHECK(rc == VB_OK && status == 200u && strcmp(resp, "hello") == 0);
    CHECK(f.read_calls > 5u);

    /* chat: JSON body posted to <prefix>/v1/chat */
    memset(&f, 0, sizeof(f));
    f.reply = ok_reply; f.reply_len = (unsigned)strlen(ok_reply);
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h/voice-buddy", "d", "t", 5000u) == VB_OK);
    rc = vb_cloud_http_chat(&client, "{\"a\":1}", 7u, resp, sizeof(resp), &resp_len, &status);
    CHECK(rc == VB_OK && status == 200u);
    CHECK(strncmp(f.req, "POST /voice-buddy/v1/chat HTTP/1.1\r\n", 36) == 0);
    CHECK(strstr(f.req, "Content-Type: application/json\r\n") != NULL);
    CHECK(strstr(f.req, "Content-Length: 7\r\n") != NULL);
    CHECK(f.req_len >= 7u && strcmp(f.req + f.req_len - 7u, "{\"a\":1}") == 0);

    /* open failure propagates */
    memset(&f, 0, sizeof(f));
    f.open_rc = VB_ERR_TIMEOUT;
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h", "d", NULL, 5000u) == VB_OK);
    CHECK(vb_cloud_http_chat(&client, "{}", 2u, resp, sizeof(resp), &resp_len, &status) == VB_ERR_TIMEOUT);
    CHECK(status == 0u);

    /* write failure propagates */
    memset(&f, 0, sizeof(f));
    f.write_fail_at = 10;
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h", "d", NULL, 5000u) == VB_OK);
    CHECK(vb_cloud_http_chat(&client, "{}", 2u, resp, sizeof(resp), &resp_len, &status) == VB_ERR_IO);

    /* a reply that stops before its Content-Length is a broken reply */
    memset(&f, 0, sizeof(f));
    f.reply = ok_reply; f.reply_len = (unsigned)strlen(ok_reply) - 2u;  /* 3 of 5 body bytes */
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h", "d", NULL, 5000u) == VB_OK);
    CHECK(vb_cloud_http_chat(&client, "{}", 2u, resp, sizeof(resp), &resp_len, &status) == VB_ERR_IO);
    CHECK(status == 0u);

    /* response larger than the caller buffer is rejected, not truncated */
    memset(&f, 0, sizeof(f));
    f.reply = ok_reply; f.reply_len = (unsigned)strlen(ok_reply);
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h", "d", NULL, 5000u) == VB_OK);
    CHECK(vb_cloud_http_chat(&client, "{}", 2u, resp, 4u, &resp_len, &status) == VB_ERR_NO_MEM);

    /* whole-request deadline: the fake clock advances 100 ms per read, budget 1000 ms */
    memset(&f, 0, sizeof(f));
    f.reply = ok_reply; f.reply_len = (unsigned)strlen(ok_reply);
    f.timeouts = 1000000u;
    f.advance_ms = 100u;
    CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h", "d", NULL, 1000u) == VB_OK);
    client.millis = fake_millis;
    client.time_ctx = &f;
    CHECK(vb_cloud_http_chat(&client, "{}", 2u, resp, sizeof(resp), &resp_len, &status) == VB_ERR_TIMEOUT);
    CHECK(f.read_calls >= 9u && f.read_calls <= 12u);

    /* trailing bytes past Content-Length are clamped to Content-Length */
    {
        const char extra_reply[] =
            "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhelloEXTRA";
        memset(&f, 0, sizeof(f));
        f.reply = extra_reply; f.reply_len = (unsigned)strlen(extra_reply);
        CHECK(vb_cloud_http_init(&client, &fake_transport, &f, "http://h", "d", NULL, 5000u) == VB_OK);
        CHECK(vb_cloud_http_chat(&client, "{}", 2u, resp, sizeof(resp), &resp_len, &status) == VB_OK);
        CHECK(status == 200u && resp_len == 5u && strcmp(resp, "hello") == 0);
    }

    puts("PASS: vb_cloud_http (URL, prefix, streamed audio body, chat, deadline, failed/truncated/oversized replies)");
    return 0;
}
