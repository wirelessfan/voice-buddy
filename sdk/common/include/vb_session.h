/* vb_session.h - minimal text conversation state machine. */
#ifndef VB_SESSION_H
#define VB_SESSION_H

#include "vb_cloud.h"
#include "vb_cloud_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vb_session_state {
    VB_SESSION_IDLE = 0,
    VB_SESSION_CONNECTING,
    VB_SESSION_LISTEN,
    VB_SESSION_UPLINK,
    VB_SESSION_THINK,
    VB_SESSION_SPEAK
} vb_session_state_t;

typedef void (*vb_session_answer_cb)(void *ctx, const char *answer,
                                     uint16_t answer_len);
typedef void (*vb_session_error_cb)(void *ctx, int error);

#define VB_SESSION_JSON_MAX 512u
#define VB_SESSION_AUDIO_TOKENS 2u

typedef struct vb_session vb_session_t;
typedef struct vb_session_audio_token {
    vb_session_t *session;
    uint32_t seq;
    uint8_t active;
    uint8_t cancelled;
} vb_session_audio_token_t;

typedef struct vb_session_cfg {
    const vb_cloud_ops_t *cloud_ops;
    void *cloud_ctx;
    const char *gateway_url;
    const char *device_id;
    const char *session_id;
    uint32_t ping_interval_ms;
    vb_session_answer_cb on_answer;
    vb_session_error_cb on_error;
    void *cb_ctx;
} vb_session_cfg_t;

typedef struct vb_session {
    const vb_cloud_ops_t *cloud_ops;
    void *cloud_ctx;
    vb_cloud_cfg_t cloud_cfg;
    char device_id[VB_CLOUD_DEVICE_ID_MAX + 1u];
    char session_id[VB_CLOUD_SESSION_ID_MAX + 1u];
    vb_session_answer_cb on_answer;
    vb_session_error_cb on_error;
    void *cb_ctx;
    vb_session_state_t state;
    uint32_t next_seq;
    uint32_t pending_seq;
    char request_json[VB_SESSION_JSON_MAX];
    vb_session_audio_token_t audio_tokens[VB_SESSION_AUDIO_TOKENS];
} vb_session_t;

/* Initialize an instance. The caller owns the instance and all platform ops. */
int vb_session_init(vb_session_t *session, const vb_session_cfg_t *cfg);

/* Connect to the gateway and enter LISTEN. connect may invoke its callback
 * synchronously. The callback is always invoked from the cloud transport's
 * context, so it must not block or retain its input pointer. */
int vb_session_start(vb_session_t *session);

/* Submit completed ASR text. The text is copied into request_json before send.
 * send must consume or copy the JSON before returning. */
int vb_session_submit_text(vb_session_t *session, const char *text);

/* Submit a completed ADPCM utterance. The transport copies metadata before
 * returning; source storage stays owned by the caller until completion. */
int vb_session_submit_audio(vb_session_t *session,
                            const vb_cloud_audio_meta_t *meta,
                            const vb_cloud_audio_source_t *source);
/* Cancel pending audio upload; a later completion from the canceled request is ignored. */
int vb_session_cancel_audio(vb_session_t *session);

/* Mark the answer callback's playback complete and return to LISTEN. */
int vb_session_speak_done(vb_session_t *session);

/* Disconnect and return to IDLE. Safe to call from IDLE. */
int vb_session_stop(vb_session_t *session);

vb_session_state_t vb_session_state(const vb_session_t *session);

#ifdef __cplusplus
}
#endif

#endif /* VB_SESSION_H */
