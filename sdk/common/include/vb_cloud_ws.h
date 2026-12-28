/* vb_cloud_ws.h — bidirectional streaming WebSocket voice client on top of
 * vb_http_transport_t. Pure C99, zero heap, zero platform #ifdefs.
 *
 * Features:
 *   - Coexists with P0 HTTP (VB_TRANSPORT_HTTP default, VB_TRANSPORT_WS opt-in);
 *   - Runtime command parser ("vb mode http|ws|status", "vb bargein");
 *   - 200 ms uplink ADPCM chunk streaming with 8-byte LE binary audio headers;
 *   - Monotonic uint16_t turn_id generation fencing for zero-wait L1 barge-in. */
#ifndef VB_CLOUD_WS_H
#define VB_CLOUD_WS_H

#include "vb_cloud_http.h"
#include "vb_ws.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vb_transport_mode {
    VB_TRANSPORT_HTTP = 0,
    VB_TRANSPORT_WS   = 1
} vb_transport_mode_t;

#ifndef VB_VOICE_TRANSPORT
#define VB_VOICE_TRANSPORT VB_TRANSPORT_HTTP
#endif

typedef enum vb_ws_cmd_kind {
    VB_WS_CMD_NONE = 0,
    VB_WS_CMD_MODE_HTTP,
    VB_WS_CMD_MODE_WS,
    VB_WS_CMD_MODE_STATUS,
    VB_WS_CMD_BARGE_IN
} vb_ws_cmd_kind_t;

typedef enum vb_cloud_ws_state {
    VB_CLOUD_WS_DISCONNECTED = 0,
    VB_CLOUD_WS_IDLE,
    VB_CLOUD_WS_UPLINK,
    VB_CLOUD_WS_WAIT_REPLY,
    VB_CLOUD_WS_SPEAKING
} vb_cloud_ws_state_t;

#define VB_CLOUD_WS_TX_BUF_MAX 2200u /* 8B hdr + 2000B chunk + WS frame overhead */
#define VB_CLOUD_WS_RX_BUF_MAX 4096u
#define VB_CLOUD_WS_TEXT_MAX   512u

typedef struct vb_cloud_ws_callbacks {
    void (*on_play_flush)(void *ctx, uint16_t aborted_turn_id);
    void (*on_asr)(void *ctx, uint16_t turn_id, int is_final, const char *text);
    void (*on_llm)(void *ctx, uint16_t turn_id, int is_final, const char *text);
    void (*on_tts_start)(void *ctx, uint16_t turn_id, uint32_t sample_rate);
    void (*on_tts_chunk)(void *ctx, const vb_ws_audio_hdr_t *hdr,
                         const uint8_t *data, uint16_t len);
    void (*on_tts_end)(void *ctx, uint16_t turn_id);
    void (*on_turn_aborted)(void *ctx, uint16_t turn_id);
    void (*on_error)(void *ctx, uint16_t turn_id, const char *error, const char *detail);
    void (*on_mail_sent)(void *ctx, uint16_t turn_id, const char *msg_id,
                         const char *target, int pushed);
    void (*on_mail_notify)(void *ctx, uint32_t unread_count, const char *msg_id,
                           const char *sender, const char *transcript);
    void (*on_mail_empty)(void *ctx, uint16_t turn_id);
} vb_cloud_ws_callbacks_t;

typedef struct vb_cloud_ws {
    const vb_http_transport_t *transport;
    void *transport_ctx;
    void *conn;
    vb_cloud_ws_callbacks_t cb;
    void *cb_ctx;

    char host[VB_CLOUD_HTTP_HOST_MAX];
    uint16_t port;
    uint8_t tls;
    char path[VB_CLOUD_HTTP_PREFIX_MAX + 16u];
    char device_id[VB_CLOUD_DEVICE_ID_MAX + 1u];
    char session_id[VB_CLOUD_SESSION_ID_MAX + 1u];
    char token[VB_CLOUD_HTTP_TOKEN_MAX];
    uint32_t sample_rate;
    uint32_t timeout_ms;

    vb_cloud_ws_state_t state;
    uint16_t active_turn_id;
    uint16_t tx_seq;
    uint32_t mask_seed;

    /* Diagnostics for barge-in generation fencing verification. */
    uint32_t dropped_stale_frames;
    uint32_t dropped_stale_events;

    uint8_t tx_buf[VB_CLOUD_WS_TX_BUF_MAX];
    uint8_t rx_buf[VB_CLOUD_WS_RX_BUF_MAX];
    uint32_t rx_len;
} vb_cloud_ws_t;

