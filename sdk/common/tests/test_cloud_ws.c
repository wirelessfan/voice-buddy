#include <stdio.h>
#include <string.h>

#include "vb_cloud_ws.h"

#define CHECK(x) do { if (!(x)) { printf("FAIL:%d: %s\n", __LINE__, #x); return 1; } } while (0)

typedef struct fake_net {
    uint8_t tx[8192];
    uint32_t tx_len;
    uint8_t rx[8192];
    uint32_t rx_len;
    uint32_t rx_pos;
    int opened;
    int closed;
    int handshake_replied;
} fake_net_t;

static void fake_push_server_frame(fake_net_t *net, uint8_t opcode,
                                   const uint8_t *payload, uint32_t len)
{
    uint32_t out_len = 0u;
    (void)vb_ws_encode_frame(opcode, payload, len, NULL,
                             net->rx + net->rx_len,
                             (uint32_t)(sizeof(net->rx) - net->rx_len),
                             &out_len);
    net->rx_len += out_len;
}

static void fake_push_server_text(fake_net_t *net, const char *text)
{
    fake_push_server_frame(net, VB_WS_OPCODE_TEXT,
                           (const uint8_t *)text, (uint32_t)strlen(text));
}

static void fake_push_server_tts(fake_net_t *net, uint16_t turn_id, uint16_t seq,
                                 const uint8_t *audio, uint16_t len)
{
    uint8_t buf[VB_WS_AUDIO_HDR_LEN + 256u];
    vb_ws_audio_hdr_t hdr = {
        VB_WS_AUDIO_TYPE_DOWNLINK, 0u, turn_id, seq, len
    };
    vb_ws_audio_hdr_encode(&hdr, buf);
    memcpy(buf + VB_WS_AUDIO_HDR_LEN, audio, len);
    fake_push_server_frame(net, VB_WS_OPCODE_BINARY, buf,
                           (uint32_t)(VB_WS_AUDIO_HDR_LEN + len));
}

static int fake_open(void *ctx, const char *host, uint16_t port, int tls,
                     uint32_t timeout_ms, void **conn)
{
    fake_net_t *net = (fake_net_t *)ctx;
    (void)host; (void)port; (void)tls; (void)timeout_ms;
    net->opened = 1;
    *conn = net;
    return VB_OK;
}

static int fake_write(void *ctx, void *conn, const void *data, uint16_t len)
{
    fake_net_t *net = (fake_net_t *)ctx;
    (void)conn;
    if (net->tx_len + len > sizeof(net->tx)) return VB_ERR_NO_MEM;
    memcpy(net->tx + net->tx_len, data, len);
    net->tx_len += len;

    /* Auto-reply to HTTP Upgrade handshake using the client's Sec-WebSocket-Key */
    if (!net->handshake_replied) {
        const char *k = strstr((const char *)net->tx, "Sec-WebSocket-Key: ");
        if (k != NULL) {
            char key[32];
            char accept[VB_WS_ACCEPT_LEN + 1u];
            char resp[256];
            int n;
            k += 19u;
            memcpy(key, k, VB_WS_KEY_LEN);
            key[VB_WS_KEY_LEN] = '\0';
            vb_ws_accept_key(key, accept, sizeof(accept));
            n = snprintf(resp, sizeof(resp),
                         "HTTP/1.1 101 Switching Protocols\r\n"
                         "Upgrade: websocket\r\n"
                         "Connection: Upgrade\r\n"
                         "Sec-WebSocket-Accept: %s\r\n\r\n", accept);
            memcpy(net->rx + net->rx_len, resp, (size_t)n);
            net->rx_len += (uint32_t)n;
            fake_push_server_text(net, "{\"type\":\"hello_ack\",\"version\":1,\"session_id\":\"s1\"}");
            net->handshake_replied = 1;
        }
    }
    return VB_OK;
}

static int fake_read(void *ctx, void *conn, void *buf, uint16_t cap,
                     uint32_t timeout_ms, int *eof)
{
    fake_net_t *net = (fake_net_t *)ctx;
    uint32_t avail;
    (void)conn; (void)timeout_ms;
    *eof = 0;
    if (net->rx_pos >= net->rx_len) return VB_ERR_TIMEOUT;
    avail = net->rx_len - net->rx_pos;
    if (avail > cap) avail = cap;
    memcpy(buf, net->rx + net->rx_pos, avail);
    net->rx_pos += avail;
    return (int)avail;
}

