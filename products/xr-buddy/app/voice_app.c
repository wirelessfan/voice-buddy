/* voice_app.c — shared voice conversation runtime (see voice_app.h).
 *
 * Threading summary:
 *   audio worker  -> on_frame(): ring write only (no blocking, no alloc)
 *   cloud worker  -> session_answer()/session_error(): latch + mutex
 *   owner task    -> vb_voice_app_poll(): pipe processing, session/WS submit,
 *                    callbacks (print), next-capture trigger, mode switches
 *   WS mode callbacks and vb_cloud_ws transport I/O run inline on the owner
 *   task; no additional worker stack is needed.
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

/* ---- audio source for the ADPCM payload owned by the app (HTTP mode) ---- */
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

/* 1 while a runtime transport switch is queued for the next READY boundary
 * (never in the HTTP-only build). */
static int app_mode_switch_pending(const vb_voice_app_t *a)
{
#if VB_VOICE_WS_ENABLED
    return a->ws_pending_mode_valid != 0u;
#else
    (void)a;
    return 0;
#endif
}

#if VB_VOICE_WS_ENABLED
/* ========================================================================== */
/* WS streaming mode (VB_VOICE_TRANSPORT == VB_TRANSPORT_WS)                   */
/* ========================================================================== */

static uint32_t app_now_ms(vb_voice_app_t *a)
{
    if (a->cfg.osal != NULL && a->cfg.osal->millis != NULL)
        return a->cfg.osal->millis(a->cfg.osal_ctx);
    return 0u;
}

static void ws_reset_playback(vb_voice_app_t *a)
{
    vb_adpcm_reset(&a->tts_dec);
    a->tts_q_len = 0u;
    a->tts_partial_len = 0u;
}

/* Append decoded TTS PCM; complete 10 ms frames are queued for play_ref(). */
static void ws_tts_append(vb_voice_app_t *a, const int16_t *pcm, uint32_t samples)
{
    uint32_t i;
    uint16_t frame = a->audio_cfg.frame_samples;

    for (i = 0u; i < samples; i++) {
        a->tts_partial[a->tts_partial_len++] = pcm[i];
        if (a->tts_partial_len >= frame) {
            if (a->tts_q_len + frame <= VB_VOICE_TTS_QUEUE_SAMPLES) {
                memcpy(a->tts_q + a->tts_q_len, a->tts_partial,
                       (size_t)frame * sizeof(int16_t));
                a->tts_q_len = (uint16_t)(a->tts_q_len + frame);
            } else {
                a->stats.ws_tts_dropped++;
            }
            a->tts_partial_len = 0u;
        }
    }
}

/* Feed queued TTS frames to the audio port. A full playback ring leaves the
 * frame queued for the next poll; other errors drop it. */
static void ws_tts_drain(vb_voice_app_t *a)
{
    uint16_t frame = a->audio_cfg.frame_samples;

    while (a->tts_q_len >= frame && a->cfg.audio->play_ref != NULL) {
        int rc = a->cfg.audio->play_ref(a->cfg.audio_ctx, a->tts_q, frame);

        if (rc == VB_ERR_BUSY || rc == VB_ERR_NOT_READY) break;
        if (rc != VB_OK) a->stats.ws_tts_dropped++;
        if (a->tts_q_len > frame)
            memmove(a->tts_q, a->tts_q + frame,
                    (size_t)(a->tts_q_len - frame) * sizeof(int16_t));
        a->tts_q_len = (uint16_t)(a->tts_q_len - frame);
    }
}

static void ws_on_play_flush(void *ctx, uint16_t turn_id)
{
    vb_voice_app_t *a = ctx;

    ws_reset_playback(a);
    if (a->cfg.play_flush != NULL)
        a->cfg.play_flush(a->cfg.play_flush_ctx);
    if (a->cfg.on_play_flush != NULL)
        a->cfg.on_play_flush(a->cfg.cb_ctx, turn_id);
}

static void ws_on_asr(void *ctx, uint16_t turn_id, int is_final, const char *text)
{
    vb_voice_app_t *a = ctx;

    if (a->cfg.on_transcript != NULL)
        a->cfg.on_transcript(a->cfg.cb_ctx, turn_id, is_final,
                             text != NULL ? text : "");
}

static void ws_on_llm(void *ctx, uint16_t turn_id, int is_final, const char *text)
{
    vb_voice_app_t *a = ctx;

    if (!is_final) return;
    a->stats.answers++;
    a->answered_target++;
    if (a->cfg.on_answer != NULL)
        a->cfg.on_answer(a->cfg.cb_ctx, a->upload_round, (uint32_t)a->ws_turn_id,
                         a->upload_samples, a->upload_bytes,
                         text != NULL ? text : "");
}

