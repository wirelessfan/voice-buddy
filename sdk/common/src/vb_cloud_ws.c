/* vb_cloud_ws.c — pure C99 streaming WebSocket voice client with L1+L2 barge-in. */
#include "vb_cloud_ws.h"

#include <stdio.h>
#include <string.h>

/* ---- CLI command parser ---- */

static int is_ws_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static const char *skip_spaces(const char *s)
{
    while (*s != '\0' && is_ws_space(*s)) s++;
    return s;
}

static int next_token(const char **p, char *tok, size_t tok_cap)
{
    const char *s = skip_spaces(*p);
    size_t len = 0u;

    if (*s == '\0') {
        *p = s;
        return 0;
    }
    while (s[len] != '\0' && !is_ws_space(s[len])) len++;
    if (len + 1u > tok_cap) return -1;
    memcpy(tok, s, len);
    tok[len] = '\0';
    *p = s + len;
    return 1;
}

vb_ws_cmd_kind_t vb_cloud_ws_parse_cmd(const char *line)
{
    const char *p;
    char t0[16], t1[16], t2[16], extra[8];

    if (line == NULL) return VB_WS_CMD_NONE;
    p = line;
    if (next_token(&p, t0, sizeof(t0)) != 1 || strcmp(t0, "vb") != 0)
        return VB_WS_CMD_NONE;
    if (next_token(&p, t1, sizeof(t1)) != 1)
        return VB_WS_CMD_NONE;

    if (strcmp(t1, "bargein") == 0) {
        if (next_token(&p, extra, sizeof(extra)) != 0) return VB_WS_CMD_NONE;
        return VB_WS_CMD_BARGE_IN;
    }
    if (strcmp(t1, "mode") == 0) {
        if (next_token(&p, t2, sizeof(t2)) != 1) return VB_WS_CMD_NONE;
        if (next_token(&p, extra, sizeof(extra)) != 0) return VB_WS_CMD_NONE;
        if (strcmp(t2, "http") == 0) return VB_WS_CMD_MODE_HTTP;
        if (strcmp(t2, "ws") == 0) return VB_WS_CMD_MODE_WS;
        if (strcmp(t2, "status") == 0) return VB_WS_CMD_MODE_STATUS;
    }
    return VB_WS_CMD_NONE;
}

/* ---- URL parser (http/https/ws/wss + optional prefix) ---- */

static int parse_ws_url(const char *url, char *host, size_t host_cap,
                        uint16_t *port, uint8_t *tls,
                        char *path, size_t path_cap)
{
    const char *p;
    const char *slash;
    const char *colon = NULL;
    size_t host_len;
    size_t prefix_len = 0u;
    uint16_t default_port;

    if (url == NULL) return VB_ERR_INVALID_ARG;
    if (strncmp(url, "http://", 7u) == 0) {
        *tls = 0u;
        default_port = 80u;
        p = url + 7u;
    } else if (strncmp(url, "https://", 8u) == 0) {
        *tls = 1u;
        default_port = 443u;
        p = url + 8u;
    } else if (strncmp(url, "ws://", 5u) == 0) {
        *tls = 0u;
        default_port = 80u;
        p = url + 5u;
    } else if (strncmp(url, "wss://", 6u) == 0) {
        *tls = 1u;
        default_port = 443u;
        p = url + 6u;
    } else {
        return VB_ERR_INVALID_ARG;
    }

    slash = strchr(p, '/');
    {
        const char *auth_end = (slash != NULL) ? slash : (p + strlen(p));
        const char *q;
        for (q = p; q < auth_end; q++) {
            if (*q == ':') colon = q;
        }
        host_len = (colon != NULL) ? (size_t)(colon - p) : (size_t)(auth_end - p);
        if (host_len == 0u || host_len >= host_cap) return VB_ERR_INVALID_ARG;
        memcpy(host, p, host_len);
        host[host_len] = '\0';

        if (colon != NULL) {
            uint32_t val = 0u;
            const char *d = colon + 1u;
            if (d == auth_end) return VB_ERR_INVALID_ARG;
            while (d < auth_end) {
                if (*d < '0' || *d > '9') return VB_ERR_INVALID_ARG;
                val = val * 10u + (uint32_t)(*d - '0');
                if (val > 65535u) return VB_ERR_INVALID_ARG;
                d++;
            }
            if (val == 0u) return VB_ERR_INVALID_ARG;
            *port = (uint16_t)val;
        } else {
            *port = default_port;
        }
    }

    if (slash != NULL) {
        prefix_len = strlen(slash);
        while (prefix_len > 0u && slash[prefix_len - 1u] == '/') prefix_len--;
    }
    if (prefix_len >= 6u && memcmp(slash + prefix_len - 6u, "/v1/ws", 6u) == 0) {
        if (prefix_len >= path_cap) return VB_ERR_INVALID_ARG;
        memcpy(path, slash, prefix_len);
        path[prefix_len] = '\0';
    } else {
        int n = snprintf(path, path_cap, "%.*s/v1/ws", (int)prefix_len,
                         (slash != NULL) ? slash : "");
        if (n < 0 || (size_t)n >= path_cap) return VB_ERR_INVALID_ARG;
    }
    return VB_OK;
}