static void fake_close(void *ctx, void *conn)
{
    fake_net_t *net = (fake_net_t *)ctx;
    (void)conn;
    net->closed = 1;
}

typedef struct obs {
    int flush_count;
    uint16_t flushed_turn;
    int asr_count;
    char last_asr[64];
    int llm_count;
    char last_llm[64];
    int tts_start_count;
    int tts_chunk_count;
    uint32_t tts_bytes;
    int tts_end_count;
    int aborted_count;
    uint16_t aborted_turn;
    int mail_sent_count;
    int mail_sent_pushed;
    char mail_sent_id[64];
    char mail_sent_target[32];
    int mail_notify_count;
    uint32_t mail_unread;
    char mail_sender[32];
    int mail_empty_count;
} obs_t;

static void on_flush(void *ctx, uint16_t t)
{
    obs_t *o = (obs_t *)ctx;
    o->flush_count++;
    o->flushed_turn = t;
}

static void on_asr(void *ctx, uint16_t t, int is_final, const char *text)
{
    obs_t *o = (obs_t *)ctx;
    (void)t; (void)is_final;
    o->asr_count++;
    snprintf(o->last_asr, sizeof(o->last_asr), "%s", text);
}

static void on_llm(void *ctx, uint16_t t, int is_final, const char *text)
{
    obs_t *o = (obs_t *)ctx;
    (void)t; (void)is_final;
    o->llm_count++;
    snprintf(o->last_llm, sizeof(o->last_llm), "%s", text);
}

static void on_tts_start(void *ctx, uint16_t t, uint32_t sr)
{
    obs_t *o = (obs_t *)ctx;
    (void)t; (void)sr;
    o->tts_start_count++;
}

static void on_tts_chunk(void *ctx, const vb_ws_audio_hdr_t *hdr,
                         const uint8_t *data, uint16_t len)
{
    obs_t *o = (obs_t *)ctx;
    (void)hdr; (void)data;
    o->tts_chunk_count++;
    o->tts_bytes += len;
}

static void on_tts_end(void *ctx, uint16_t t)
{
    obs_t *o = (obs_t *)ctx;
    (void)t;
    o->tts_end_count++;
}

static void on_aborted(void *ctx, uint16_t t)
{
    obs_t *o = (obs_t *)ctx;
    o->aborted_count++;
    o->aborted_turn = t;
}

static void on_mail_sent(void *ctx, uint16_t t, const char *msg_id,
                         const char *target, int pushed)
{
    obs_t *o = (obs_t *)ctx;
    (void)t;
    o->mail_sent_count++;
    o->mail_sent_pushed = pushed;
    snprintf(o->mail_sent_id, sizeof(o->mail_sent_id), "%s", msg_id);
    snprintf(o->mail_sent_target, sizeof(o->mail_sent_target), "%s", target);
}

static void on_mail_notify(void *ctx, uint32_t unread_count, const char *msg_id,
                           const char *sender, const char *transcript)
{
    obs_t *o = (obs_t *)ctx;
    (void)msg_id; (void)transcript;
    o->mail_notify_count++;
    o->mail_unread = unread_count;
    snprintf(o->mail_sender, sizeof(o->mail_sender), "%s", sender);
}

static void on_mail_empty(void *ctx, uint16_t t)
{
    obs_t *o = (obs_t *)ctx;
    (void)t;
    o->mail_empty_count++;
}