static void ws_on_tts_start(void *ctx, uint16_t turn_id, uint32_t sample_rate)
{
    vb_voice_app_t *a = ctx;

    ws_reset_playback(a);
    if (a->cfg.on_tts_start != NULL)
        a->cfg.on_tts_start(a->cfg.cb_ctx, turn_id, sample_rate);
}

static void ws_on_tts_chunk(void *ctx, const vb_ws_audio_hdr_t *hdr,
                            const uint8_t *data, uint16_t len)
{
    vb_voice_app_t *a = ctx;
    uint16_t off = 0u;
    int16_t pcm[64];

    if (hdr == NULL || (data == NULL && len > 0u)) return;
    if (hdr->turn_id != a->ws_turn_id) return; /* generation fence (client already filters) */
    a->stats.ws_tts_chunks++;
    a->stats.ws_tts_bytes += len;
    a->ws_tts_chunks++;
    a->ws_tts_bytes += len;
    ws_tts_drain(a);
    while (off < len) {
        uint16_t nb = (uint16_t)(len - off);
        uint32_t ns;

        if (nb > 32u) nb = 32u; /* 32 bytes -> 64 samples */
        ns = (uint32_t)nb * 2u;
        if (vb_adpcm_decode(&a->tts_dec, data + off, nb, ns, pcm, 64u) != VB_OK)
            break;
        ws_tts_append(a, pcm, ns);
        ws_tts_drain(a);
        off = (uint16_t)(off + nb);
    }
}

static void ws_on_tts_end(void *ctx, uint16_t turn_id)
{
    vb_voice_app_t *a = ctx;

    if (turn_id != a->ws_turn_id) return;
    a->ws_tts_ended = 1u;
    a->ws_turn_active = 0u;
    if (a->state == VB_VOICE_APP_UPLOADING)
        a->state = VB_VOICE_APP_READY;
    if (a->cfg.on_tts_end != NULL)
        a->cfg.on_tts_end(a->cfg.cb_ctx, turn_id, a->ws_tts_chunks, a->ws_tts_bytes);
}

static void ws_on_turn_aborted(void *ctx, uint16_t turn_id)
{
    vb_voice_app_t *a = ctx;

    a->ws_want_poll = 0u;
    if (turn_id == a->ws_turn_id) {
        a->ws_turn_active = 0u;
        if (a->state == VB_VOICE_APP_UPLOADING || a->state == VB_VOICE_APP_CAPTURING)
            a->state = VB_VOICE_APP_READY;
    }
    if (a->cfg.on_turn_aborted != NULL)
        a->cfg.on_turn_aborted(a->cfg.cb_ctx, turn_id);
}

static void ws_on_mail_sent(void *ctx, uint16_t turn_id, const char *msg_id,
                            const char *target, int pushed)
{
    vb_voice_app_t *a = ctx;

    if (turn_id == a->ws_turn_id) {
        a->ws_turn_active = 0u;
        if (a->state == VB_VOICE_APP_UPLOADING)
            a->state = VB_VOICE_APP_READY;
    }
    if (a->cfg.on_mail_sent != NULL)
        a->cfg.on_mail_sent(a->cfg.cb_ctx, turn_id, msg_id, target, pushed);
}

static void ws_on_mail_notify(void *ctx, uint32_t unread_count, const char *msg_id,
                              const char *sender, const char *transcript)
{
    vb_voice_app_t *a = ctx;

    if (a->cfg.on_mail_notify != NULL)
        a->cfg.on_mail_notify(a->cfg.cb_ctx, unread_count, msg_id, sender, transcript);
}

static void ws_on_mail_empty(void *ctx, uint16_t turn_id)
{
    vb_voice_app_t *a = ctx;

    if (turn_id == a->ws_turn_id) {
        a->ws_turn_active = 0u;
        if (a->state == VB_VOICE_APP_UPLOADING)
            a->state = VB_VOICE_APP_READY;
    }
    if (a->cfg.on_mail_empty != NULL)
        a->cfg.on_mail_empty(a->cfg.cb_ctx, turn_id);
}

