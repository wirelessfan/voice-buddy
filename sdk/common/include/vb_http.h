/* vb_http.h — bounded HTTP/1.1 request headers and response parsing, device side.
 *
 * Platform-independent helpers shared by every port that uploads to the
 * voice-buddy gateway: build the POST request headers for /v1/audio and
 * /v1/chat with a known Content-Length (no chunked encoding), and parse the
 * gateway's reply (status line, Content-Length, body) from a bounded buffer.
 *
 * No sockets here: the port reads/writes bytes, these functions only format
 * and check them. Inputs are not trusted: the response parser accepts any
 * bytes and reports malformed input as VB_ERR_IO.
 */
#ifndef VB_HTTP_H
#define VB_HTTP_H

#include "vb_cloud.h"
#include "vb_cloud_proto.h"
#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Largest Content-Length value a device request can announce: 16 kHz, 8 s
 * ADPCM is 64000 bytes; the bounded buffer the port uses is separate. */
#define VB_HTTP_AUDIO_PAYLOAD_MAX 65535u
#define VB_HTTP_REQUEST_HEADERS_MAX 640u

typedef struct vb_http_audio_request {
    const char *host;               /* Host header value; may carry host:port */
    const char *path;               /* "/v1/audio" */
    const char *authorization;      /* optional "Bearer <token>" value, or NULL */
    const vb_cloud_audio_meta_t *meta;
} vb_http_audio_request_t;

/* Check the audio metadata against the gateway contract: known payload
 * length, profile/rate pair, 1..8 s, sample_count -> payload_bytes and
 * duration_ms rules, id charset/length. The caller's device_id/session_id
 * pointers must be set. Returns 1 when valid, 0 otherwise. */
int vb_http_audio_meta_valid(const vb_cloud_audio_meta_t *meta);

/* Build "POST <path> HTTP/1.1\r\nHost: ...\r\n..." for an audio upload.
 * Content-Length is meta->payload_bytes (must be 1..VB_HTTP_AUDIO_PAYLOAD_MAX).
 * X-VB-Sample-Count is sent (strictly validated by the gateway when present).
 * meta->device_id / session_id must be 1..VB_CLOUD_DEVICE_ID_MAX of
 * [A-Za-z0-9._:-]; profile selects standard(16000) / low_cost(8000).
 * Returns VB_OK or VB_ERR_INVALID_ARG / VB_ERR_NO_MEM. */
int vb_http_audio_headers(const vb_http_audio_request_t *request,
                          char *out, uint16_t out_cap, uint16_t *out_len);

/* Build "POST <path> HTTP/1.1\r\n..." for a JSON chat request of json_len. */
int vb_http_json_headers(const char *host, const char *path,
                         const char *authorization, uint16_t json_len,
                         char *out, uint16_t out_cap, uint16_t *out_len);

/* Parsed view of a response buffer; offsets refer to the same buffer. */
typedef struct vb_http_response {
    uint16_t status;            /* e.g. 200, 400; 0 when no status line yet */
    uint8_t headers_done;       /* 1 once the blank line was seen */
    uint8_t has_content_length;
    uint8_t chunked;            /* Transfer-Encoding: chunked: not supported by the device */
    uint32_t content_length;
    uint32_t body_offset;       /* offset of the first body byte in the buffer */
    uint32_t body_len;          /* bytes of body present in the buffer */
} vb_http_response_t;

/* Parse what is available so far. Returns VB_OK when a status line and the
 * end of the headers were found (body may still be incomplete: check
 * vb_http_response_complete()); VB_ERR_NOT_READY while the headers are still
 * incomplete; VB_ERR_IO for anything that is not an HTTP/1.x reply. */
int vb_http_response_parse(const char *raw, uint32_t len, vb_http_response_t *out);

/* 1 when the body is complete: Content-Length bytes present, or (no
 * Content-Length) the connection reached EOF (eof != 0). Chunked replies are
 * never complete (the device does not send "TE: chunked" and does not parse it). */
int vb_http_response_complete(const vb_http_response_t *response,
                              uint32_t raw_len, int eof);

/* Case-insensitive byte search (bounded); returns offset or -1. */
int vb_http_find(const char *hay, uint32_t hay_len, const char *needle, uint32_t needle_len);

#ifdef __cplusplus
}
#endif

#endif /* VB_HTTP_H */
