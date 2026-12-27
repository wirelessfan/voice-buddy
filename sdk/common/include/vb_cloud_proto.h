/* vb_cloud_proto.h — compact text-chat JSON contract for the VPS gateway. */
#ifndef VB_CLOUD_PROTO_H
#define VB_CLOUD_PROTO_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_CLOUD_PROTO_VERSION 1u
#define VB_CLOUD_DEVICE_ID_MAX 64u
#define VB_CLOUD_SESSION_ID_MAX 64u
#define VB_CLOUD_TEXT_MAX 192u
/* Answers are UTF-8 bytes; 96 CJK characters require 288 bytes. */
#define VB_CLOUD_ANSWER_MAX_BYTES 384u
#define VB_CLOUD_TRANSCRIPT_MAX_BYTES 384u
#define VB_CLOUD_VOICE_JSON_MAX 5000u

typedef struct vb_cloud_chat_request {
    const char *device_id;
    const char *session_id;
    uint32_t seq;
    const char *text;
} vb_cloud_chat_request_t;

typedef struct vb_cloud_chat_result {
    char session_id[VB_CLOUD_SESSION_ID_MAX + 1u];
    uint32_t seq;
    char answer[VB_CLOUD_ANSWER_MAX_BYTES + 1u];
} vb_cloud_chat_result_t;

typedef struct vb_cloud_voice_result {
    char session_id[VB_CLOUD_SESSION_ID_MAX + 1u];
    uint32_t seq;
    char transcript[VB_CLOUD_TRANSCRIPT_MAX_BYTES + 1u];
    char answer[VB_CLOUD_ANSWER_MAX_BYTES + 1u];
} vb_cloud_voice_result_t;

int vb_cloud_chat_build(const vb_cloud_chat_request_t *request,
                        char *out, uint16_t out_cap, uint16_t *out_len);

/* Parse a chat_result response. Unknown fields are ignored. */
int vb_cloud_chat_parse_result(const char *json, uint16_t json_len,
                              vb_cloud_chat_result_t *out);

/* Parse a voice_result response into caller-owned fixed-size buffers. */
int vb_cloud_voice_parse_result(const char *json, uint16_t json_len,
                                vb_cloud_voice_result_t *out);

#ifdef __cplusplus
}
#endif

#endif /* VB_CLOUD_PROTO_H */