static void ws_on_error(void *ctx, uint16_t turn_id, const char *error,
                        const char *detail)
{
    vb_voice_app_t *a = ctx;
    const char *e = error != NULL ? error : "";
    const char *d = detail != NULL ? detail : "";
    size_t en = strlen(e);
    size_t dn = strlen(d);

    if (en >= sizeof(a->ws_err_name)) en = sizeof(a->ws_err_name) - 1u;
    if (dn >= sizeof(a->ws_err_detail)) dn = sizeof(a->ws_err_detail) - 1u;
    memcpy(a->ws_err_name, e, en);
    a->ws_err_name[en] = '\0';
    memcpy(a->ws_err_detail, d, dn);
    a->ws_err_detail[dn] = '\0';
    a->ws_err_pending = 1u;
    a->ws_want_poll = 0u;
    a->ws_turn_active = 0u;
    a->stats.errors++;
    if (a->state == VB_VOICE_APP_UPLOADING || a->state == VB_VOICE_APP_CAPTURING)
        a->state = VB_VOICE_APP_READY;
    if (a->cfg.on_ws_error != NULL)
        a->cfg.on_ws_error(a->cfg.cb_ctx, turn_id, a->ws_err_name, a->ws_err_detail);
    if (a->cfg.on_error != NULL)
        a->cfg.on_error(a->cfg.cb_ctx, a->upload_round, VB_ERR_IO);
}

/* vb_pipe streaming chunk callback: 200 ms ADPCM chunks go straight to the
 * WS binary frame sender (8-byte LE audio header, FIRST/LAST flags). */
static int ws_chunk_cb(void *ctx, const uint8_t *data, uint16_t len,
                       uint16_t samples, uint8_t flags)
{
    vb_voice_app_t *a = ctx;
    int rc;

    (void)samples;
    if (a->ws_mode != VB_TRANSPORT_WS || !a->ws_turn_active)
        return VB_ERR_STATE;
    rc = vb_cloud_ws_send_audio_chunk(&a->ws, data, len, flags);
    if (rc != VB_OK) {
        a->ws_err_pending = 1u;
        return rc;
    }
    a->stats.ws_chunks++;
    a->ws_turn_chunks++;
    a->ws_turn_bytes += len;
    return VB_OK;
}

static int ws_ensure_connected(vb_voice_app_t *a, uint32_t now)
{
    int rc;

    if (a->ws.conn != NULL && a->ws.state != VB_CLOUD_WS_DISCONNECTED)
        return VB_OK;
    if (a->ws_hold_until != 0u && (int32_t)(now - a->ws_hold_until) < 0)
        return VB_ERR_NOT_READY;
    rc = vb_cloud_ws_connect(&a->ws);
    if (rc != VB_OK) {
        a->ws_connect_failures++;
        a->ws_hold_until = now + 500u;
        return rc;
    }
    a->stats.ws_connects++;
    a->ws_hold_until = 0u;
    return VB_OK;
}

static int ws_start_capture(vb_voice_app_t *a)
{
    uint16_t tid = 0u;
    uint8_t sink[32];
    int rc;

    rc = vb_cloud_ws_start_turn(&a->ws, &tid);
    if (rc != VB_OK) return rc;
    a->ws_turn_id = tid;
    a->ws_turn_active = 1u;
    a->ws_turn_chunks = 0u;
    a->ws_turn_bytes = 0u;
    a->ws_tts_chunks = 0u;
    a->ws_tts_bytes = 0u;
    a->ws_tts_ended = 0u;
    a->ws_err_pending = 0u;
    a->ws_round = a->stats.captures + 1u;
    ws_reset_playback(a);
    if (a->cfg.on_turn_start != NULL)
        a->cfg.on_turn_start(a->cfg.cb_ctx, a->ws_round, tid);
    while (vb_ringbuf_read(&a->ring, sink, sizeof(sink)) > 0u) { }
    vb_pipe_start(&a->pipe);
    a->capturing = 1u;
    a->state = VB_VOICE_APP_CAPTURING;
    return VB_OK;
}

/* The streaming pipe emitted its LAST chunk in ws_chunk_cb(); close the turn
 * with utterance_end and enter WAIT_REPLY. */
