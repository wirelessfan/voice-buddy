/* voice_app.c — shared voice conversation runtime (see voice_app.h).
 *
 * Threading summary:
 *   audio worker  -> on_frame(): ring write only (no blocking, no alloc)
 *   cloud worker  -> session_answer()/session_error(): latch + mutex
 *   owner task    -> vb_voice_app_poll(): pipe processing, session submit,
 *                    callbacks (print), next-capture trigger
 */
#include "voice_app.h"

#include <stdio.h>
#include <string.h>

#define VB_VOICE_POLL_FRAMES 8u /* frames drained per poll (80 ms burst) */

static void app_lock(vb_voice_app_t *a)
{
    if (a->cfg.osal != NULL && a->cfg.osal->mutex_lock != NULL)
        a->cfg.osal->mutex_lock(a->cfg.osal_ctx, a->lock, 0xffffffffu);
}

static void app_unlock(vb_voice_app_t *a)
{
    if (a->cfg.osal != NULL && a->cfg.osal->mutex_unlock != NULL)
        a->cfg.osal->mutex_unlock(a->cfg.osal_ctx, a->lock);
}

/* ---- audio worker callback: copy the 10 ms frame into the ring ---- */
static void voice_on_frame(void *ctx, const vb_audio_frame_t *frame)
{
    vb_voice_app_t *a = ctx;

    a->frames_in++;
    if (!a->capturing || frame == NULL || frame->data == NULL ||
        frame->samples != a->audio_cfg.frame_samples)
        return;
    {
        uint32_t bytes = (uint32_t)frame->samples * sizeof(int16_t);
        uint32_t n = vb_ringbuf_write(&a->ring, frame->data, bytes);
        if (n < bytes) a->frames_dropped++;
    }
}

/* ---- session callbacks (cloud worker context): latch only ---- */
static void voice_session_answer(void *ctx, const char *answer, uint16_t len)
{
    vb_voice_app_t *a = ctx;
    size_t n = len < sizeof(a->pending_answer_text) - 1u ?
               len : sizeof(a->pending_answer_text) - 1u;

    app_lock(a);
    if (answer != NULL && n > 0u) memcpy(a->pending_answer_text, answer, n);
    a->pending_answer_text[n] = '\0';
    a->pending_answer = 1u;
    app_unlock(a);
}

static void voice_session_error(void *ctx, int status)
{
    vb_voice_app_t *a = ctx;

    app_lock(a);
    a->pending_error_status = status;
    a->pending_error = 1u;
    app_unlock(a);
}

/* ---- audio source for the ADPCM payload owned by the app ---- */
static int voice_source_read(void *ctx, uint32_t offset, uint8_t *dst,
                             uint16_t capacity, uint16_t *out_len)
{
    vb_voice_app_t *a = ctx;
    uint32_t left;

    if (offset >= a->upload_bytes) { *out_len = 0u; return VB_ERR_INVALID_ARG; }
    left = a->upload_bytes - offset;
    if (left > capacity) left = capacity;
    memcpy(dst, a->adpcm + offset, left);
    *out_len = (uint16_t)left;
    return VB_OK;
}

int vb_voice_app_init(vb_voice_app_t *app, const vb_voice_app_cfg_t *cfg)
{
    vb_session_cfg_t scfg;
    int rc;

    if (app == NULL || cfg == NULL || cfg->audio == NULL ||
        cfg->audio->init == NULL || cfg->audio->start == NULL ||
        cfg->audio->stop == NULL || cfg->cloud == NULL ||
        cfg->osal == NULL || cfg->osal->mutex_create == NULL ||
        cfg->gateway_url == NULL || cfg->device_id == NULL ||
        cfg->session_id == NULL) return VB_ERR_INVALID_ARG;
    if ((cfg->audio_cfg.sample_rate != 8000u && cfg->audio_cfg.sample_rate != 16000u) ||
        cfg->audio_cfg.channels != 1u || cfg->audio_cfg.bits != 16u ||
        cfg->audio_cfg.frame_samples != cfg->audio_cfg.sample_rate / 100u ||
        cfg->vad_cfg.sample_rate != cfg->audio_cfg.sample_rate)
        return VB_ERR_INVALID_ARG;

    memset(app, 0, sizeof(*app));
    app->cfg = *cfg;
    app->audio_cfg = cfg->audio_cfg;
    app->cancel_every = cfg->cancel_every;
    rc = vb_pipe_init(&app->pipe, &cfg->vad_cfg, app->adpcm, sizeof(app->adpcm));
    if (rc != VB_OK) return rc;
    rc = vb_ringbuf_init(&app->ring, app->ring_buf, sizeof(app->ring_buf));
    if (rc != VB_OK) return rc;
    app->lock = cfg->osal->mutex_create(cfg->osal_ctx);
    if (app->lock < 0) return app->lock;

    memset(&scfg, 0, sizeof(scfg));
    scfg.cloud_ops = cfg->cloud;
    scfg.cloud_ctx = cfg->cloud_ctx;
    scfg.gateway_url = cfg->gateway_url;
    scfg.device_id = cfg->device_id;
    scfg.session_id = cfg->session_id;
    scfg.ping_interval_ms = cfg->ping_interval_ms;
    scfg.on_answer = voice_session_answer;
    scfg.on_error = voice_session_error;
    scfg.cb_ctx = app;
    rc = vb_session_init(&app->session, &scfg);
    if (rc != VB_OK) return rc;

    rc = cfg->audio->init(cfg->audio_ctx, &cfg->audio_cfg, voice_on_frame, app);
    if (rc != VB_OK) return rc;
    app->state = VB_VOICE_APP_IDLE;
    app->initialized = true;
    return VB_OK;
}

