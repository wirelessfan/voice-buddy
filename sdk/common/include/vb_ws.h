/* vb_ws.h — pure C99 RFC 6455 WebSocket framing, handshake & 8-byte binary
 * audio header helpers. Zero heap allocation, zero platform #ifdefs. */
#ifndef VB_WS_H
#define VB_WS_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_WS_OPCODE_CONT   0x0u
#define VB_WS_OPCODE_TEXT   0x1u
#define VB_WS_OPCODE_BINARY 0x2u
#define VB_WS_OPCODE_CLOSE  0x8u
#define VB_WS_OPCODE_PING   0x9u
#define VB_WS_OPCODE_PONG   0xAu

#define VB_WS_KEY_LEN       24u  /* base64(16 random bytes) */
#define VB_WS_ACCEPT_LEN    28u  /* base64(20-byte SHA-1 digest) */

/* 8-byte little-endian binary audio header carried inside WS Binary frames. */
#define VB_WS_AUDIO_HDR_LEN        8u
#define VB_WS_AUDIO_TYPE_UPLINK    0x01u /* Device -> Gateway */
#define VB_WS_AUDIO_TYPE_DOWNLINK  0x02u /* Gateway -> Device (TTS) */
#define VB_WS_AUDIO_FLAG_FIRST     0x01u
#define VB_WS_AUDIO_FLAG_LAST      0x02u

typedef struct vb_ws_frame {
    uint8_t fin;
    uint8_t opcode;
    uint8_t masked;
    uint32_t payload_len;
    uint8_t *payload; /* points into caller's decode buffer (unmasked in-place) */
} vb_ws_frame_t;

typedef struct vb_ws_audio_hdr {
    uint8_t frame_type;   /* VB_WS_AUDIO_TYPE_UPLINK or _DOWNLINK */
    uint8_t flags;        /* VB_WS_AUDIO_FLAG_FIRST / _LAST */
    uint16_t turn_id;     /* monotonic generation counter for barge-in fencing */
    uint16_t seq;         /* per-turn chunk sequence starting at 0 */
    uint16_t payload_len; /* audio payload bytes immediately following header */
} vb_ws_audio_hdr_t;

/* Pure C99 SHA-1 (20-byte digest) and Base64 encoder (NUL-terminated). */
void vb_ws_sha1(const uint8_t *data, size_t len, uint8_t digest[20]);
int vb_ws_base64_encode(const uint8_t *in, size_t in_len,
                        char *out, size_t out_cap, size_t *out_len);

/* Compute RFC 6455 Sec-WebSocket-Accept for a Sec-WebSocket-Key string.
 * out_cap must be at least VB_WS_ACCEPT_LEN + 1 (29 bytes). */
int vb_ws_accept_key(const char *key, char *out, size_t out_cap);

/* Build an HTTP/1.1 Upgrade request for path (e.g. "/v1/ws" or "/prefix/v1/ws").
 * token may be NULL or "" (omits Authorization header). */
int vb_ws_build_handshake(const char *host, uint16_t port, int tls,
                          const char *path, const char *token, const char *key,
                          char *out, uint16_t out_cap, uint16_t *out_len);

/* Validate an HTTP/1.1 101 Switching Protocols response and verify
 * Sec-WebSocket-Accept against expected_key.
 * Returns:
 *   VB_OK            complete valid handshake; *consumed = header byte length
 *   VB_ERR_NOT_READY response headers incomplete ("\r\n\r\n" not yet received)
 *   VB_ERR_IO        invalid status code, missing headers, or bad accept key */
int vb_ws_parse_handshake_resp(const char *buf, uint16_t buf_len,
                               const char *expected_key, uint16_t *consumed);

/* Encode one WebSocket frame (FIN=1). When mask != NULL, sets MASK bit and
 * XORs payload with the 4-byte masking key (required for client->server). */
int vb_ws_encode_frame(uint8_t opcode, const uint8_t *payload, uint32_t payload_len,
                       const uint8_t mask[4],
                       uint8_t *out, uint32_t out_cap, uint32_t *out_len);

/* Decode one WebSocket frame from buf[0..buf_len). If masked, payload is
 * unmasked in-place inside buf.
 * Returns:
 *   VB_OK            one complete frame decoded; *consumed = total frame bytes
 *   VB_ERR_NOT_READY need more bytes
 *   VB_ERR_IO        malformed frame or unsupported > UINT32_MAX length */
int vb_ws_decode_frame(uint8_t *buf, uint32_t buf_len,
                       vb_ws_frame_t *frame, uint32_t *consumed);

/* Encode / decode the 8-byte little-endian binary audio header. */
int vb_ws_audio_hdr_encode(const vb_ws_audio_hdr_t *hdr, uint8_t out[VB_WS_AUDIO_HDR_LEN]);
int vb_ws_audio_hdr_decode(const uint8_t in[VB_WS_AUDIO_HDR_LEN], vb_ws_audio_hdr_t *hdr);

#ifdef __cplusplus
}
#endif

#endif /* VB_WS_H */