static void ws_submit_capture(vb_voice_app_t *a)
{
    vb_pipe_result_t res;
    uint32_t round = a->stats.captures + 1u;
    int rc;

    a->capturing = 0u;
    rc = vb_pipe_result(&a->pipe, &res);
    if (!a->ws_turn_active) {
        a->state = VB_VOICE_APP_READY;
        return;
    }
    if (rc != VB_OK || res.sample_count == 0u) {
        a->stats.pipe_failures++;
        a->ws_turn_active = 0u;
        a->state = VB_VOICE_APP_READY;
        return;
    }
    a->upload_round = round;
    a->upload_samples = res.sample_count;
    a->upload_bytes = a->ws_turn_bytes;
    a->upload_seq = a->ws_turn_id;
    rc = vb_cloud_ws_end_turn(&a->ws, res.sample_count, res.duration_ms);
    if (rc != VB_OK) {
        a->stats.errors++;
        a->ws_turn_active = 0u;
        a->state = VB_VOICE_APP_READY;
        if (a->ws.conn != NULL) vb_cloud_ws_close(&a->ws);
        a->ws_hold_until = app_now_ms(a) + 500u;
        if (a->cfg.on_error != NULL)
            a->cfg.on_error(a->cfg.cb_ctx, round, rc);
        return;
    }
    a->stats.captures++;
    a->stats.bytes_uploaded += a->ws_turn_bytes;
    a->stats.last_seq = a->ws_turn_id;
    a->stats.last_samples = res.sample_count;
    a->stats.last_bytes = a->ws_turn_bytes;
    a->ws_turn_start_ms = app_now_ms(a);
    if (a->cfg.on_capture != NULL)
        a->cfg.on_capture(a->cfg.cb_ctx, round, res.sample_count, a->ws_turn_bytes);
    a->state = VB_VOICE_APP_UPLOADING;
}

