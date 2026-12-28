/* vb_pipe.c — fixed-storage capture, onset retention, tail trim and encoding.
 * Supports both P0 batch mode and optional streaming chunk emission. */
#include "vb_pipe.h"

#include <string.h>

static int pipe_fail(vb_pipe_t *pipe, int error)
{
    pipe->state = VB_PIPE_FAILED;
    pipe->output_len = 0u;
    pipe->sample_count = 0u;
    pipe->chunk_frame_count = 0u;
    pipe->chunk_samples = 0u;
    vb_adpcm_reset(&pipe->adpcm);
    return error;
}

static int flush_stream_chunk(vb_pipe_t *pipe, uint8_t extra_flags)
{
    uint8_t flags = extra_flags;
    int rc;

    if (pipe->stream_cb == NULL) return VB_OK;
    if (pipe->chunk_emitted == 0u) flags |= VB_PIPE_CHUNK_FLAG_FIRST;
    rc = pipe->stream_cb(pipe->stream_ctx, pipe->output, (uint16_t)pipe->output_len,
                         pipe->chunk_samples, flags);
    if (rc != VB_OK) return pipe_fail(pipe, rc);
    pipe->chunk_emitted = 1u;
    pipe->output_len = 0u;
    pipe->chunk_frame_count = 0u;
    pipe->chunk_samples = 0u;
    return VB_OK;
}

static int encode_frame(vb_pipe_t *pipe, const int16_t *pcm)
{
    uint8_t encoded[VB_PIPE_FRAME_SAMPLES_MAX / 2u + 1u];
    uint32_t bytes = 0u;
    int rc;

    rc = vb_adpcm_encode(&pipe->adpcm, pcm, pipe->frame_samples,
                         encoded, sizeof(encoded), &bytes);
    if (rc != VB_OK) return pipe_fail(pipe, rc);
    if (pipe->stream_cb != NULL && bytes > pipe->output_cap - pipe->output_len &&
        pipe->output_len > 0u) {
        rc = flush_stream_chunk(pipe, 0u);
        if (rc != VB_OK) return rc;
    }
    if (bytes > pipe->output_cap - pipe->output_len)
        return pipe_fail(pipe, VB_ERR_NO_MEM);
    memcpy(pipe->output + pipe->output_len, encoded, bytes);
    pipe->output_len += bytes;
    pipe->sample_count += pipe->frame_samples;
    if (pipe->stream_cb != NULL) {
        pipe->chunk_frame_count++;
        pipe->chunk_samples = (uint16_t)(pipe->chunk_samples + pipe->frame_samples);
        if (pipe->chunk_frame_count >= pipe->chunk_frames) {
            rc = flush_stream_chunk(pipe, 0u);
            if (rc != VB_OK) return rc;
        }
    }
    return VB_OK;
}

static int finish_pipe(vb_pipe_t *pipe)
{
    uint8_t last;
    uint32_t bytes = 0u;
    int rc = vb_adpcm_finish(&pipe->adpcm, &last, 1u, &bytes);

    if (rc != VB_OK) return pipe_fail(pipe, rc);
    if (pipe->stream_cb != NULL && bytes > pipe->output_cap - pipe->output_len &&
        pipe->output_len > 0u) {
        rc = flush_stream_chunk(pipe, 0u);
        if (rc != VB_OK) return rc;
    }
    if (bytes > pipe->output_cap - pipe->output_len)
        return pipe_fail(pipe, VB_ERR_NO_MEM);
    if (bytes != 0u) pipe->output[pipe->output_len++] = last;
    if (pipe->stream_cb != NULL) {
        rc = flush_stream_chunk(pipe, VB_PIPE_CHUNK_FLAG_LAST);
        if (rc != VB_OK) return rc;
    }
    pipe->state = VB_PIPE_COMPLETE;
    return VB_OK;
}

int vb_pipe_init(vb_pipe_t *pipe, const vb_vad_cfg_t *cfg,
                 uint8_t *output, uint32_t output_cap)
{
    int rc;

    if (pipe == NULL || cfg == NULL || output == NULL || output_cap == 0u)
        return VB_ERR_INVALID_ARG;
    memset(pipe, 0, sizeof(*pipe));
    rc = vb_vad_init(&pipe->vad, cfg);
    if (rc != VB_OK) return rc;
    pipe->output = output;
    pipe->output_cap = output_cap;
    pipe->sample_rate = cfg->sample_rate;
    pipe->frame_samples = (uint16_t)(cfg->sample_rate / 100u);
    pipe->state = VB_PIPE_IDLE;
    return VB_OK;
}

int vb_pipe_set_stream(vb_pipe_t *pipe, vb_pipe_chunk_cb cb, void *ctx,
                       uint16_t chunk_frames)
{
    uint16_t frames;

    if (pipe == NULL || pipe->output == NULL) return VB_ERR_INVALID_ARG;
    if (pipe->state == VB_PIPE_CAPTURING) return VB_ERR_STATE;
    if (cb == NULL) {
        pipe->stream_cb = NULL;
        pipe->stream_ctx = NULL;
        pipe->chunk_frames = 0u;
        return VB_OK;
    }
    frames = (chunk_frames == 0u) ? VB_PIPE_STREAM_DEFAULT_FRAMES : chunk_frames;
    /* Ensure caller buffer can hold at least one 10 ms frame of ADPCM. */
    if (pipe->output_cap < (uint32_t)(pipe->frame_samples / 2u + 1u))
        return VB_ERR_NO_MEM;
    pipe->stream_cb = cb;
    pipe->stream_ctx = ctx;
    pipe->chunk_frames = frames;
    return VB_OK;
}