/* ---- Minimal deterministic PRNG for RFC 6455 masking key ---- */

static void next_mask(vb_cloud_ws_t *client, uint8_t mask[4])
{
    uint32_t x = client->mask_seed;
    if (x == 0u) x = 0xA5C35A3Cu;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    client->mask_seed = x;
    mask[0] = (uint8_t)(x & 0xFFu);
    mask[1] = (uint8_t)((x >> 8) & 0xFFu);
    mask[2] = (uint8_t)((x >> 16) & 0xFFu);
    mask[3] = (uint8_t)((x >> 24) & 0xFFu);
}

static uint16_t bump_turn_id(uint16_t cur)
{
    uint16_t next = (uint16_t)(cur + 1u);
    return (next == 0u) ? 1u : next;
}

/* ---- Minimal flat JSON extractors for gateway control messages ---- */

static int json_get_string(const char *json, uint32_t len, const char *key,
                           char *out, size_t out_cap)
{
    char pat[40];
    size_t pat_len;
    uint32_t i;

    if (out == NULL || out_cap == 0u) return 0;
    out[0] = '\0';
    {
        int n = snprintf(pat, sizeof(pat), "\"%s\"", key);
        if (n <= 0 || (size_t)n >= sizeof(pat)) return 0;
        pat_len = (size_t)n;
    }

    for (i = 0u; i + pat_len < len; i++) {
        uint32_t p;
        size_t o = 0u;
        if (memcmp(json + i, pat, pat_len) != 0) continue;
        p = i + (uint32_t)pat_len;
        while (p < len && (json[p] == ' ' || json[p] == '\t')) p++;
        if (p >= len || json[p] != ':') continue;
        p++;
        while (p < len && (json[p] == ' ' || json[p] == '\t')) p++;
        if (p >= len || json[p] != '"') return 0;
        p++;
        while (p < len && json[p] != '"') {
            char ch = json[p++];
            if (ch == '\\' && p < len) {
                char esc = json[p++];
                if (esc == 'n') ch = '\n';
                else if (esc == 'r') ch = '\r';
                else if (esc == 't') ch = '\t';
                else ch = esc;
            }
            if (o + 1u < out_cap) out[o++] = ch;
        }
        out[o] = '\0';
        return 1;
    }
    return 0;
}

static int json_get_uint32(const char *json, uint32_t len, const char *key,
                           uint32_t *out)
{
    char pat[40];
    size_t pat_len;
    uint32_t i;

    if (out == NULL) return 0;
    {
        int n = snprintf(pat, sizeof(pat), "\"%s\"", key);
        if (n <= 0 || (size_t)n >= sizeof(pat)) return 0;
        pat_len = (size_t)n;
    }

    for (i = 0u; i + pat_len < len; i++) {
        uint32_t p;
        uint32_t val = 0u;
        int digits = 0;
        if (memcmp(json + i, pat, pat_len) != 0) continue;
        p = i + (uint32_t)pat_len;
        while (p < len && (json[p] == ' ' || json[p] == '\t')) p++;
        if (p >= len || json[p] != ':') continue;
        p++;
        while (p < len && (json[p] == ' ' || json[p] == '\t')) p++;
        while (p < len && json[p] >= '0' && json[p] <= '9') {
            val = val * 10u + (uint32_t)(json[p] - '0');
            digits = 1;
            p++;
        }
        if (!digits) return 0;
        *out = val;
        return 1;
    }
    return 0;
}

