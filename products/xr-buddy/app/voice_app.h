/* voice_app.h — shared voice conversation runtime for the XR-BUDDY boards.
 *
 * One utterance = one end-to-end round, independent of the platform:
 *
 *  HTTP mode (P0 baseline, VB_VOICE_TRANSPORT == VB_TRANSPORT_HTTP):
 *   audio capture (10 ms PCM16 frames, audio worker task)
 *     -> PCM ring (SPSC, lock-free)
 *     -> main-task poll: vb_pipe (VAD / onset / tail trim / IMA ADPCM)
 *     -> vb_session_submit_audio -> cloud audio source (vb_cloud_ops)
 *     -> voice_result -> on_answer -> vb_session_speak_done -> LISTEN
 *
 *  WS streaming mode (VB_VOICE_TRANSPORT == VB_TRANSPORT_WS):
 *   same capture -> vb_pipe streaming chunks (200 ms) -> vb_cloud_ws
 *     -> /v1/ws long connection (JSON control + binary audio frames)
 *     -> asr/llm/tts callbacks -> ADPCM decode -> audio->play_ref -> READY
 *   The local ADPCM buffer shrinks from 64 KB to 4 KB (VB_VOICE_ADPCM_MAX),
 *   because vb_pipe_set_stream() flushes every 200 ms chunk to the WS client;
 *   the freed SRAM gives the joint WSS/HTTPS + PM + OTA image its TLS heap.
 *   Runtime commands ("vb mode http|ws|status", "vb bargein") switch between
 *   the two transports and trigger L1+L2 barge-in (generation fencing).
 *
 * Threading: the audio frame callback runs on the audio worker and only
 * writes PCM bytes into the ring (no allocation, no blocking, no session
 * calls). The cloud completion callbacks run on the cloud worker and only
 * latch the result under a short mutex; WS callbacks and all WS transport I/O
 * run inline on the owner task (vb_voice_app_poll()) so no extra worker stack
 * is needed. The owner polls every ~10 ms.
 *
 * Memory: the caller owns the vb_voice_app_t instance (firmware-lifetime
 * static); the ADPCM output buffer, PCM ring and pipe storage live inside it.
 * In HTTP mode the ADPCM buffer stays owned by the app and valid until the
 * upload completion (vb_cloud.h source lifetime rule): the next capture starts
 * only after the session returned to LISTEN. In WS mode chunks are sent from
 * the pipe callback and only the current 200 ms chunk is live in the buffer.
 */
#ifndef VB_VOICE_APP_H
#define VB_VOICE_APP_H

#include "vb_audio.h"
#include "vb_cloud.h"
#include "vb_osal.h"
#include "vb_pipe.h"
#include "vb_ringbuf.h"
#include "vb_session.h"

