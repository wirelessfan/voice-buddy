/* vb_pipe.h — bounded PCM16 -> energy VAD/endpoint -> IMA ADPCM pipeline.
 * Supports both P0 batch mode (caller owns full buffer, 8 s cap) and optional
 * streaming chunk mode (vb_pipe_set_stream: 200 ms chunks, 2-4 KB buffer,
 * unbounded speech duration). */
#ifndef VB_PIPE_H
#define VB_PIPE_H

#include "vb_adpcm.h"
#include "vb_vad.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_PIPE_ONSET_FRAMES_MAX 5u
#define VB_PIPE_TAIL_FRAMES_MAX 30u
#define VB_PIPE_FRAME_SAMPLES_MAX 160u

#define VB_PIPE_STREAM_DEFAULT_FRAMES 20u /* 20 * 10 ms = 200 ms per chunk */
#define VB_PIPE_CHUNK_FLAG_FIRST 0x01u
#define VB_PIPE_CHUNK_FLAG_LAST  0x02u

typedef enum vb_pipe_state {
    VB_PIPE_IDLE = 0,
    VB_PIPE_CAPTURING,
    VB_PIPE_COMPLETE,
    VB_PIPE_FAILED
} vb_pipe_state_t;

typedef struct vb_pipe_result {
    const uint8_t *data; /* Borrowed from caller-provided output until next start. */
    uint32_t payload_bytes;
    uint32_t sample_count;
    uint32_t duration_ms;
    uint32_t sample_rate;
} vb_pipe_result_t;

/* Streaming chunk callback: invoked whenever chunk_frames (e.g. 20 = 200 ms)
 * of ADPCM bytes are ready, and once more with VB_PIPE_CHUNK_FLAG_LAST at
 * utterance endpoint. Return VB_OK to continue or a negative vb_status to abort. */
typedef int (*vb_pipe_chunk_cb)(void *ctx, const uint8_t *data, uint16_t len,
                                uint16_t samples, uint8_t flags);

typedef struct vb_pipe {
    vb_vad_t vad;
    vb_adpcm_state_t adpcm;
    uint8_t *output;
    uint32_t output_cap;
    uint32_t output_len;
    uint32_t sample_count;
    uint32_t sample_rate;
    uint16_t frame_samples;
    uint8_t onset_count;
    uint8_t onset_write;
    uint8_t tail_count;
    uint8_t tail_write;
    uint8_t started;
    vb_pipe_state_t state;
    /* Optional streaming chunk mode (NULL = original P0 batch mode). */
    vb_pipe_chunk_cb stream_cb;
    void *stream_ctx;
    uint16_t chunk_frames;
    uint16_t chunk_frame_count;
    uint16_t chunk_samples;
    uint8_t chunk_emitted;
    int16_t onset[VB_PIPE_ONSET_FRAMES_MAX][VB_PIPE_FRAME_SAMPLES_MAX];
    int16_t tail[VB_PIPE_TAIL_FRAMES_MAX][VB_PIPE_FRAME_SAMPLES_MAX];
} vb_pipe_t;

/* output storage is caller-owned and must remain valid through upload completion. */
int vb_pipe_init(vb_pipe_t *pipe, const vb_vad_cfg_t *cfg,
                 uint8_t *output, uint32_t output_cap);
/* Enable or disable streaming chunk mode. Pass cb = NULL to revert to P0 batch
 * mode. chunk_frames = 0 selects VB_PIPE_STREAM_DEFAULT_FRAMES (20 = 200 ms). */
int vb_pipe_set_stream(vb_pipe_t *pipe, vb_pipe_chunk_cb cb, void *ctx,
                       uint16_t chunk_frames);
int vb_pipe_start(vb_pipe_t *pipe);
/* One 10 ms PCM16 mono frame; returns VB_OK until complete or a bounded failure. */
int vb_pipe_process(vb_pipe_t *pipe, const int16_t *pcm, uint16_t samples);
int vb_pipe_result(const vb_pipe_t *pipe, vb_pipe_result_t *result);
int vb_pipe_cancel(vb_pipe_t *pipe);

#ifdef __cplusplus
}
#endif
#endif