/* Owner-task WS pump (only while the active transport is WS). */
static int ws_poll(vb_voice_app_t *app, vb_voice_app_trigger_fn trigger,
                   void *trigger_ctx)
{
    uint8_t frame[VB_PIPE_FRAME_SAMPLES_MAX * 2u];
    uint32_t frame_bytes;
    uint32_t drained = 0u;
    uint32_t now;
    int rc;

    ws_tts_drain(app);
    now = app_now_ms(app);

    if (app->state == VB_VOICE_APP_READY) {
        /* drain a pending reply (turn_aborted after barge-in, ping/close);
         * keep polling until on_turn_aborted clears the flag or the reply
         * budget expires (TLS reads can return one record per poll). */
        if (app->ws_want_poll && app->ws.conn != NULL) {
            if (app->cfg.ws_reply_timeout_ms != 0u &&
                now - app->ws_turn_start_ms >= app->cfg.ws_reply_timeout_ms) {
                app->ws_want_poll = 0u;
            } else {
                rc = vb_cloud_ws_poll(&app->ws, 20u);
                app->ws_last_poll_ms = now;
                if (rc != VB_OK && rc != VB_ERR_TIMEOUT) {
                    if (app->ws.conn != NULL) vb_cloud_ws_close(&app->ws);
                    app->ws_want_poll = 0u;
                    app->ws_hold_until = app_now_ms(app) + 500u;
                }
                now = app_now_ms(app);
            }
        } else if (app->ws.conn != NULL) {
            /* Idle READY maintenance: low-frequency poll for unsolicited mail_notify
             * and periodic WS Ping keepalive so the gateway's 30 s idle timeout
             * does not silently drop the socket. */
            if (now - app->ws_last_ping_ms >= 15000u) {
                app->ws_last_ping_ms = now;
                rc = vb_cloud_ws_ping(&app->ws);
                if (rc != VB_OK) {
                    vb_cloud_ws_close(&app->ws);
                    app->ws_hold_until = app_now_ms(app) + 500u;
                }
            }
            if (app->ws.conn != NULL && now - app->ws_last_poll_ms >= 50u) {
                app->ws_last_poll_ms = now;
                rc = vb_cloud_ws_poll(&app->ws, 5u);
                if (rc != VB_OK && rc != VB_ERR_TIMEOUT) {
                    if (app->ws.conn != NULL) vb_cloud_ws_close(&app->ws);
                    app->ws_hold_until = app_now_ms(app) + 500u;
                }
                now = app_now_ms(app);
            }
        }
        if (trigger != NULL && !app->halted &&
            !app_mode_switch_pending(app) &&
            (app->cfg.target_answers == 0u ||
             app->answered_target < app->cfg.target_answers)) {
            while (vb_ringbuf_read(&app->ring, frame, sizeof(frame)) > 0u) { }
            if (trigger(trigger_ctx) != 0) {
                rc = ws_ensure_connected(app, now);
                if (rc == VB_OK) {
                    rc = ws_start_capture(app);
                    if (rc != VB_OK) {
                        app->stats.errors++;
                        if (app->cfg.on_error != NULL)
                            app->cfg.on_error(app->cfg.cb_ctx, app->upload_round, rc);
                    }
                } else if (rc != VB_ERR_NOT_READY) {
                    app->stats.errors++;
                    if (app->cfg.on_error != NULL)
                        app->cfg.on_error(app->cfg.cb_ctx, app->upload_round, rc);
                }
            }
        }
        return VB_OK;
    }

    if (app->state == VB_VOICE_APP_CAPTURING) {
        frame_bytes = (uint32_t)app->audio_cfg.frame_samples * sizeof(int16_t);
        while (drained < VB_VOICE_POLL_FRAMES &&
               vb_ringbuf_read(&app->ring, frame, frame_bytes) == frame_bytes) {
            drained++;
            rc = vb_pipe_process(&app->pipe, (const int16_t *)frame,
                                 app->audio_cfg.frame_samples);
            if (rc == VB_OK && app->pipe.state == VB_PIPE_COMPLETE) {
                ws_submit_capture(app);
                break;
            }
            if (rc != VB_OK || app->pipe.state == VB_PIPE_FAILED) {
                app->capturing = 0u;
                app->stats.pipe_failures++;
                if (app->ws_err_pending) {
                    app->ws_err_pending = 0u;
                    app->stats.errors++;
                    if (app->cfg.on_error != NULL)
                        app->cfg.on_error(app->cfg.cb_ctx, app->ws_round, rc);
                    vb_cloud_ws_close(&app->ws);
                    app->ws_hold_until = app_now_ms(app) + 500u;
                } else if (app->ws_turn_active) {
                    (void)vb_cloud_ws_barge_in(&app->ws, "pipe");
                    app->ws_bargeins++;
                    app->stats.ws_bargeins++;
                }
                app->ws_turn_active = 0u;
                app->state = VB_VOICE_APP_READY;
                break;
            }
        }
        ws_tts_drain(app);
        return VB_OK;
    }

    if (app->state == VB_VOICE_APP_UPLOADING) {
        rc = vb_cloud_ws_poll(&app->ws, 5u);
        if (rc != VB_OK && rc != VB_ERR_TIMEOUT) {
            app->stats.errors++;
            if (app->cfg.on_error != NULL)
                app->cfg.on_error(app->cfg.cb_ctx, app->upload_round, rc);
            if (app->ws.conn != NULL) vb_cloud_ws_close(&app->ws);
            app->ws_turn_active = 0u;
            app->ws_hold_until = app_now_ms(app) + 500u;
            app->state = VB_VOICE_APP_READY;
        } else if (app->ws_turn_active && app->cfg.ws_reply_timeout_ms != 0u) {
            now = app_now_ms(app);
            if (now - app->ws_turn_start_ms >= app->cfg.ws_reply_timeout_ms) {
                app->stats.errors++;
                if (app->cfg.on_error != NULL)
                    app->cfg.on_error(app->cfg.cb_ctx, app->upload_round,
                                      VB_ERR_TIMEOUT);
                (void)vb_cloud_ws_barge_in(&app->ws, "timeout");
                app->ws_want_poll = 1u;
                app->ws_turn_start_ms = app_now_ms(app);
                app->ws_turn_active = 0u;
                app->state = VB_VOICE_APP_READY;
            }
        }
        ws_tts_drain(app);
        return VB_OK;
    }
    return VB_OK;
}

/* Apply a transport switch at a safe boundary (READY, no active turn). */
static int voice_apply_mode(vb_voice_app_t *app, vb_transport_mode_t mode)
{
    int rc;

    if (mode == VB_TRANSPORT_WS) {
        if (app->ws_mode == VB_TRANSPORT_WS) return VB_OK;
        if (app->session_started) {
            (void)vb_session_stop(&app->session);
            app->session_started = false;
        }
        app->ws_turn_active = 0u;
        app->ws_tts_ended = 0u;
        app->ws_want_poll = 0u;
        app->ws_err_pending = 0u;
        ws_reset_playback(app);
        rc = vb_pipe_set_stream(&app->pipe, ws_chunk_cb, app, 0u);
        if (rc != VB_OK) return rc;
        app->ws_mode = (uint8_t)VB_TRANSPORT_WS;
        app->ws_hold_until = 0u;
    } else if (mode == VB_TRANSPORT_HTTP) {
        if (app->ws_mode == VB_TRANSPORT_HTTP) return VB_OK;
        if (app->ws.conn != NULL) vb_cloud_ws_close(&app->ws);
        app->ws_turn_active = 0u;
        app->ws_want_poll = 0u;
        app->ws_err_pending = 0u;
        ws_reset_playback(app);
        rc = vb_pipe_set_stream(&app->pipe, NULL, NULL, 0u);
        if (rc != VB_OK) return rc;
        if (!app->session_started) {
            rc = vb_session_start(&app->session);
            if (rc != VB_OK) return rc;
            app->session_started = true;
        }
        app->ws_mode = (uint8_t)VB_TRANSPORT_HTTP;
    } else {
        return VB_ERR_INVALID_ARG;
    }
    if (app->cfg.on_mode_changed != NULL)
        app->cfg.on_mode_changed(app->cfg.cb_ctx, app->ws_mode);
    return VB_OK;
}