#ifdef __cplusplus
extern "C" {
#endif

/* VB_VOICE_TRANSPORT selects the transport at compile time. The preprocessor
 * cannot evaluate the C enum values, so the WS build passes
 * VB_VOICE_TRANSPORT_WS_BUILD=1 (xr872_voice.mk: VB_VOICE_TRANSPORT=ws).
 * With it the local ADPCM buffer shrinks from the P0 64 KiB to 4 KiB and
 * vb_pipe_set_stream() feeds 200 ms chunks straight into vb_cloud_ws. */
#ifndef VB_VOICE_TRANSPORT_WS_BUILD
#define VB_VOICE_TRANSPORT_WS_BUILD 0
#endif
#ifndef VB_VOICE_TRANSPORT
#if VB_VOICE_TRANSPORT_WS_BUILD
#define VB_VOICE_TRANSPORT VB_TRANSPORT_WS
#else
#define VB_VOICE_TRANSPORT VB_TRANSPORT_HTTP
#endif
#endif
#include "vb_cloud_ws.h"

#if VB_VOICE_TRANSPORT_WS_BUILD
#define VB_VOICE_WS_ENABLED 1
/* 200 ms @ 16 kHz IMA ADPCM = 1600 B; 4 KiB covers two chunks plus endpoint
 * padding while releasing ~60 KiB of the P0 64 KiB batch buffer. */
#define VB_VOICE_ADPCM_MAX 4096u
#else
#define VB_VOICE_WS_ENABLED 0
/* 8 s at 16 kHz mono IMA ADPCM = 64000 bytes (the P0 maximum). */
#define VB_VOICE_ADPCM_MAX 64000u
#endif

/* 10 ms PCM16 mono frames buffered between the audio worker and the owner:
 * 50 frames = 500 ms at 16 kHz (160 samples * 2 bytes). */
#define VB_VOICE_PCM_RING_FRAMES 50u
#define VB_VOICE_PCM_RING_BYTES (VB_VOICE_PCM_RING_FRAMES * 160u * 2u)

#if VB_VOICE_WS_ENABLED
#define VB_VOICE_WS_TIMEOUT_MS_DEFAULT 4000u /* WS connect/read budget */
#define VB_VOICE_TTS_FRAME_MAX 160u /* one 10 ms PCM frame at 16 kHz */
#define VB_VOICE_TTS_QUEUE_SAMPLES (VB_VOICE_TTS_FRAME_MAX * 40u) /* 40 frames (400 ms @ 16 kHz) */
#endif

typedef struct vb_voice_app_cfg {
    const vb_audio_ops_t *audio;
    void *audio_ctx;
    const vb_osal_ops_t *osal;
    void *osal_ctx;
    const vb_cloud_ops_t *cloud;
    void *cloud_ctx;
    vb_audio_cfg_t audio_cfg;     /* 8000 or 16000, mono, 16 bit, 10 ms frames */
    vb_vad_cfg_t vad_cfg;         /* same sample rate; VAD/endpoint defaults */
    const char *gateway_url;
    const char *device_id;
    const char *session_id;
    uint32_t ping_interval_ms;
    /* Optional: non-zero while the cloud transport still has an upload slot
     * busy (e.g. a canceled request being torn down). The app then waits for
     * the trigger instead of starting a capture it could not submit. */
    int (*cloud_busy)(void *ctx);
    void *cloud_busy_ctx;
    /* Test hook: cancel every Nth accepted upload (0 = never). */
    uint32_t cancel_every;
    /* Stop asking for new captures after this many answers (0 = forever). */
    uint32_t target_answers;
    /* Owner-task callbacks (print / UI), never called from a worker loop. */
    void (*on_answer)(void *ctx, uint32_t round, uint32_t seq, uint32_t samples,
                      uint32_t bytes, const char *answer);
    void (*on_error)(void *ctx, uint32_t round, int status);
    void (*on_capture)(void *ctx, uint32_t round, uint32_t samples, uint32_t bytes);
    void *cb_ctx;
#if VB_VOICE_WS_ENABLED
    /* ---- WS streaming mode (VB_VOICE_TRANSPORT == VB_TRANSPORT_WS) ---- */
    const vb_http_transport_t *ws_transport; /* e.g. xr872_tls transport ops */
    void *ws_transport_ctx;                  /* e.g. &cloud.tls */
    const char *token;                       /* bearer token (may be NULL/"") */
    uint32_t ws_timeout_ms;                  /* WS connect/read budget */
    uint32_t ws_reply_timeout_ms;            /* utterance_end -> tts_end budget */
    void (*play_flush)(void *ctx);           /* L1 local playback flush */
    void *play_flush_ctx;
    void (*on_turn_start)(void *ctx, uint32_t round, uint16_t turn_id);
    void (*on_transcript)(void *ctx, uint16_t turn_id, int is_final, const char *text);
    void (*on_tts_start)(void *ctx, uint16_t turn_id, uint32_t sample_rate);
    void (*on_tts_end)(void *ctx, uint16_t turn_id, uint32_t chunks, uint32_t bytes);
    void (*on_turn_aborted)(void *ctx, uint16_t turn_id);
    void (*on_play_flush)(void *ctx, uint16_t turn_id);
    void (*on_ws_error)(void *ctx, uint16_t turn_id, const char *error, const char *detail);
    void (*on_mode_changed)(void *ctx, uint8_t mode);
    void (*on_mail_sent)(void *ctx, uint16_t turn_id, const char *msg_id,
                         const char *target, int pushed);
    void (*on_mail_notify)(void *ctx, uint32_t unread_count, const char *msg_id,
                           const char *sender, const char *transcript);
    void (*on_mail_empty)(void *ctx, uint16_t turn_id);
#endif
} vb_voice_app_cfg_t;

typedef struct vb_voice_app_stats {
    uint32_t captures;        /* pipe segments completed and submitted */
    uint32_t answers;         /* voice_result received and acknowledged */
    uint32_t errors;          /* session/cloud errors (including upload failures) */
    uint32_t canceled;        /* uploads canceled by the cancel_every hook */
    uint32_t pipe_failures;   /* pipe reached VB_PIPE_FAILED (overflow etc.) */
    uint32_t frames_in;       /* 10 ms frames written by the audio worker (sampled by stats) */
    uint32_t frames_dropped;  /* frames lost because the PCM ring was full (sampled by stats) */
    uint32_t bytes_uploaded;  /* ADPCM payload bytes submitted */
    uint32_t last_seq;
    uint32_t last_samples;
    uint32_t last_bytes;
#if VB_VOICE_WS_ENABLED
    uint32_t ws_chunks;       /* uplink 200 ms chunks sent on the WS transport */
    uint32_t ws_tts_chunks;   /* downlink TTS chunks decoded */
    uint32_t ws_tts_bytes;    /* downlink TTS ADPCM bytes decoded */
    uint32_t ws_tts_dropped;  /* TTS frames dropped (queue full) */
    uint32_t ws_bargeins;     /* barge-in requests issued */
    uint32_t ws_connects;     /* successful WS connects */
#endif
} vb_voice_app_stats_t;

typedef enum vb_voice_app_state {
    VB_VOICE_APP_IDLE = 0,
    VB_VOICE_APP_READY,       /* LISTEN, waiting for a trigger */
    VB_VOICE_APP_CAPTURING,   /* pipe running, frames consumed */
    VB_VOICE_APP_SUBMITTING,  /* pipe complete, waiting for a free upload slot */
    VB_VOICE_APP_UPLOADING    /* utterance handed to vb_session or WS turn active */
} vb_voice_app_state_t;

typedef struct vb_voice_app {
    vb_voice_app_cfg_t cfg;
    vb_audio_cfg_t audio_cfg;
    vb_session_t session;
    vb_pipe_t pipe;
    vb_ringbuf_t ring;
    uint8_t ring_buf[VB_VOICE_PCM_RING_BYTES];
    uint8_t adpcm[VB_VOICE_ADPCM_MAX];
    int lock;                  /* osal mutex id for the pending event slot */
    volatile uint8_t state;
    volatile uint8_t capturing;
    volatile uint8_t pending_answer;
    volatile uint8_t pending_error;
    volatile uint8_t halted;         /* 401: stop capturing until reconfigured */
    volatile int pending_error_status;
    char pending_answer_text[VB_CLOUD_ANSWER_MAX_BYTES + 1u];
    uint32_t upload_round;
    uint32_t upload_seq;
    uint32_t upload_samples;
    uint32_t upload_bytes;
    uint32_t answered_target;
    uint32_t cancel_every;
    uint32_t hold_until;       /* osal millis: no new trigger before this */
    volatile uint32_t frames_in;
    volatile uint32_t frames_dropped;
    vb_voice_app_stats_t stats;
    bool initialized;
    bool started;
#if VB_VOICE_WS_ENABLED
    vb_cloud_ws_t ws;
    vb_adpcm_state_t tts_dec;
    int16_t tts_q[VB_VOICE_TTS_QUEUE_SAMPLES];
    int16_t tts_partial[VB_VOICE_TTS_FRAME_MAX];
    uint16_t tts_q_len;        /* samples queued (whole 10 ms frames) */
    uint16_t tts_partial_len;  /* samples in tts_partial */
    uint8_t ws_mode;           /* vb_transport_mode_t: active transport */
    uint8_t ws_turn_active;    /* utterance_start..tts_end in flight */
    uint8_t ws_tts_ended;      /* tts_end for the active turn was received */
    uint8_t ws_want_poll;      /* drain one reply after barge-in while READY */
    uint8_t ws_pending_mode_valid;
    uint8_t ws_pending_mode;
    uint8_t ws_err_pending;
    uint16_t ws_turn_id;
    uint32_t ws_round;
    uint32_t ws_turn_bytes;
    uint32_t ws_turn_chunks;
    uint32_t ws_tts_chunks;
    uint32_t ws_tts_bytes;
    uint32_t ws_connect_failures;
    uint32_t ws_bargeins;
    uint32_t ws_hold_until;    /* osal millis: no WS reconnect before this */
    uint32_t ws_turn_start_ms; /* osal millis: utterance_end sent */
    uint32_t ws_last_poll_ms;  /* osal millis: last idle mail_notify poll */
    uint32_t ws_last_ping_ms;  /* osal millis: last idle keepalive ping */
    char ws_err_name[48];
    char ws_err_detail[96];
    bool session_started;      /* HTTP session connect() was issued */
#endif
} vb_voice_app_t;

/* Initialise the context: validates the config, initialises pipe/ring/session
 * and the audio port (does not start capture yet). Returns VB_OK or a negative
 * vb_status. */
int vb_voice_app_init(vb_voice_app_t *app, const vb_voice_app_cfg_t *cfg);

/* Start the session (connect) and the audio port. The owner task then calls
 * vb_voice_app_poll() in a loop. */
int vb_voice_app_start(vb_voice_app_t *app);

/* Owner-task pump: drains PCM frames into the pipe, submits a completed
 * utterance to the session, consumes answer/error events and asks
 * `trigger`-driven callers whether to start the next capture. `trigger` is
 * called when the app is READY (NULL = never auto-trigger). Returns VB_OK,
 * or a negative status on a fatal platform error. */
typedef int (*vb_voice_app_trigger_fn)(void *ctx);
int vb_voice_app_poll(vb_voice_app_t *app, vb_voice_app_trigger_fn trigger, void *trigger_ctx);

/* Stop capture, cancel any upload, stop the session and the audio port. */
void vb_voice_app_stop(vb_voice_app_t *app);

/* 1 when target_answers > 0 and that many answers were received and the app
 * is back in READY with no upload pending. */
int vb_voice_app_finished(const vb_voice_app_t *app);

const vb_voice_app_stats_t *vb_voice_app_stats(const vb_voice_app_t *app);
vb_voice_app_state_t vb_voice_app_state(const vb_voice_app_t *app);

#if VB_VOICE_WS_ENABLED
/* Runtime transport switch ("vb mode http" / "vb mode ws"). Only allowed in
 * READY; switching to HTTP closes the WS connection, switching to WS releases
 * the HTTP session and enables the vb_pipe streaming callback. The WS
 * connection itself is (re)established lazily by the next trigger/poll. */
int vb_voice_app_set_mode(vb_voice_app_t *app, vb_transport_mode_t mode);

/* Trigger L1+L2 barge-in on the WS transport ("vb bargein" / TALK key edge):
 * flush local playback, cancel the active capture or reply wait, bump the
 * generation fence and send the barge_in control message. */
int vb_voice_app_barge_in(vb_voice_app_t *app, const char *reason);

/* Start a kids voice-mail upload turn (channel="mail") on the WS transport. */
int vb_voice_app_send_mail(vb_voice_app_t *app, const char *target,
                           uint16_t *out_turn_id);

/* Request playback of the next unread incoming voice mail on the WS transport. */
int vb_voice_app_play_mail(vb_voice_app_t *app, uint16_t *out_turn_id);

vb_transport_mode_t vb_voice_app_transport_mode(const vb_voice_app_t *app);

typedef struct vb_voice_app_ws_info {
    uint8_t mode;              /* vb_transport_mode_t */
    uint8_t connected;         /* 1 while the WS transport has a connection */
    uint8_t ws_state;          /* vb_cloud_ws_state_t */
    uint16_t active_turn_id;
    uint32_t connects;
    uint32_t connect_failures;
    uint32_t bargeins;
    uint32_t dropped_stale_frames;
    uint32_t dropped_stale_events;
} vb_voice_app_ws_info_t;
void vb_voice_app_ws_info(const vb_voice_app_t *app, vb_voice_app_ws_info_t *info);
#endif

#ifdef __cplusplus
}
#endif

#endif /* VB_VOICE_APP_H */
