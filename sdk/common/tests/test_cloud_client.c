/* test_cloud_client.c — host regression for vb_cloud_client: upload slot,
 * exactly-once done_cb, cancel + late response isolation, 408/502 retry
 * policy and final error mapping on a scripted transport. */
#include <stdio.h>
#include <string.h>

#include "vb_cloud_client.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL:%d: %s\n", __LINE__, #x); return 1; } } while (0)

#define MAX_REQ 8

typedef struct fake {
    char req[MAX_REQ][8192];
    unsigned req_len[MAX_REQ];
    unsigned requests;
    /* replies: one per connection attempt; the last one repeats */
    const char *replies[8];
    unsigned reply_count;
    unsigned reply_pos[8];
    unsigned reply_idx;
    unsigned open_calls, reads;
    int open_fail;
    int read_timeout_after; /* return VB_ERR_TIMEOUT after this many reads (0 = never) */
    unsigned reads_for_conn;
    void (*on_read)(void *arg);
    void *on_read_arg;
} fake_t;

static char reply_store[8][256];

/* "HTTP/1.1 <status> X\r\nContent-Length: n\r\n\r\n<body>" into reply_store[i] */
static const char *make_reply(unsigned slot, unsigned status, const char *body)
{
    snprintf(reply_store[slot], sizeof(reply_store[slot]),
             "HTTP/1.1 %u X\r\nContent-Type: application/json\r\nContent-Length: %u\r\n\r\n%s",
             status, (unsigned)strlen(body), body);
    return reply_store[slot];
}

static const char voice_body[] =
    "{\"version\":1,\"type\":\"voice_result\",\"session_id\":\"s1\",\"seq\":3,"
    "\"transcript\":\"hi\",\"answer\":\"yo\"}";

static int f_open(void *ctx, const char *host, uint16_t port, int tls,
                  uint32_t timeout_ms, void **conn)
{
    fake_t *f = ctx;
    (void)host; (void)port; (void)tls; (void)timeout_ms;
    f->open_calls++;
    if (f->open_fail) return VB_ERR_IO;
    if (f->open_calls > MAX_REQ) return VB_ERR_BUSY;
    f->requests = f->open_calls;
    f->req_len[f->requests - 1u] = 0u;
    f->reply_pos[f->reply_idx] = 0u;
    f->reads_for_conn = 0u;
    *conn = f;
    return VB_OK;
}

static int f_write(void *ctx, void *conn, const void *data, uint16_t len)
{
    fake_t *f = ctx;
    unsigned idx = f->requests - 1u;
    (void)conn;
    if (idx >= MAX_REQ) return VB_ERR_NO_MEM;
    if (f->req_len[idx] + len >= sizeof(f->req[idx])) return VB_ERR_NO_MEM;
    memcpy(f->req[idx] + f->req_len[idx], data, len);
    f->req_len[idx] += len;
    return VB_OK;
}

static int f_read(void *ctx, void *conn, void *buf, uint16_t cap, uint32_t timeout_ms, int *eof)
{
    fake_t *f = ctx;
    const char *reply;
    unsigned len, left, n;
    (void)conn; (void)timeout_ms;
    f->reads++;
    f->reads_for_conn++;
    if (f->on_read != NULL) f->on_read(f->on_read_arg);
    if (f->read_timeout_after && (int)f->reads_for_conn > f->read_timeout_after)
        return VB_ERR_TIMEOUT;
    if (f->reply_idx >= f->reply_count) return VB_ERR_IO;
    reply = f->replies[f->reply_idx];
    len = (unsigned)strlen(reply);
    left = len - f->reply_pos[f->reply_idx];
    if (left == 0u) { *eof = 1; return 0; }
    n = left < cap ? left : cap;
    if (n > 97u) n = 97u; /* fragment every reply */
    memcpy(buf, reply + f->reply_pos[f->reply_idx], n);
    f->reply_pos[f->reply_idx] += n;
    return (int)n;
}

static void f_close(void *ctx, void *conn)
{
    fake_t *f = ctx;
    (void)conn;
    /* advance to the next scripted reply when the current one was consumed */
    if (f->reply_idx < f->reply_count) {
        unsigned len = (unsigned)strlen(f->replies[f->reply_idx]);
        if (f->reply_pos[f->reply_idx] >= len && f->reply_idx + 1u < f->reply_count)
            f->reply_idx++;
    }
}