int vb_voice_app_set_mode(vb_voice_app_t *app, vb_transport_mode_t mode)
{
    if (app == NULL || !app->initialized) return VB_ERR_INVALID_ARG;
    if (mode != VB_TRANSPORT_HTTP && mode != VB_TRANSPORT_WS)
        return VB_ERR_INVALID_ARG;
    if ((uint8_t)mode == app->ws_mode) {
        app->ws_pending_mode_valid = 0u;
        return VB_OK;
    }
    if (app->state == VB_VOICE_APP_READY && !app->ws_turn_active && !app->capturing &&
        !(app->cfg.cloud_busy != NULL && app->cfg.cloud_busy(app->cfg.cloud_busy_ctx))) {
        app->ws_pending_mode_valid = 0u;
        return voice_apply_mode(app, mode);
    }
    /* busy (capturing/uploading): apply at the next READY boundary */
    app->ws_pending_mode = (uint8_t)mode;
    app->ws_pending_mode_valid = 1u;
    return VB_OK;
}

int vb_voice_app_barge_in(vb_voice_app_t *app, const char *reason)
{
    int rc;

    if (app == NULL || !app->initialized) return VB_ERR_INVALID_ARG;
    if (app->ws_mode != VB_TRANSPORT_WS) return VB_ERR_NOT_SUPPORTED;
    if (app->ws.conn == NULL || app->ws.state == VB_CLOUD_WS_DISCONNECTED)
        return VB_ERR_STATE;
    if (!app->ws_turn_active && app->state != VB_VOICE_APP_CAPTURING)
        return VB_ERR_STATE;
    if (app->capturing || app->state == VB_VOICE_APP_CAPTURING) {
        app->capturing = 0u;
        (void)vb_pipe_cancel(&app->pipe);
    }
    rc = vb_cloud_ws_barge_in(&app->ws, reason);
    /* vb_cloud_ws_barge_in() already completed L1 locally (flushed playback,
     * bumped active_turn_id, reset ws state to IDLE) before attempting L2.
     * Always clear local turn state; if L2 send failed, tear down the broken
     * socket with backoff so voice_app never gets stuck in UPLOADING. */
    app->ws_turn_active = 0u;
    app->state = VB_VOICE_APP_READY;
    ws_reset_playback(app);
    if (rc == VB_OK) {
        app->ws_bargeins++;
        app->stats.ws_bargeins++;
        app->ws_want_poll = 1u;
        app->ws_turn_start_ms = app_now_ms(app);
    } else {
        app->ws_want_poll = 0u;
        if (app->ws.conn != NULL) vb_cloud_ws_close(&app->ws);
        app->ws_hold_until = app_now_ms(app) + 500u;
    }
    return rc;
}

int vb_voice_app_send_mail(vb_voice_app_t *app, const char *target,
                           uint16_t *out_turn_id)
{
    uint16_t tid = 0u;
    uint32_t now;
    int rc;

    if (app == NULL || !app->initialized) return VB_ERR_INVALID_ARG;
    if (app->ws_mode != VB_TRANSPORT_WS) return VB_ERR_NOT_SUPPORTED;
    now = app_now_ms(app);
    rc = ws_ensure_connected(app, now);
    if (rc != VB_OK) return rc;
    rc = vb_cloud_ws_start_mail_turn(&app->ws, target, &tid);
    if (rc != VB_OK) {
        if (app->ws.conn != NULL) vb_cloud_ws_close(&app->ws);
        app->ws_hold_until = app_now_ms(app) + 500u;
        return rc;
    }
    app->ws_turn_id = tid;
    app->ws_turn_active = 1u;
    app->ws_tts_ended = 0u;
    app->ws_tts_chunks = 0u;
    app->ws_tts_bytes = 0u;
    app->ws_turn_start_ms = app_now_ms(app);
    app->state = VB_VOICE_APP_UPLOADING;
    if (out_turn_id != NULL) *out_turn_id = tid;
    return VB_OK;
}