/* Parse CLI/console transport commands:
 *   "vb mode http"   -> VB_WS_CMD_MODE_HTTP
 *   "vb mode ws"     -> VB_WS_CMD_MODE_WS
 *   "vb mode status" -> VB_WS_CMD_MODE_STATUS
 *   "vb bargein"     -> VB_WS_CMD_BARGE_IN
 * Leading/trailing whitespace is ignored. Returns VB_WS_CMD_NONE otherwise. */
vb_ws_cmd_kind_t vb_cloud_ws_parse_cmd(const char *line);

/* Initialize client. base_url may be http(s):// or ws(s):// with optional
 * path prefix (e.g. "http://127.0.0.1:18082" or "wss://gw.example/voice-buddy").
 * "/v1/ws" is appended unless base_url already ends with "/v1/ws". */
int vb_cloud_ws_init(vb_cloud_ws_t *client, const vb_http_transport_t *transport,
                     void *transport_ctx, const char *base_url,
                     const char *device_id, const char *session_id,
                     const char *token, uint32_t sample_rate,
                     uint32_t timeout_ms, const vb_cloud_ws_callbacks_t *cb,
                     void *cb_ctx);

/* Connect, complete RFC 6455 handshake, send hello, and wait for hello_ack. */
int vb_cloud_ws_connect(vb_cloud_ws_t *client);

/* Begin a new utterance turn (bumps active_turn_id and sends utterance_start). */
int vb_cloud_ws_start_turn(vb_cloud_ws_t *client, uint16_t *out_turn_id);

/* Begin a kids voice-mail upload turn (channel="mail", optional target). */
int vb_cloud_ws_start_mail_turn(vb_cloud_ws_t *client, const char *target,
                                uint16_t *out_turn_id);

/* Request playback of the next unread incoming voice mail (sends mail_play). */
int vb_cloud_ws_play_mail(vb_cloud_ws_t *client, uint16_t *out_turn_id);

/* Send a WebSocket Ping frame for idle connection keepalive. */
int vb_cloud_ws_ping(vb_cloud_ws_t *client);

/* Send one uplink ADPCM audio chunk with 8-byte LE binary header. */
int vb_cloud_ws_send_audio_chunk(vb_cloud_ws_t *client, const uint8_t *data,
                                 uint16_t len, uint8_t flags);

/* Finish current utterance turn (sends utterance_end). */
int vb_cloud_ws_end_turn(vb_cloud_ws_t *client, uint32_t sample_count,
                         uint32_t duration_ms);

/* Trigger L1+L2 barge-in: immediately flushes local playback via on_play_flush,
 * bumps active_turn_id (so all in-flight stale packets are dropped), sends
 * async barge_in control message, and returns to IDLE with zero wait. */
int vb_cloud_ws_barge_in(vb_cloud_ws_t *client, const char *reason);

/* Read and dispatch available WS frames (up to one transport->read cycle).
 * Returns VB_OK on progress, VB_ERR_TIMEOUT if no data arrived, or negative error. */
int vb_cloud_ws_poll(vb_cloud_ws_t *client, uint32_t timeout_ms);

/* Gracefully send WS Close and release the underlying transport connection. */
void vb_cloud_ws_close(vb_cloud_ws_t *client);

#ifdef __cplusplus
}
#endif

#endif /* VB_CLOUD_WS_H */