static const vb_http_transport_t fake_transport = { f_open, f_write, f_read, f_close };

typedef struct results {
    int calls;
    int last_status;
    uint16_t last_len;
    char last_json[VB_CLOUD_CLIENT_RESPONSE_MAX];
} results_t;

static void on_done(void *ctx, int status, const char *json, uint16_t len)
{
    results_t *r = ctx;
    r->calls++;
    r->last_status = status;
    r->last_len = len;
    if (json != NULL && len < sizeof(r->last_json)) {
        memcpy(r->last_json, json, len);
        r->last_json[len] = '\0';
    } else {
        r->last_json[0] = '\0';
    }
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

static uint8_t payload[21]; /* 41 samples -> ceil(41/2) = 21 bytes */

typedef struct ops_state {
    int woke;
    int locks;
    uint32_t slept_ms;
} ops_state_t;

static void o_lock(void *ctx) { ((ops_state_t *)ctx)->locks++; }
static void o_unlock(void *ctx) { (void)ctx; }
static void o_wake(void *ctx) { ((ops_state_t *)ctx)->woke++; }
static void o_sleep(void *ctx, uint32_t ms) { ((ops_state_t *)ctx)->slept_ms += ms; }

static const vb_cloud_client_ops_t client_ops = { o_lock, o_unlock, o_wake, o_sleep };

static vb_cloud_audio_meta_t make_meta(void)
{
    vb_cloud_audio_meta_t m;
    memset(&m, 0, sizeof(m));
    m.sample_rate = 8000u;
    m.sample_count = 41u;
    m.duration_ms = 6u;
    m.payload_bytes = 21u;
    m.seq = 3u;
    m.channels = 1u;
    m.profile = VB_CLOUD_PROFILE_LOW_COST;
    m.device_id = "xr872-0001";
    m.session_id = "s1";
    return m;
}

typedef struct msg_catch {
    int called;
    char body[256];
} msg_catch_t;

static void on_msg(void *ctx, vb_event_t ev, const void *data)
{
    msg_catch_t *m = ctx;
    if (ev != VB_EVENT_CLOUD_MESSAGE || data == NULL) return;
    m->called++;
    snprintf(m->body, sizeof(m->body), "%s", (const char *)data);
}

/* cancel from inside the read loop of the fake transport */
static void cancel_on_read(void *arg)
{
    vb_cloud_client_t *c = arg;
    (void)vb_cloud_client_cancel(c);
}

int main(void)
{
    vb_cloud_client_t client;
    fake_t f;
    ops_state_t ops;
    results_t res;
    src_t src;
    vb_cloud_audio_meta_t meta;
    vb_cloud_audio_source_t source;
    vb_cloud_cfg_t cfg;
    vb_cloud_client_stats_t st;
    unsigned i;
    int rc;
    const char *body;

    for (i = 0; i < sizeof(payload); ++i) payload[i] = (uint8_t)(i + 1u);
    meta = make_meta();
    src.data = payload; src.len = sizeof(payload); src.reads = 0u;
    source.read = src_read; source.ctx = &src;

    /* init + connect */
    memset(&f, 0, sizeof(f));
    memset(&ops, 0, sizeof(ops));
    memset(&res, 0, sizeof(res));
    CHECK(vb_cloud_client_init(&client, &fake_transport, &f, "tok", 2000u, NULL, NULL,
                               &client_ops, &ops, 100u) == VB_OK);
    cfg.gateway_url = "http://203.0.113.5/voice-buddy";
    cfg.device_id = "xr872-0001";
    cfg.ping_interval_ms = 0u;
    CHECK(vb_cloud_client_connect(&client, &cfg, NULL, NULL) == VB_OK);
    CHECK(strcmp(client.http.host, "203.0.113.5") == 0 && client.http.port == 80u);
    CHECK(strcmp(client.http.prefix, "/voice-buddy") == 0);
    CHECK(strcmp(client.http.device_id, "xr872-0001") == 0);
    CHECK(strcmp(client.http.token, "tok") == 0);
    CHECK(vb_cloud_client_connect(&client, &cfg, NULL, NULL) == VB_OK);
    CHECK(strcmp(client.http.token, "tok") == 0);
    CHECK(vb_cloud_client_connect(&client, NULL, NULL, NULL) == VB_ERR_INVALID_ARG);

    /* a good upload: queued, processed, exactly one VB_OK completion */
    f.replies[0] = make_reply(0, 200u, voice_body); f.reply_count = 1u;
    rc = vb_cloud_client_upload(&client, &meta, &source, on_done, &res);
    CHECK(rc == VB_OK && ops.woke == 1 && res.calls == 0);
    CHECK(vb_cloud_client_busy(&client) == 1);
    CHECK(vb_cloud_client_process(&client) == VB_OK);
    CHECK(res.calls == 1 && res.last_status == VB_OK);
    CHECK(res.last_len == strlen(voice_body));
    CHECK(strstr(res.last_json, "\"voice_result\"") != NULL);
    CHECK(vb_cloud_client_busy(&client) == 0);
    CHECK(vb_cloud_client_process(&client) == VB_ERR_NOT_READY);
    CHECK(res.calls == 1);
    CHECK(f.requests == 1u && strncmp(f.req[0], "POST /voice-buddy/v1/audio HTTP/1.1\r\n", 37) == 0);
    CHECK(strstr(f.req[0], "Connection: close\r\n") != NULL);
    CHECK(strstr(f.req[0], "Authorization: Bearer tok\r\n") != NULL);
    CHECK(strstr(f.req[0], "Content-Length: 21\r\n") != NULL);
    body = strstr(f.req[0], "\r\n\r\n") + 4;
    CHECK(f.req_len[0] == (unsigned)(body - f.req[0]) + sizeof(payload));
    CHECK(memcmp(body, payload, sizeof(payload)) == 0);

    /* metadata copy: the caller's strings can change right after upload() */
    {
        char dev[16], ses[8];
        memset(&f, 0, sizeof(f));
        f.replies[0] = make_reply(0, 200u, voice_body); f.reply_count = 1u;
        strcpy(dev, "dev-A"); strcpy(ses, "s9");
        meta.device_id = dev; meta.session_id = ses;
        res.calls = 0;
        CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
        strcpy(dev, "gone"); strcpy(ses, "xx");
        CHECK(vb_cloud_client_process(&client) == VB_OK);
        CHECK(res.calls == 1 && res.last_status == VB_OK);
        CHECK(strstr(f.req[0], "X-VB-Device-Id: dev-A\r\n") != NULL);
        CHECK(strstr(f.req[0], "X-VB-Session-Id: s9\r\n") != NULL);
        meta = make_meta();
    }

    /* second upload while busy is rejected without a callback */
    memset(&f, 0, sizeof(f));
    f.replies[0] = make_reply(0, 200u, voice_body); f.reply_count = 1u;
    memset(&res, 0, sizeof(res));
    {
        results_t res2;
        memset(&res2, 0, sizeof(res2));
        CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
        CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res2) == VB_ERR_BUSY);
        CHECK(res2.calls == 0);
    }
    CHECK(vb_cloud_client_process(&client) == VB_OK);
    CHECK(res.calls == 1 && res.last_status == VB_OK);

    /* cancel while queued: done_cb(VB_ERR_CANCELED) without a request */
    memset(&f, 0, sizeof(f));
    res.calls = 0; res.last_status = 0;
    ops.woke = 0;
    CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
    CHECK(vb_cloud_client_cancel(&client) == VB_OK);
    CHECK(ops.woke == 2);
    CHECK(vb_cloud_client_process(&client) == VB_OK);
    CHECK(res.calls == 1 && res.last_status == VB_ERR_CANCELED && res.last_len == 0u);
    CHECK(f.requests == 0u);
    CHECK(vb_cloud_client_cancel(&client) == VB_ERR_STATE);

    /* cancel while the response is being read: the transaction stops with
     * VB_ERR_CANCELED and the late reply is never delivered */
    memset(&f, 0, sizeof(f));
    f.replies[0] = make_reply(0, 200u, voice_body); f.reply_count = 1u;
    f.on_read = cancel_on_read; f.on_read_arg = &client;
    res.calls = 0;
    CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
    CHECK(vb_cloud_client_process(&client) == VB_OK);
    CHECK(res.calls == 1 && res.last_status == VB_ERR_CANCELED && res.last_len == 0u);
    CHECK(f.requests == 1u);
    f.on_read = NULL;
    CHECK(vb_cloud_client_busy(&client) == 0);

    /* HTTP 408: retried once, second attempt succeeds; same seq, body from offset 0 */
    memset(&f, 0, sizeof(f));
    f.replies[0] = make_reply(0, 408u, "{\"error\":\"audio_timeout\"}");
    f.replies[1] = make_reply(1, 200u, voice_body);
    f.reply_count = 2u;
    memset(&res, 0, sizeof(res));
    memset(&ops, 0, sizeof(ops));
    src.reads = 0u;
    CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
    CHECK(vb_cloud_client_process(&client) == VB_OK);
    CHECK(res.calls == 1 && res.last_status == VB_OK);
    CHECK(f.requests == 2u);
    CHECK(ops.slept_ms == 100u); /* one backoff slice of retry_backoff_ms */
    {
        const char *b0 = strstr(f.req[0], "\r\n\r\n") + 4;
        const char *b1 = strstr(f.req[1], "\r\n\r\n") + 4;
        CHECK(memcmp(b0, payload, sizeof(payload)) == 0);
        CHECK(memcmp(b1, payload, sizeof(payload)) == 0);
        CHECK(strstr(f.req[1], "X-VB-Seq: 3\r\n") != NULL);
    }
    CHECK(src.reads >= 2u);
    vb_cloud_client_stats(&client, &st);
    CHECK(st.uploads >= 1u && st.retries >= 1u && st.completed_ok >= 1u);

    /* HTTP 502: retried once with a doubled backoff; a second 502 is final */
    memset(&f, 0, sizeof(f));
    f.replies[0] = make_reply(0, 502u, "{\"error\":\"asr_unavailable\"}");
    f.replies[1] = make_reply(1, 502u, "{\"error\":\"asr_unavailable\"}");
    f.reply_count = 2u;
    memset(&res, 0, sizeof(res));
    memset(&ops, 0, sizeof(ops));
    {
        unsigned before = client.stats.retries;
        CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
        CHECK(vb_cloud_client_process(&client) == VB_OK);
        CHECK(client.stats.retries == before + 1u);
    }
    CHECK(res.calls == 1 && res.last_status == VB_ERR_CLOUD_HTTP(502u));
    CHECK(strstr(res.last_json, "asr_unavailable") != NULL);
    CHECK(f.requests == 2u);
    CHECK(ops.slept_ms == 200u); /* 502 wait = 2 x retry_backoff_ms */

    /* HTTP 502 followed by 200: one retry, success */
    memset(&f, 0, sizeof(f));
    f.replies[0] = make_reply(0, 502u, "{}");
    f.replies[1] = make_reply(1, 200u, voice_body);
    f.reply_count = 2u;
    memset(&res, 0, sizeof(res));
    CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
    CHECK(vb_cloud_client_process(&client) == VB_OK);
    CHECK(res.calls == 1 && res.last_status == VB_OK && f.requests == 2u);

    /* 400 / 401 / 413 / 429 are final: no retry, error body passed to done_cb */
    {
        static const uint16_t finals[] = { 400u, 401u, 413u, 429u };
        unsigned k;
        for (k = 0; k < sizeof(finals) / sizeof(finals[0]); ++k) {
            char body_err[32];
            snprintf(body_err, sizeof(body_err), "{\"error\":\"e%u\"}", (unsigned)finals[k]);
            memset(&f, 0, sizeof(f));
            f.replies[0] = make_reply(0, finals[k], body_err); f.reply_count = 1u;
            memset(&res, 0, sizeof(res));
            CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
            CHECK(vb_cloud_client_process(&client) == VB_OK);
            CHECK(res.calls == 1 && res.last_status == VB_ERR_CLOUD_HTTP(finals[k]));
            CHECK(f.requests == 1u);
            CHECK(strstr(res.last_json, "\"error\"") != NULL);
        }
    }

    /* connect failure: one completion with the transport status, no retry */
    memset(&f, 0, sizeof(f));
    f.open_fail = 1;
    memset(&res, 0, sizeof(res));
    CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
    CHECK(vb_cloud_client_process(&client) == VB_OK);
    CHECK(res.calls == 1 && res.last_status == VB_ERR_IO && res.last_len == 0u);

    /* invalid metadata is refused before a slot is taken */
    {
        vb_cloud_audio_meta_t bad = make_meta();
        bad.device_id = "bad id";
        CHECK(vb_cloud_client_upload(&client, &bad, &source, on_done, &res) == VB_ERR_INVALID_ARG);
        CHECK(vb_cloud_client_busy(&client) == 0);
    }

    /* send/ping/connect while an upload is in flight are refused */
    memset(&f, 0, sizeof(f));
    f.replies[0] = make_reply(0, 200u, voice_body); f.reply_count = 1u;
    CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
    CHECK(vb_cloud_client_send(&client, "{\"a\":1}", 7u) == VB_ERR_BUSY);
    CHECK(vb_cloud_client_ping(&client) == VB_ERR_BUSY);
    CHECK(vb_cloud_client_connect(&client, &cfg, NULL, NULL) == VB_ERR_BUSY);
    CHECK(vb_cloud_client_process(&client) == VB_OK);

    /* chat: POST <prefix>/v1/chat and on_message invoked with the body */
    {
        msg_catch_t msg;
        const char *chat_body =
            "{\"version\":1,\"type\":\"chat_result\",\"session_id\":\"s1\",\"seq\":1,"
            "\"answer\":\"ok\"}";
        memset(&msg, 0, sizeof(msg));
        memset(&f, 0, sizeof(f));
        f.replies[0] = make_reply(0, 200u, chat_body); f.reply_count = 1u;
        CHECK(vb_cloud_client_connect(&client, &cfg, on_msg, &msg) == VB_OK);
        CHECK(vb_cloud_client_send(&client, "{\"a\":1}", 7u) == VB_OK);
        CHECK(msg.called == 1 && strcmp(msg.body, chat_body) == 0);
        CHECK(f.requests == 1u);
        CHECK(strncmp(f.req[0], "POST /voice-buddy/v1/chat HTTP/1.1\r\n", 36) == 0);
        /* a body that is not a chat_result fails the send */
        memset(&f, 0, sizeof(f));
        f.replies[0] = make_reply(0, 200u, "hello"); f.reply_count = 1u;
        msg.called = 0;
        CHECK(vb_cloud_client_send(&client, "{\"a\":1}", 7u) == VB_ERR_IO);
        CHECK(msg.called == 0);
        /* non-200 chat status is mapped to the HTTP error */
        memset(&f, 0, sizeof(f));
        f.replies[0] = make_reply(0, 401u, "{\"error\":\"unauthorized\"}"); f.reply_count = 1u;
        CHECK(vb_cloud_client_send(&client, "{\"a\":1}", 7u) == VB_ERR_CLOUD_HTTP(401u));
        CHECK(vb_cloud_client_connect(&client, &cfg, NULL, NULL) == VB_OK);
    }

    /* 100 rounds: resources are returned, exactly one completion each */
    {
        unsigned round;
        for (round = 0; round < 100u; ++round) {
            memset(&f, 0, sizeof(f));
            f.replies[0] = make_reply(0, 200u, voice_body); f.reply_count = 1u;
            memset(&res, 0, sizeof(res));
            CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
            CHECK(vb_cloud_client_process(&client) == VB_OK);
            CHECK(res.calls == 1 && res.last_status == VB_OK);
            CHECK(vb_cloud_client_busy(&client) == 0);
        }
    }

    /* disconnect while queued reports canceled on the next process */
    memset(&f, 0, sizeof(f));
    res.calls = 0;
    CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_OK);
    vb_cloud_client_disconnect(&client);
    CHECK(vb_cloud_client_process(&client) == VB_OK);
    CHECK(res.calls == 1 && res.last_status == VB_ERR_CANCELED);
    CHECK(vb_cloud_client_upload(&client, &meta, &source, on_done, &res) == VB_ERR_NOT_READY);

    puts("PASS: vb_cloud_client (upload slot, cancel, retry, error mapping, 100 rounds)");
    return 0;
}