int vb_voice_app_play_mail(vb_voice_app_t *app, uint16_t *out_turn_id)
{
    uint16_t tid = 0u;
    uint32_t now;
    int rc;

    if (app == NULL || !app->initialized) return VB_ERR_INVALID_ARG;
    if (app->ws_mode != VB_TRANSPORT_WS) return VB_ERR_NOT_SUPPORTED;
    now = app_now_ms(app);
    rc = ws_ensure_connected(app, now);
    if (rc != VB_OK) return rc;
    if (app->capturing || app->state == VB_VOICE_APP_CAPTURING) {
        app->capturing = 0u;
        (void)vb_pipe_cancel(&app->pipe);
    }
    ws_reset_playback(app);
    rc = vb_cloud_ws_play_mail(&app->ws, &tid);
    if (rc != VB_OK) {
        if (app->ws.conn != NULL) vb_cloud_ws_close(&app->ws);
        app->ws_hold_until = app_now_ms(app) + 500u;
        return rc;
    }
    app->ws_turn_id = tid;
    app->ws_turn_active = 1u;
    app->ws_tts_ended = 0u;
    app->ws_tts_chunks = 0u;
    app->ws_tts_bytes = 0u;
    app->ws_turn_start_ms = app_now_ms(app);
    app->state = VB_VOICE_APP_UPLOADING;
    if (out_turn_id != NULL) *out_turn_id = tid;
    return VB_OK;
}

vb_transport_mode_t vb_voice_app_transport_mode(const vb_voice_app_t *app)
{
    if (app == NULL) return VB_TRANSPORT_HTTP;
    return (vb_transport_mode_t)app->ws_mode;
}

void vb_voice_app_ws_info(const vb_voice_app_t *app, vb_voice_app_ws_info_t *info)
{
    if (info == NULL) return;
    memset(info, 0, sizeof(*info));
    if (app == NULL) return;
    info->mode = app->ws_mode;
    info->connected = (app->ws.conn != NULL &&
                       app->ws.state != VB_CLOUD_WS_DISCONNECTED) ? 1u : 0u;
    info->ws_state = (uint8_t)app->ws.state;
    info->active_turn_id = app->ws.active_turn_id;
    info->connects = app->stats.ws_connects;
    info->connect_failures = app->ws_connect_failures;
    info->bargeins = app->stats.ws_bargeins;
    info->dropped_stale_frames = app->ws.dropped_stale_frames;
    info->dropped_stale_events = app->ws.dropped_stale_events;
}
#endif /* VB_VOICE_WS_ENABLED */