int vb_pipe_start(vb_pipe_t *pipe)
{
    int rc;

    if (pipe == NULL || pipe->output == NULL) return VB_ERR_INVALID_ARG;
    rc = vb_vad_reset(&pipe->vad);
    if (rc != VB_OK) return rc;
    vb_adpcm_reset(&pipe->adpcm);
    pipe->output_len = 0u;
    pipe->sample_count = 0u;
    pipe->onset_count = 0u;
    pipe->onset_write = 0u;
    pipe->tail_count = 0u;
    pipe->tail_write = 0u;
    pipe->started = 0u;
    pipe->chunk_frame_count = 0u;
    pipe->chunk_samples = 0u;
    pipe->chunk_emitted = 0u;
    pipe->state = VB_PIPE_CAPTURING;
    return VB_OK;
}

int vb_pipe_process(vb_pipe_t *pipe, const int16_t *pcm, uint16_t samples)
{
    vb_vad_event_t event;
    uint8_t i;
    int was_started;
    int rc;

    if (pipe == NULL || pcm == NULL) return VB_ERR_INVALID_ARG;
    if (pipe->state != VB_PIPE_CAPTURING) return VB_ERR_STATE;
    if (samples != pipe->frame_samples) return VB_ERR_INVALID_ARG;
    was_started = pipe->started != 0u;
    if (!was_started) {
        memcpy(pipe->onset[pipe->onset_write], pcm,
               (size_t)samples * sizeof(pcm[0]));
        pipe->onset_write = (uint8_t)((pipe->onset_write + 1u) % VB_PIPE_ONSET_FRAMES_MAX);
        if (pipe->onset_count < VB_PIPE_ONSET_FRAMES_MAX) pipe->onset_count++;
    }

    /* In streaming mode, remove the P0 8-second batch cap by keeping
     * vad.active_frames below max_frames while preserving silence_run. */
    if (pipe->stream_cb != NULL && pipe->vad.active != 0u &&
        pipe->vad.active_frames + 1u >= pipe->vad.cfg.max_frames) {
        pipe->vad.active_frames = pipe->vad.cfg.start_frames;
    }

    rc = vb_vad_process(&pipe->vad, pcm, samples, &event);
    if (rc != VB_OK) return rc;
    if (!was_started && event.speech_started) {
        uint8_t start = (uint8_t)((pipe->onset_write + VB_PIPE_ONSET_FRAMES_MAX -
                                   pipe->vad.cfg.start_frames) % VB_PIPE_ONSET_FRAMES_MAX);
        pipe->started = 1u;
        for (i = 0u; i < pipe->vad.cfg.start_frames; i++) {
            rc = encode_frame(pipe, pipe->onset[start]);
            if (rc != VB_OK) return rc;
            start = (uint8_t)((start + 1u) % VB_PIPE_ONSET_FRAMES_MAX);
        }
        return event.endpoint ? finish_pipe(pipe) : VB_OK;
    }
    if (!was_started) return VB_OK;

    if (event.voiced) {
        uint8_t tail_start = (uint8_t)((pipe->tail_write + VB_PIPE_TAIL_FRAMES_MAX -
                                        pipe->tail_count) % VB_PIPE_TAIL_FRAMES_MAX);
        for (i = 0u; i < pipe->tail_count; i++) {
            rc = encode_frame(pipe, pipe->tail[tail_start]);
            if (rc != VB_OK) return rc;
            tail_start = (uint8_t)((tail_start + 1u) % VB_PIPE_TAIL_FRAMES_MAX);
        }
        pipe->tail_count = 0u;
        rc = encode_frame(pipe, pcm);
        if (rc != VB_OK) return rc;
    } else {
        if (pipe->tail_count >= VB_PIPE_TAIL_FRAMES_MAX)
            return pipe_fail(pipe, VB_ERR_NO_MEM);
        memcpy(pipe->tail[pipe->tail_write], pcm,
               (size_t)samples * sizeof(pcm[0]));
        pipe->tail_write = (uint8_t)((pipe->tail_write + 1u) % VB_PIPE_TAIL_FRAMES_MAX);
        pipe->tail_count++;
    }

    if (event.endpoint) return finish_pipe(pipe);
    return VB_OK;
}

int vb_pipe_result(const vb_pipe_t *pipe, vb_pipe_result_t *result)
{
    if (pipe == NULL || result == NULL) return VB_ERR_INVALID_ARG;
    if (pipe->state != VB_PIPE_COMPLETE) return VB_ERR_STATE;
    result->data = pipe->output;
    result->payload_bytes = pipe->output_len;
    result->sample_count = pipe->sample_count;
    result->duration_ms = (pipe->sample_count * 1000u + pipe->sample_rate - 1u) /
                          pipe->sample_rate;
    result->sample_rate = pipe->sample_rate;
    return VB_OK;
}

int vb_pipe_cancel(vb_pipe_t *pipe)
{
    if (pipe == NULL) return VB_ERR_INVALID_ARG;
    pipe->state = VB_PIPE_IDLE;
    pipe->output_len = 0u;
    pipe->sample_count = 0u;
    pipe->tail_count = 0u;
    pipe->started = 0u;
    pipe->chunk_frame_count = 0u;
    pipe->chunk_samples = 0u;
    pipe->chunk_emitted = 0u;
    vb_adpcm_reset(&pipe->adpcm);
    return VB_OK;
}