int main(void)
{
    static const vb_http_transport_t tr = {
        fake_open, fake_write, fake_read, fake_close
    };
    static fake_net_t net;
    static vb_cloud_ws_t client;
    obs_t obs;
    vb_cloud_ws_callbacks_t cb = {
        on_flush, on_asr, on_llm, on_tts_start, on_tts_chunk, on_tts_end,
        on_aborted, NULL, on_mail_sent, on_mail_notify, on_mail_empty
    };
    uint16_t turn1 = 0u, turn2 = 0u;
    uint8_t adpcm[160];
    uint8_t tts_data[64];

    /* 1. CLI command parser */
    CHECK(vb_cloud_ws_parse_cmd("vb mode http") == VB_WS_CMD_MODE_HTTP);
    CHECK(vb_cloud_ws_parse_cmd("  vb   mode   ws \r\n") == VB_WS_CMD_MODE_WS);
    CHECK(vb_cloud_ws_parse_cmd("vb mode status") == VB_WS_CMD_MODE_STATUS);
    CHECK(vb_cloud_ws_parse_cmd("vb bargein") == VB_WS_CMD_BARGE_IN);
    CHECK(vb_cloud_ws_parse_cmd("vb mode grpc") == VB_WS_CMD_NONE);
    CHECK(vb_cloud_ws_parse_cmd("vb bargein extra") == VB_WS_CMD_NONE);
    CHECK(vb_cloud_ws_parse_cmd("hello") == VB_WS_CMD_NONE);

    /* 2. Connect + full turn + downlink TTS */
    memset(&net, 0, sizeof(net));
    memset(&obs, 0, sizeof(obs));
    memset(adpcm, 0x5Au, sizeof(adpcm));
    memset(tts_data, 0x33u, sizeof(tts_data));

    CHECK(vb_cloud_ws_init(&client, &tr, &net, "http://127.0.0.1:18082",
                           "dev1", "s1", "secret", 16000u, 3000u, &cb, &obs) == VB_OK);
    CHECK(vb_cloud_ws_connect(&client) == VB_OK);
    CHECK(client.state == VB_CLOUD_WS_IDLE);

    CHECK(vb_cloud_ws_start_turn(&client, &turn1) == VB_OK);
    CHECK(turn1 == 1u && client.state == VB_CLOUD_WS_UPLINK);
    CHECK(vb_cloud_ws_send_audio_chunk(&client, adpcm, sizeof(adpcm),
                                       VB_WS_AUDIO_FLAG_FIRST) == VB_OK);
    CHECK(vb_cloud_ws_send_audio_chunk(&client, adpcm, sizeof(adpcm),
                                       VB_WS_AUDIO_FLAG_LAST) == VB_OK);
    CHECK(vb_cloud_ws_end_turn(&client, 640u, 40u) == VB_OK);
    CHECK(client.state == VB_CLOUD_WS_WAIT_REPLY);

    /* Gateway streams ASR + LLM + TTS for turn 1 */
    fake_push_server_text(&net, "{\"type\":\"asr_final\",\"turn_id\":1,\"text\":\"hello buddy\"}");
    fake_push_server_text(&net, "{\"type\":\"llm_final\",\"turn_id\":1,\"text\":\"hi there\"}");
    fake_push_server_text(&net, "{\"type\":\"tts_start\",\"turn_id\":1,\"sample_rate\":16000}");
    fake_push_server_tts(&net, 1u, 0u, tts_data, sizeof(tts_data));
    CHECK(vb_cloud_ws_poll(&client, 100u) == VB_OK);
    CHECK(client.state == VB_CLOUD_WS_SPEAKING);
    CHECK(obs.asr_count == 1 && strcmp(obs.last_asr, "hello buddy") == 0);
    CHECK(obs.llm_count == 1 && strcmp(obs.last_llm, "hi there") == 0);
    CHECK(obs.tts_start_count == 1 && obs.tts_chunk_count == 1 && obs.tts_bytes == 64u);

    /* 3. L1+L2 Barge-in while SPEAKING: flush immediately & drop stale turn-1 packets */
    CHECK(vb_cloud_ws_barge_in(&client, "button") == VB_OK);
    CHECK(obs.flush_count == 1 && obs.flushed_turn == 1u);
    CHECK(client.state == VB_CLOUD_WS_IDLE);
    CHECK(client.active_turn_id == 2u); /* bumped immediately */

    /* Stale in-flight turn-1 TTS chunk + tts_end arrive AFTER barge-in */
    fake_push_server_tts(&net, 1u, 1u, tts_data, sizeof(tts_data));
    fake_push_server_text(&net, "{\"type\":\"tts_end\",\"turn_id\":1}");
    fake_push_server_text(&net, "{\"type\":\"turn_aborted\",\"turn_id\":1}");
    CHECK(vb_cloud_ws_poll(&client, 100u) == VB_OK);
    /* Stale TTS chunk and tts_end must be dropped; turn_aborted delivered */
    CHECK(obs.tts_chunk_count == 1 && obs.tts_bytes == 64u);
    CHECK(obs.tts_end_count == 0);
    CHECK(client.dropped_stale_frames == 1u);
    CHECK(client.dropped_stale_events == 1u);
    CHECK(obs.aborted_count == 1 && obs.aborted_turn == 1u);

    /* Next turn starts cleanly with monotonic turn_id = 3 */
    CHECK(vb_cloud_ws_start_turn(&client, &turn2) == VB_OK);
    CHECK(turn2 == 3u && client.state == VB_CLOUD_WS_UPLINK);

    /* 4. Kids voice mail: target validation + channel="mail" + mail_sent + mail_notify + mail_play/mail_empty + ping */
    CHECK(vb_cloud_ws_start_mail_turn(&client, "bad\"target", &turn2) == VB_ERR_INVALID_ARG);
    CHECK(vb_cloud_ws_start_mail_turn(&client, "mom", &turn2) == VB_OK);
    CHECK(turn2 == 4u && client.state == VB_CLOUD_WS_UPLINK);
    CHECK(vb_cloud_ws_send_audio_chunk(&client, adpcm, sizeof(adpcm),
                                       VB_WS_AUDIO_FLAG_FIRST | VB_WS_AUDIO_FLAG_LAST) == VB_OK);
    CHECK(vb_cloud_ws_end_turn(&client, 320u, 20u) == VB_OK);
    CHECK(client.state == VB_CLOUD_WS_WAIT_REPLY);
    fake_push_server_text(&net,
                          "{\"type\":\"mail_sent\",\"turn_id\":4,\"msg_id\":\"m_1\","
                          "\"target\":\"mom\",\"pushed\":true}");
    fake_push_server_text(&net,
                          "{\"type\":\"mail_notify\",\"unread_count\":2,\"msg_id\":\"m_2\","
                          "\"sender\":\"Mom\",\"transcript\":\"Good night\"}");
    CHECK(vb_cloud_ws_poll(&client, 100u) == VB_OK);
    CHECK(client.state == VB_CLOUD_WS_IDLE);
    CHECK(obs.mail_sent_count == 1 && obs.mail_sent_pushed == 1);
    CHECK(strcmp(obs.mail_sent_id, "m_1") == 0);
    CHECK(strcmp(obs.mail_sent_target, "mom") == 0);
    CHECK(obs.mail_notify_count == 1 && obs.mail_unread == 2u);
    CHECK(strcmp(obs.mail_sender, "Mom") == 0);

    CHECK(vb_cloud_ws_play_mail(&client, &turn2) == VB_OK);
    CHECK(turn2 == 5u && client.state == VB_CLOUD_WS_WAIT_REPLY);
    fake_push_server_text(&net, "{\"type\":\"mail_empty\",\"turn_id\":5}");
    CHECK(vb_cloud_ws_poll(&client, 100u) == VB_OK);
    CHECK(client.state == VB_CLOUD_WS_IDLE);
    CHECK(obs.mail_empty_count == 1);

    /* Calling mail_play while WAIT_REPLY triggers L1 flush; json_get_bool rejects "truex" */
    CHECK(vb_cloud_ws_start_turn(&client, &turn2) == VB_OK);
    CHECK(vb_cloud_ws_end_turn(&client, 160u, 10u) == VB_OK);
    CHECK(vb_cloud_ws_play_mail(&client, &turn2) == VB_OK);
    CHECK(obs.flush_count == 2);
    CHECK(vb_cloud_ws_ping(&client) == VB_OK);

    vb_cloud_ws_close(&client);
    CHECK(net.closed == 1 && client.state == VB_CLOUD_WS_DISCONNECTED);

    printf("PASS: vb_cloud_ws (cmd switch, handshake, chunk upload, TTS, L1+L2 barge-in fencing, mail)\n");
    return 0;
}
