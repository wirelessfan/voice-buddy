/* vb_pipe.h — bounded PCM16 → energy VAD/endpoint → IMA ADPCM pipeline. */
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
    int16_t onset[VB_PIPE_ONSET_FRAMES_MAX][VB_PIPE_FRAME_SAMPLES_MAX];
    int16_t tail[VB_PIPE_TAIL_FRAMES_MAX][VB_PIPE_FRAME_SAMPLES_MAX];
} vb_pipe_t;

/* output storage is caller-owned and must remain valid through upload completion. */
int vb_pipe_init(vb_pipe_t *pipe, const vb_vad_cfg_t *cfg,
                 uint8_t *output, uint32_t output_cap);
int vb_pipe_start(vb_pipe_t *pipe);
/* One 10 ms PCM16 mono frame; returns VB_OK until complete or a bounded failure. */
int vb_pipe_process(vb_pipe_t *pipe, const int16_t *pcm, uint16_t samples);
int vb_pipe_result(const vb_pipe_t *pipe, vb_pipe_result_t *result);
int vb_pipe_cancel(vb_pipe_t *pipe);

#ifdef __cplusplus
}
#endif
#endif