int vb_voice_app_start(vb_voice_app_t *app)
{
    int rc;

    if (app == NULL || !app->initialized) return VB_ERR_INVALID_ARG;
    if (app->started) return VB_OK;
    rc = vb_session_start(&app->session);
    if (rc != VB_OK) return rc;
    rc = app->cfg.audio->start(app->cfg.audio_ctx);
    if (rc != VB_OK) {
        vb_session_stop(&app->session);
        return rc;
    }
    app->state = VB_VOICE_APP_READY;
    app->started = true;
    return VB_OK;
}

static void start_capture(vb_voice_app_t *app)
{
    /* drop stale frames from before the trigger, then let the worker write */
    uint8_t sink[32];

    while (vb_ringbuf_read(&app->ring, sink, sizeof(sink)) > 0u) { }
    vb_pipe_start(&app->pipe);
    app->capturing = 1u;
    app->state = VB_VOICE_APP_CAPTURING;
}

/* Take the pipe result and hand it to vb_session. The ADPCM buffer stays
 * owned by the app (vb_cloud.h source lifetime) until the upload completes.
 * Returns VB_ERR_BUSY when the cloud transport has no free slot yet: the
 * result stays in the pipe and the next poll retries. */
static int submit_capture(vb_voice_app_t *app)
{
    vb_pipe_result_t res;
    vb_cloud_audio_meta_t meta;
    vb_cloud_audio_source_t source;
    uint32_t round;
    int rc;

    rc = vb_pipe_result(&app->pipe, &res);
    if (rc != VB_OK || res.payload_bytes == 0u || res.payload_bytes > sizeof(app->adpcm)) {
        app->capturing = 0u;
        app->stats.pipe_failures++;
        app->state = VB_VOICE_APP_READY;
        return VB_OK;
    }
    if (app->cfg.cloud_busy != NULL && app->cfg.cloud_busy(app->cfg.cloud_busy_ctx)) {
        app->capturing = 0u;
        app->state = VB_VOICE_APP_SUBMITTING;
        return VB_ERR_BUSY; /* retry when the previous slot is free */
    }
    round = app->stats.captures + 1u;
    memset(&meta, 0, sizeof(meta));
    meta.sample_rate = res.sample_rate;
    meta.sample_count = res.sample_count;
    meta.duration_ms = res.duration_ms;
    meta.payload_bytes = res.payload_bytes;
    meta.channels = 1u;
    meta.profile = res.sample_rate == 16000u ? VB_CLOUD_PROFILE_STANDARD
                                             : VB_CLOUD_PROFILE_LOW_COST;
    source.read = voice_source_read;
    source.ctx = app;
    app->capturing = 0u;
    app->state = VB_VOICE_APP_UPLOADING;
    rc = vb_session_submit_audio(&app->session, &meta, &source);
    if (rc != VB_OK) {
        app->stats.errors++;
        if (app->cfg.on_error != NULL)
            app->cfg.on_error(app->cfg.cb_ctx, round, rc);
        app->state = VB_VOICE_APP_READY;
        return VB_OK;
    }
    app->upload_round = round;
    app->upload_samples = res.sample_count;
    app->upload_bytes = res.payload_bytes;
    app->upload_seq = app->session.pending_seq;
    app->stats.captures++;
    app->stats.bytes_uploaded += res.payload_bytes;
    app->stats.last_seq = app->upload_seq;
    app->stats.last_samples = res.sample_count;
    app->stats.last_bytes = res.payload_bytes;
    if (app->cfg.on_capture != NULL)
        app->cfg.on_capture(app->cfg.cb_ctx, round, res.sample_count, res.payload_bytes);
    /* test hook: cancel every Nth accepted upload */
    if (app->cancel_every != 0u && (app->stats.captures % app->cancel_every) == 0u) {
        if (vb_session_cancel_audio(&app->session) == VB_OK) {
            app->stats.canceled++;
            app->state = VB_VOICE_APP_READY;
        }
    }
    return VB_OK;
}