static int is_ident_char(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static int is_valid_mail_target(const char *s)
{
    size_t i = 0u;
    if (s == NULL || s[0] == '\0') return 0;
    while (s[i] != '\0') {
        char c = s[i];
        int ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                 c == ':' || c == '-';
        if (!ok || i >= 32u) return 0;
        i++;
    }
    return 1;
}

static int json_get_bool(const char *json, uint32_t len, const char *key, int *out)
{
    char pat[40];
    size_t pat_len;
    uint32_t i;

    if (out == NULL) return 0;
    *out = 0;
    {
        int n = snprintf(pat, sizeof(pat), "\"%s\"", key);
        if (n <= 0 || (size_t)n >= sizeof(pat)) return 0;
        pat_len = (size_t)n;
    }

    for (i = 0u; i + pat_len < len; i++) {
        uint32_t p;
        if (memcmp(json + i, pat, pat_len) != 0) continue;
        p = i + (uint32_t)pat_len;
        while (p < len && (json[p] == ' ' || json[p] == '\t')) p++;
        if (p >= len || json[p] != ':') continue;
        p++;
        while (p < len && (json[p] == ' ' || json[p] == '\t')) p++;
        if (p + 4u <= len && memcmp(json + p, "true", 4u) == 0 &&
            (p + 4u == len || !is_ident_char(json[p + 4u]))) {
            *out = 1;
            return 1;
        }
        if (p + 5u <= len && memcmp(json + p, "false", 5u) == 0 &&
            (p + 5u == len || !is_ident_char(json[p + 5u]))) {
            *out = 0;
            return 1;
        }
        return 0;
    }
    return 0;
}

/* ---- Transport helpers ---- */

static int ws_write_all(vb_cloud_ws_t *client, const uint8_t *data, uint32_t len)
{
    uint32_t off = 0u;
    if (client->conn == NULL) return VB_ERR_STATE;
    while (off < len) {
        uint16_t chunk = (len - off > 65535u) ? 65535u : (uint16_t)(len - off);
        int rc = client->transport->write(client->transport_ctx, client->conn,
                                          data + off, chunk);
        if (rc != VB_OK) return rc;
        off += chunk;
    }
    return VB_OK;
}

static int ws_send_frame(vb_cloud_ws_t *client, uint8_t opcode,
                         const uint8_t *payload, uint32_t payload_len)
{
    uint8_t mask[4];
    uint32_t wire_len = 0u;
    int rc;

    next_mask(client, mask);
    rc = vb_ws_encode_frame(opcode, payload, payload_len, mask,
                            client->tx_buf, sizeof(client->tx_buf), &wire_len);
    if (rc != VB_OK) return rc;
    return ws_write_all(client, client->tx_buf, wire_len);
}

static int ws_send_text(vb_cloud_ws_t *client, const char *json)
{
    return ws_send_frame(client, VB_WS_OPCODE_TEXT,
                         (const uint8_t *)json, (uint32_t)strlen(json));
}

/* ---- Frame dispatch with turn_id generation fencing ---- */

static int dispatch_text_frame(vb_cloud_ws_t *client, const char *json,
                               uint32_t len, int *got_hello_ack)
{
    char type[32];
    uint32_t turn_u32 = 0u;
    int has_turn;

    if (!json_get_string(json, len, "type", type, sizeof(type)))
        return VB_OK;

    if (strcmp(type, "hello_ack") == 0) {
        if (got_hello_ack != NULL) *got_hello_ack = 1;
        return VB_OK;
    }

    if (strcmp(type, "mail_notify") == 0) {
        uint32_t unread_count = 0u;
        char msg_id[64];
        char sender[64];
        char transcript[VB_CLOUD_WS_TEXT_MAX];
        json_get_uint32(json, len, "unread_count", &unread_count);
        json_get_string(json, len, "msg_id", msg_id, sizeof(msg_id));
        json_get_string(json, len, "sender", sender, sizeof(sender));
        json_get_string(json, len, "transcript", transcript, sizeof(transcript));
        if (client->cb.on_mail_notify != NULL) {
            client->cb.on_mail_notify(client->cb_ctx, unread_count, msg_id,
                                      sender, transcript);
        }
        return VB_OK;
    }

    has_turn = json_get_uint32(json, len, "turn_id", &turn_u32);
    if (strcmp(type, "turn_aborted") == 0) {
        if (client->cb.on_turn_aborted != NULL) {
            client->cb.on_turn_aborted(client->cb_ctx, (uint16_t)turn_u32);
        }
        return VB_OK;
    }

    /* Generation fencing: silently drop any event belonging to a stale turn. */
    if (has_turn && turn_u32 != 0u && (uint16_t)turn_u32 != client->active_turn_id) {
        client->dropped_stale_events++;
        return VB_OK;
    }

    if (strcmp(type, "asr_partial") == 0 || strcmp(type, "asr_final") == 0) {
        char text[VB_CLOUD_WS_TEXT_MAX];
        json_get_string(json, len, "text", text, sizeof(text));
        if (client->cb.on_asr != NULL) {
            client->cb.on_asr(client->cb_ctx, (uint16_t)turn_u32,
                              strcmp(type, "asr_final") == 0, text);
        }
    } else if (strcmp(type, "llm_delta") == 0 || strcmp(type, "llm_final") == 0) {
        char text[VB_CLOUD_WS_TEXT_MAX];
        json_get_string(json, len, "text", text, sizeof(text));
        if (client->cb.on_llm != NULL) {
            client->cb.on_llm(client->cb_ctx, (uint16_t)turn_u32,
                              strcmp(type, "llm_final") == 0, text);
        }
    } else if (strcmp(type, "tts_start") == 0) {
        uint32_t sr = client->sample_rate;
        json_get_uint32(json, len, "sample_rate", &sr);
        client->state = VB_CLOUD_WS_SPEAKING;
        if (client->cb.on_tts_start != NULL) {
            client->cb.on_tts_start(client->cb_ctx, (uint16_t)turn_u32, sr);
        }
    } else if (strcmp(type, "tts_end") == 0) {
        if (client->state == VB_CLOUD_WS_SPEAKING ||
            client->state == VB_CLOUD_WS_WAIT_REPLY) {
            client->state = VB_CLOUD_WS_IDLE;
        }
        if (client->cb.on_tts_end != NULL) {
            client->cb.on_tts_end(client->cb_ctx, (uint16_t)turn_u32);
        }
    } else if (strcmp(type, "mail_sent") == 0) {
        char msg_id[64];
        char target[64];
        int pushed = 0;
        if (client->state == VB_CLOUD_WS_WAIT_REPLY ||
            client->state == VB_CLOUD_WS_UPLINK) {
            client->state = VB_CLOUD_WS_IDLE;
        }
        json_get_string(json, len, "msg_id", msg_id, sizeof(msg_id));
        json_get_string(json, len, "target", target, sizeof(target));
        json_get_bool(json, len, "pushed", &pushed);
        if (client->cb.on_mail_sent != NULL) {
            client->cb.on_mail_sent(client->cb_ctx, (uint16_t)turn_u32,
                                    msg_id, target, pushed);
        }
    } else if (strcmp(type, "mail_empty") == 0) {
        if (client->state == VB_CLOUD_WS_WAIT_REPLY) {
            client->state = VB_CLOUD_WS_IDLE;
        }
        if (client->cb.on_mail_empty != NULL) {
            client->cb.on_mail_empty(client->cb_ctx, (uint16_t)turn_u32);
        }
    } else if (strcmp(type, "error") == 0) {
        char err[64];
        char detail[128];
        json_get_string(json, len, "error", err, sizeof(err));
        json_get_string(json, len, "detail", detail, sizeof(detail));
        if (client->cb.on_error != NULL) {
            client->cb.on_error(client->cb_ctx, (uint16_t)turn_u32, err, detail);
        }
    }
    return VB_OK;
}

static int dispatch_binary_frame(vb_cloud_ws_t *client, const uint8_t *payload,
                                 uint32_t len)
{
    vb_ws_audio_hdr_t hdr;
    if (len < VB_WS_AUDIO_HDR_LEN) return VB_ERR_IO;
    if (vb_ws_audio_hdr_decode(payload, &hdr) != VB_OK) return VB_ERR_IO;
    if ((uint32_t)hdr.payload_len > len - VB_WS_AUDIO_HDR_LEN) return VB_ERR_IO;

    /* Generation fencing: drop stale-turn TTS audio immediately. */
    if (hdr.turn_id != client->active_turn_id) {
        client->dropped_stale_frames++;
        return VB_OK;
    }

    if (hdr.frame_type == VB_WS_AUDIO_TYPE_DOWNLINK) {
        client->state = VB_CLOUD_WS_SPEAKING;
        if (client->cb.on_tts_chunk != NULL) {
            client->cb.on_tts_chunk(client->cb_ctx, &hdr,
                                    payload + VB_WS_AUDIO_HDR_LEN,
                                    hdr.payload_len);
        }
    }
    return VB_OK;
}

static int drain_rx_frames(vb_cloud_ws_t *client, int *got_hello_ack)
{
    while (client->rx_len > 0u) {
        vb_ws_frame_t frame;
        uint32_t consumed = 0u;
        int rc = vb_ws_decode_frame(client->rx_buf, client->rx_len, &frame, &consumed);
        if (rc == VB_ERR_NOT_READY) return VB_OK;
        if (rc != VB_OK) return rc;

        if (frame.opcode == VB_WS_OPCODE_PING) {
            (void)ws_send_frame(client, VB_WS_OPCODE_PONG, frame.payload, frame.payload_len);
        } else if (frame.opcode == VB_WS_OPCODE_CLOSE) {
            vb_cloud_ws_close(client);
            return VB_ERR_IO;
        } else if (frame.opcode == VB_WS_OPCODE_TEXT) {
            (void)dispatch_text_frame(client, (const char *)frame.payload,
                                      frame.payload_len, got_hello_ack);
        } else if (frame.opcode == VB_WS_OPCODE_BINARY) {
            rc = dispatch_binary_frame(client, frame.payload, frame.payload_len);
            if (rc != VB_OK) return rc;
        }

        if (consumed < client->rx_len) {
            memmove(client->rx_buf, client->rx_buf + consumed, client->rx_len - consumed);
        }
        client->rx_len -= consumed;
    }
    return VB_OK;
}

/* ---- Public API ---- */

int vb_cloud_ws_init(vb_cloud_ws_t *client, const vb_http_transport_t *transport,
                     void *transport_ctx, const char *base_url,
                     const char *device_id, const char *session_id,
                     const char *token, uint32_t sample_rate,
                     uint32_t timeout_ms, const vb_cloud_ws_callbacks_t *cb,
                     void *cb_ctx)
{
    int rc;

    if (client == NULL || transport == NULL || transport->open == NULL ||
        transport->write == NULL || transport->read == NULL ||
        transport->close == NULL || base_url == NULL ||
        device_id == NULL || device_id[0] == '\0' ||
        session_id == NULL || session_id[0] == '\0') {
        return VB_ERR_INVALID_ARG;
    }
    if (sample_rate != 8000u && sample_rate != 16000u) return VB_ERR_INVALID_ARG;
    if (strlen(device_id) > VB_CLOUD_DEVICE_ID_MAX ||
        strlen(session_id) > VB_CLOUD_SESSION_ID_MAX) {
        return VB_ERR_INVALID_ARG;
    }
    if (token != NULL && strlen(token) >= sizeof(client->token))
        return VB_ERR_INVALID_ARG;

    memset(client, 0, sizeof(*client));
    rc = parse_ws_url(base_url, client->host, sizeof(client->host),
                      &client->port, &client->tls,
                      client->path, sizeof(client->path));
    if (rc != VB_OK) return rc;

    client->transport = transport;
    client->transport_ctx = transport_ctx;
    if (cb != NULL) client->cb = *cb;
    client->cb_ctx = cb_ctx;
    strcpy(client->device_id, device_id);
    strcpy(client->session_id, session_id);
    if (token != NULL) strcpy(client->token, token);
    client->sample_rate = sample_rate;
    client->timeout_ms = (timeout_ms == 0u) ? 5000u : timeout_ms;
    client->mask_seed = 0x56425753u; /* "VBWS" */
    client->state = VB_CLOUD_WS_DISCONNECTED;
    return VB_OK;
}

int vb_cloud_ws_connect(vb_cloud_ws_t *client)
{
    uint8_t nonce[16];
    char key[VB_WS_KEY_LEN + 1u];
    char req[512];
    uint16_t req_len = 0u;
    uint16_t consumed = 0u;
    char hello[256];
    const char *profile;
    int got_hello_ack = 0;
    int rc;
    uint32_t i;

    if (client == NULL) return VB_ERR_INVALID_ARG;
    if (client->conn != NULL) vb_cloud_ws_close(client);

    rc = client->transport->open(client->transport_ctx, client->host, client->port,
                                 (int)client->tls, client->timeout_ms, &client->conn);
    if (rc != VB_OK) return rc;

    for (i = 0u; i < 4u; i++) {
        next_mask(client, nonce + i * 4u);
    }
    rc = vb_ws_base64_encode(nonce, sizeof(nonce), key, sizeof(key), NULL);
    if (rc != VB_OK) {
        vb_cloud_ws_close(client);
        return rc;
    }

    rc = vb_ws_build_handshake(client->host, client->port, (int)client->tls,
                               client->path, client->token, key,
                               req, sizeof(req), &req_len);
    if (rc != VB_OK) {
        vb_cloud_ws_close(client);
        return rc;
    }

    rc = ws_write_all(client, (const uint8_t *)req, req_len);
    if (rc != VB_OK) {
        vb_cloud_ws_close(client);
        return rc;
    }

    client->rx_len = 0u;
    for (;;) {
        int eof = 0;
        int n;
        if (client->rx_len >= sizeof(client->rx_buf)) {
            vb_cloud_ws_close(client);
            return VB_ERR_NO_MEM;
        }
        n = client->transport->read(client->transport_ctx, client->conn,
                                    client->rx_buf + client->rx_len,
                                    (uint16_t)(sizeof(client->rx_buf) - client->rx_len),
                                    client->timeout_ms, &eof);
        if (n < 0) {
            vb_cloud_ws_close(client);
            return n;
        }
        if (n == 0 && eof) {
            vb_cloud_ws_close(client);
            return VB_ERR_IO;
        }
        client->rx_len += (uint32_t)n;
        rc = vb_ws_parse_handshake_resp((const char *)client->rx_buf,
                                        (uint16_t)client->rx_len, key, &consumed);
        if (rc == VB_OK) {
            if (consumed < client->rx_len) {
                memmove(client->rx_buf, client->rx_buf + consumed,
                        client->rx_len - consumed);
            }
            client->rx_len -= consumed;
            break;
        }
        if (rc != VB_ERR_NOT_READY) {
            vb_cloud_ws_close(client);
            return rc;
        }
    }

    profile = (client->sample_rate == 8000u) ? "low_cost" : "standard";
    snprintf(hello, sizeof(hello),
             "{\"type\":\"hello\",\"version\":%u,\"device_id\":\"%s\","
             "\"session_id\":\"%s\",\"codec\":\"ima_adpcm\","
             "\"sample_rate\":%u,\"profile\":\"%s\"}",
             (unsigned)VB_CLOUD_PROTO_VERSION, client->device_id,
             client->session_id, (unsigned)client->sample_rate, profile);
    rc = ws_send_text(client, hello);
    if (rc != VB_OK) {
        vb_cloud_ws_close(client);
        return rc;
    }

    /* Wait for hello_ack (may already be coalesced in rx_buf). */
    rc = drain_rx_frames(client, &got_hello_ack);
    if (rc != VB_OK) {
        vb_cloud_ws_close(client);
        return rc;
    }
    while (!got_hello_ack) {
        int eof = 0;
        int n;
        if (client->rx_len >= sizeof(client->rx_buf)) {
            vb_cloud_ws_close(client);
            return VB_ERR_NO_MEM;
        }
        n = client->transport->read(client->transport_ctx, client->conn,
                                    client->rx_buf + client->rx_len,
                                    (uint16_t)(sizeof(client->rx_buf) - client->rx_len),
                                    client->timeout_ms, &eof);
        if (n < 0) {
            vb_cloud_ws_close(client);
            return n;
        }
        if (n == 0 && eof) {
            vb_cloud_ws_close(client);
            return VB_ERR_IO;
        }
        client->rx_len += (uint32_t)n;
        rc = drain_rx_frames(client, &got_hello_ack);
        if (rc != VB_OK) {
            vb_cloud_ws_close(client);
            return rc;
        }
    }

    client->state = VB_CLOUD_WS_IDLE;
    return VB_OK;
}

int vb_cloud_ws_start_turn(vb_cloud_ws_t *client, uint16_t *out_turn_id)
{
    char msg[160];
    int rc;

    if (client == NULL) return VB_ERR_INVALID_ARG;
    if (client->conn == NULL || client->state == VB_CLOUD_WS_DISCONNECTED)
        return VB_ERR_STATE;

    client->active_turn_id = bump_turn_id(client->active_turn_id);
    client->tx_seq = 0u;
    snprintf(msg, sizeof(msg),
             "{\"type\":\"utterance_start\",\"turn_id\":%u,"
             "\"codec\":\"ima_adpcm\",\"sample_rate\":%u}",
             (unsigned)client->active_turn_id, (unsigned)client->sample_rate);
    rc = ws_send_text(client, msg);
    if (rc != VB_OK) return rc;

    client->state = VB_CLOUD_WS_UPLINK;
    if (out_turn_id != NULL) *out_turn_id = client->active_turn_id;
    return VB_OK;
}

int vb_cloud_ws_start_mail_turn(vb_cloud_ws_t *client, const char *target,
                                uint16_t *out_turn_id)
{
    char msg[224];
    const char *tgt = (target != NULL && target[0] != '\0') ? target : "family";
    int rc;

    if (client == NULL) return VB_ERR_INVALID_ARG;
    if (!is_valid_mail_target(tgt)) return VB_ERR_INVALID_ARG;
    if (client->conn == NULL || client->state == VB_CLOUD_WS_DISCONNECTED)
        return VB_ERR_STATE;

    client->active_turn_id = bump_turn_id(client->active_turn_id);
    client->tx_seq = 0u;
    snprintf(msg, sizeof(msg),
             "{\"type\":\"utterance_start\",\"turn_id\":%u,"
             "\"codec\":\"ima_adpcm\",\"sample_rate\":%u,"
             "\"channel\":\"mail\",\"target\":\"%s\"}",
             (unsigned)client->active_turn_id, (unsigned)client->sample_rate, tgt);
    rc = ws_send_text(client, msg);
    if (rc != VB_OK) return rc;

    client->state = VB_CLOUD_WS_UPLINK;
    if (out_turn_id != NULL) *out_turn_id = client->active_turn_id;
    return VB_OK;
}

int vb_cloud_ws_play_mail(vb_cloud_ws_t *client, uint16_t *out_turn_id)
{
    char msg[96];
    int rc;

    if (client == NULL) return VB_ERR_INVALID_ARG;
    if (client->conn == NULL || client->state == VB_CLOUD_WS_DISCONNECTED)
        return VB_ERR_STATE;

    /* L1 cleanup when interrupting an active turn before starting mail_play. */
    if (client->state == VB_CLOUD_WS_UPLINK ||
        client->state == VB_CLOUD_WS_WAIT_REPLY ||
        client->state == VB_CLOUD_WS_SPEAKING) {
        if (client->cb.on_play_flush != NULL) {
            client->cb.on_play_flush(client->cb_ctx, client->active_turn_id);
        }
    }

    client->active_turn_id = bump_turn_id(client->active_turn_id);
    client->tx_seq = 0u;
    snprintf(msg, sizeof(msg),
             "{\"type\":\"mail_play\",\"turn_id\":%u}",
             (unsigned)client->active_turn_id);
    rc = ws_send_text(client, msg);
    if (rc != VB_OK) return rc;

    client->state = VB_CLOUD_WS_WAIT_REPLY;
    if (out_turn_id != NULL) *out_turn_id = client->active_turn_id;
    return VB_OK;
}

int vb_cloud_ws_ping(vb_cloud_ws_t *client)
{
    if (client == NULL) return VB_ERR_INVALID_ARG;
    if (client->conn == NULL || client->state == VB_CLOUD_WS_DISCONNECTED)
        return VB_ERR_STATE;
    return ws_send_frame(client, VB_WS_OPCODE_PING, NULL, 0u);
}

int vb_cloud_ws_send_audio_chunk(vb_cloud_ws_t *client, const uint8_t *data,
                                 uint16_t len, uint8_t flags)
{
    uint8_t payload[VB_WS_AUDIO_HDR_LEN + 2048u];
    vb_ws_audio_hdr_t hdr;

    if (client == NULL || (data == NULL && len > 0u)) return VB_ERR_INVALID_ARG;
    if (client->conn == NULL || client->state != VB_CLOUD_WS_UPLINK)
        return VB_ERR_STATE;
    if (len > 2048u) return VB_ERR_NO_MEM;

    hdr.frame_type = VB_WS_AUDIO_TYPE_UPLINK;
    hdr.flags = flags;
    hdr.turn_id = client->active_turn_id;
    hdr.seq = client->tx_seq++;
    hdr.payload_len = len;

    vb_ws_audio_hdr_encode(&hdr, payload);
    if (len > 0u) memcpy(payload + VB_WS_AUDIO_HDR_LEN, data, len);
    return ws_send_frame(client, VB_WS_OPCODE_BINARY,
                         payload, (uint32_t)(VB_WS_AUDIO_HDR_LEN + len));
}

int vb_cloud_ws_end_turn(vb_cloud_ws_t *client, uint32_t sample_count,
                         uint32_t duration_ms)
{
    char msg[160];
    int rc;

    if (client == NULL) return VB_ERR_INVALID_ARG;
    if (client->conn == NULL || client->state != VB_CLOUD_WS_UPLINK)
        return VB_ERR_STATE;

    snprintf(msg, sizeof(msg),
             "{\"type\":\"utterance_end\",\"turn_id\":%u,"
             "\"sample_count\":%u,\"duration_ms\":%u}",
             (unsigned)client->active_turn_id,
             (unsigned)sample_count, (unsigned)duration_ms);
    rc = ws_send_text(client, msg);
    if (rc != VB_OK) return rc;

    client->state = VB_CLOUD_WS_WAIT_REPLY;
    return VB_OK;
}

int vb_cloud_ws_barge_in(vb_cloud_ws_t *client, const char *reason)
{
    uint16_t aborted_turn;
    char msg[128];
    const char *why = (reason != NULL && reason[0] != '\0') ? reason : "cmd";

    if (client == NULL) return VB_ERR_INVALID_ARG;
    if (client->conn == NULL || client->state == VB_CLOUD_WS_DISCONNECTED)
        return VB_ERR_STATE;

    aborted_turn = client->active_turn_id;

    /* L1: immediate local flush and generation fence bump before network I/O. */
    if (client->cb.on_play_flush != NULL) {
        client->cb.on_play_flush(client->cb_ctx, aborted_turn);
    }
    client->active_turn_id = bump_turn_id(client->active_turn_id);
    client->tx_seq = 0u;
    client->state = VB_CLOUD_WS_IDLE;

    /* L2: notify gateway asynchronously so it stops TTS generation/streaming. */
    snprintf(msg, sizeof(msg),
             "{\"type\":\"barge_in\",\"turn_id\":%u,\"reason\":\"%s\"}",
             (unsigned)aborted_turn, why);
    return ws_send_text(client, msg);
}

int vb_cloud_ws_poll(vb_cloud_ws_t *client, uint32_t timeout_ms)
{
    int eof = 0;
    int n;

    if (client == NULL) return VB_ERR_INVALID_ARG;
    if (client->conn == NULL || client->state == VB_CLOUD_WS_DISCONNECTED)
        return VB_ERR_STATE;

    if (client->rx_len >= sizeof(client->rx_buf)) return VB_ERR_NO_MEM;
    n = client->transport->read(client->transport_ctx, client->conn,
                                client->rx_buf + client->rx_len,
                                (uint16_t)(sizeof(client->rx_buf) - client->rx_len),
                                timeout_ms, &eof);
    if (n < 0) return n;
    if (n == 0 && eof) {
        vb_cloud_ws_close(client);
        return VB_ERR_IO;
    }
    client->rx_len += (uint32_t)n;
    return drain_rx_frames(client, NULL);
}

void vb_cloud_ws_close(vb_cloud_ws_t *client)
{
    if (client == NULL) return;
    if (client->conn != NULL) {
        (void)ws_send_frame(client, VB_WS_OPCODE_CLOSE, NULL, 0u);
        client->transport->close(client->transport_ctx, client->conn);
        client->conn = NULL;
    }
    client->rx_len = 0u;
    client->state = VB_CLOUD_WS_DISCONNECTED;
}