int vb_voice_app_init(vb_voice_app_t *app, const vb_voice_app_cfg_t *cfg)
{
    vb_session_cfg_t scfg;
    vb_vad_cfg_t vad;
#if VB_VOICE_WS_ENABLED
    vb_cloud_ws_callbacks_t wcb;
#endif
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
#if VB_VOICE_WS_ENABLED
    if (cfg->ws_transport == NULL || cfg->ws_transport_ctx == NULL)
        return VB_ERR_INVALID_ARG;
#endif

    memset(app, 0, sizeof(*app));
    app->cfg = *cfg;
    app->audio_cfg = cfg->audio_cfg;
    app->cancel_every = cfg->cancel_every;
    vad = cfg->vad_cfg;
#if VB_VOICE_WS_ENABLED
    /* WS build: the local ADPCM buffer is 4 KiB. Streaming mode ignores the
     * VAD max_frames cap (vb_pipe emits 200 ms chunks), but the runtime
     * "vb mode http" fallback still uses the batch path in the same buffer:
     * clamp its utterance cap to what one 4 KiB buffer can hold so a long
     * segment becomes a bounded endpoint instead of VB_ERR_NO_MEM. */
    {
        uint32_t per_frame = (uint32_t)(cfg->audio_cfg.frame_samples / 2u);
        uint32_t limit = (VB_VOICE_ADPCM_MAX - 128u) / per_frame;

        if (limit > VB_VAD_MAX_FRAMES) limit = VB_VAD_MAX_FRAMES;
        if (limit < vad.start_frames) limit = vad.start_frames;
        if (vad.max_frames > limit) vad.max_frames = (uint16_t)limit;
    }
#endif
    rc = vb_pipe_init(&app->pipe, &vad, app->adpcm, sizeof(app->adpcm));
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

#if VB_VOICE_WS_ENABLED
    memset(&wcb, 0, sizeof(wcb));
    wcb.on_play_flush = ws_on_play_flush;
    wcb.on_asr = ws_on_asr;
    wcb.on_llm = ws_on_llm;
    wcb.on_tts_start = ws_on_tts_start;
    wcb.on_tts_chunk = ws_on_tts_chunk;
    wcb.on_tts_end = ws_on_tts_end;
    wcb.on_turn_aborted = ws_on_turn_aborted;
    wcb.on_error = ws_on_error;
    wcb.on_mail_sent = ws_on_mail_sent;
    wcb.on_mail_notify = ws_on_mail_notify;
    wcb.on_mail_empty = ws_on_mail_empty;
    rc = vb_cloud_ws_init(&app->ws, cfg->ws_transport, cfg->ws_transport_ctx,
                          cfg->gateway_url, cfg->device_id, cfg->session_id,
                          cfg->token, cfg->audio_cfg.sample_rate,
                          cfg->ws_timeout_ms != 0u ? cfg->ws_timeout_ms
                                                   : VB_VOICE_WS_TIMEOUT_MS_DEFAULT,
                          &wcb, app);
    if (rc != VB_OK) return rc;
    /* Compile-time default transport: WS for the streaming build. */
    app->ws_mode = (uint8_t)VB_VOICE_TRANSPORT;
    if (app->ws_mode == VB_TRANSPORT_WS) {
        rc = vb_pipe_set_stream(&app->pipe, ws_chunk_cb, app, 0u);
        if (rc != VB_OK) return rc;
    }
#endif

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
#if VB_VOICE_WS_ENABLED
    if (app->ws_mode == VB_TRANSPORT_HTTP) {
        rc = vb_session_start(&app->session);
        if (rc != VB_OK) return rc;
        app->session_started = true;
    }
#else
    rc = vb_session_start(&app->session);
    if (rc != VB_OK) return rc;
#endif
    rc = app->cfg.audio->start(app->cfg.audio_ctx);
    if (rc != VB_OK) {
#if VB_VOICE_WS_ENABLED
        if (app->session_started) {
            (void)vb_session_stop(&app->session);
            app->session_started = false;
        }
#else
        vb_session_stop(&app->session);
#endif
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
    /* Publish upload metadata before vb_session_submit_audio() wakes the cloud
     * worker so voice_source_read() never observes 0 or the previous round. */
    app->upload_round = round;
    app->upload_samples = res.sample_count;
    app->upload_bytes = res.payload_bytes;
    app->state = VB_VOICE_APP_UPLOADING;
    rc = vb_session_submit_audio(&app->session, &meta, &source);
    if (rc != VB_OK) {
        app->upload_bytes = 0u;
        app->stats.errors++;
        if (app->cfg.on_error != NULL)
            app->cfg.on_error(app->cfg.cb_ctx, round, rc);
        app->state = VB_VOICE_APP_READY;
        return VB_OK;
    }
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

#if VB_VOICE_WS_ENABLED
    /* Apply a queued runtime transport switch at the safe READY boundary. */
    if (app->ws_pending_mode_valid && app->state == VB_VOICE_APP_READY &&
        !app->ws_turn_active && !app->capturing &&
        !(app->cfg.cloud_busy != NULL && app->cfg.cloud_busy(app->cfg.cloud_busy_ctx))) {
        uint8_t m = app->ws_pending_mode;

        app->ws_pending_mode_valid = 0u;
        if (m != app->ws_mode) {
            int mrc = voice_apply_mode(app, (vb_transport_mode_t)m);

            if (mrc != VB_OK) {
                app->stats.errors++;
                if (app->cfg.on_error != NULL)
                    app->cfg.on_error(app->cfg.cb_ctx, app->upload_round, mrc);
            }
        }
    }
    if (app->ws_mode == VB_TRANSPORT_WS)
        return ws_poll(app, trigger, trigger_ctx);
#endif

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
            !app_mode_switch_pending(app) &&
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
#if VB_VOICE_WS_ENABLED
    if (app->ws_mode == VB_TRANSPORT_WS) {
        if (app->ws.conn != NULL) vb_cloud_ws_close(&app->ws);
        app->ws_turn_active = 0u;
    }
#endif
    if (app->state == VB_VOICE_APP_UPLOADING) {
        (void)vb_session_cancel_audio(&app->session);
    }
    if (app->started) {
        app->cfg.audio->stop(app->cfg.audio_ctx);
        vb_session_stop(&app->session);
        app->started = false;
#if VB_VOICE_WS_ENABLED
        app->session_started = false;
#endif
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