int vb_voice_app_poll(vb_voice_app_t *app, vb_voice_app_trigger_fn trigger,
                      void *trigger_ctx)
{
    uint8_t frame[VB_PIPE_FRAME_SAMPLES_MAX * 2u];
    uint32_t frame_bytes;
    uint32_t drained = 0u;

    if (app == NULL || !app->initialized) return VB_ERR_INVALID_ARG;
    if (!app->started) return VB_ERR_NOT_READY;

    /* 1. answer latched by the cloud worker */
    if (app->pending_answer) {
        char text[sizeof(app->pending_answer_text)];
        uint32_t seq;

        app_lock(app);
        memcpy(text, app->pending_answer_text, sizeof(text));
        text[sizeof(text) - 1u] = '\0';
        app->pending_answer = 0u;
        app_unlock(app);
        seq = app->upload_seq;
        app->stats.answers++;
        app->answered_target++;
        if (app->state == VB_VOICE_APP_UPLOADING) app->state = VB_VOICE_APP_READY;
        (void)vb_session_speak_done(&app->session);
        if (app->cfg.on_answer != NULL)
            app->cfg.on_answer(app->cfg.cb_ctx, app->upload_round, seq,
                               app->upload_samples, app->upload_bytes, text);
    }

    /* 2. error latched by the cloud worker / session */
    if (app->pending_error) {
        int status;

        app_lock(app);
        status = app->pending_error_status;
        app->pending_error = 0u;
        app_unlock(app);
        app->stats.errors++;
        if (status == VB_ERR_CLOUD_HTTP(401)) app->halted = 1u;
        if (app->state == VB_VOICE_APP_UPLOADING) app->state = VB_VOICE_APP_READY;
        if (app->cfg.on_error != NULL)
            app->cfg.on_error(app->cfg.cb_ctx, app->upload_round, status);
    }

    /* 3. SUBMITTING: the pipe finished while the cloud slot was busy */
    if (app->state == VB_VOICE_APP_SUBMITTING) {
        (void)submit_capture(app);
        return VB_OK;
    }

    /* 4. READY: wait for the trigger (button / test loop). A canceled upload
     * still being torn down keeps the slot busy: do not overwrite the ADPCM
     * buffer the transport may still be reading. */
    if (app->state == VB_VOICE_APP_READY) {
        if (trigger != NULL && !app->halted &&
            !(app->cfg.cloud_busy != NULL && app->cfg.cloud_busy(app->cfg.cloud_busy_ctx)) &&
            (app->cfg.target_answers == 0u ||
             app->answered_target < app->cfg.target_answers)) {
            /* drain frames produced while idle so capture starts clean */
            while (vb_ringbuf_read(&app->ring, frame, sizeof(frame)) > 0u) { }
            if (trigger(trigger_ctx) != 0) {
                start_capture(app);
            }
        }
        return VB_OK;
    }

    /* 5. CAPTURING: feed the pipe from the ring */
    if (app->state == VB_VOICE_APP_CAPTURING) {
        frame_bytes = (uint32_t)app->audio_cfg.frame_samples * sizeof(int16_t);
        while (drained < VB_VOICE_POLL_FRAMES &&
               vb_ringbuf_read(&app->ring, frame, frame_bytes) == frame_bytes) {
            int rc;

            drained++;
            rc = vb_pipe_process(&app->pipe, (const int16_t *)frame,
                                 app->audio_cfg.frame_samples);
            if (rc == VB_OK && app->pipe.state == VB_PIPE_COMPLETE) {
                (void)submit_capture(app);
                break;
            }
            if (rc != VB_OK || app->pipe.state == VB_PIPE_FAILED) {
                app->capturing = 0u;
                app->stats.pipe_failures++;
                app->state = VB_VOICE_APP_READY;
                break;
            }
        }
    }
    return VB_OK;
}

void vb_voice_app_stop(vb_voice_app_t *app)
{
    if (app == NULL || !app->initialized) return;
    app->capturing = 0u;
    if (app->state == VB_VOICE_APP_UPLOADING) {
        (void)vb_session_cancel_audio(&app->session);
    }
    if (app->started) {
        app->cfg.audio->stop(app->cfg.audio_ctx);
        vb_session_stop(&app->session);
        app->started = false;
    }
    app->state = VB_VOICE_APP_IDLE;
}

int vb_voice_app_finished(const vb_voice_app_t *app)
{
    if (app == NULL || !app->initialized) return 0;
    if (app->cfg.target_answers == 0u) return 0;
    if (app->pending_answer || app->pending_error) return 0;
    return app->stats.answers >= app->cfg.target_answers &&
           app->state == VB_VOICE_APP_READY && !app->capturing;
}

const vb_voice_app_stats_t *vb_voice_app_stats(const vb_voice_app_t *app)
{
    if (app == NULL) return NULL;
    /* live counters written by the audio worker are read here (not in the
     * struct copy the worker cannot update) */
    ((vb_voice_app_t *)app)->stats.frames_in = app->frames_in;
    ((vb_voice_app_t *)app)->stats.frames_dropped = app->frames_dropped;
    return &app->stats;
}

vb_voice_app_state_t vb_voice_app_state(const vb_voice_app_t *app)
{
    return app != NULL ? (vb_voice_app_state_t)app->state : VB_VOICE_APP_IDLE;
}
