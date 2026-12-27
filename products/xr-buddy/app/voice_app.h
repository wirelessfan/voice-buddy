/* voice_app.h — shared voice conversation runtime for the XR-BUDDY boards.
 *
 * One utterance = one end-to-end round, independent of the platform:
 *
 *   audio capture (10 ms PCM16 frames, audio worker task)
 *     -> PCM ring (SPSC, lock-free)
 *     -> main-task poll: vb_pipe (VAD / onset / tail trim / IMA ADPCM)
 *     -> vb_session_submit_audio -> cloud audio source (vb_cloud_ops)
 *     -> voice_result -> on_answer -> vb_session_speak_done -> LISTEN
 *
 * Threading: the audio frame callback runs on the audio worker and only
 * writes PCM bytes into the ring (no allocation, no blocking, no session
 * calls). The cloud completion callbacks run on the cloud worker and only
 * latch the result under a short mutex; printing / state transitions happen
 * in vb_voice_app_poll() on the owner task. The owner polls every ~10 ms.
 *
 * Memory: the caller owns the vb_voice_app_t instance (firmware-lifetime
 * static); the ADPCM output buffer, PCM ring and pipe storage live inside it.
 * The ADPCM buffer stays owned by the app and valid until the upload
 * completion (vb_cloud.h source lifetime rule): the next capture starts only
 * after the session returned to LISTEN.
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

/* 8 s at 16 kHz mono IMA ADPCM = 64000 bytes (the P0 maximum). */
#define VB_VOICE_ADPCM_MAX 64000u
/* 10 ms PCM16 mono frames buffered between the audio worker and the owner:
 * 50 frames = 500 ms at 16 kHz (160 samples * 2 bytes). */
#define VB_VOICE_PCM_RING_FRAMES 50u
#define VB_VOICE_PCM_RING_BYTES (VB_VOICE_PCM_RING_FRAMES * 160u * 2u)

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
} vb_voice_app_stats_t;

typedef enum vb_voice_app_state {
    VB_VOICE_APP_IDLE = 0,
    VB_VOICE_APP_READY,       /* LISTEN, waiting for a trigger */
    VB_VOICE_APP_CAPTURING,   /* pipe running, frames consumed */
    VB_VOICE_APP_SUBMITTING,  /* pipe complete, waiting for a free upload slot */
    VB_VOICE_APP_UPLOADING    /* utterance handed to vb_session */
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

#ifdef __cplusplus
}
#endif

#endif /* VB_VOICE_APP_H */
