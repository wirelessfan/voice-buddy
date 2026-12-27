/* vb_vad.h — frame-based 10 ms energy VAD/endpoint detector. */
#ifndef VB_VAD_H
#define VB_VAD_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_VAD_MAX_FRAMES 800u /* 8 s at 10 ms/frame */

typedef struct vb_vad_cfg {
    uint32_t sample_rate;       /* 8000 or 16000 Hz, mono PCM16 */
    uint16_t rms_threshold;     /* Initial engineering default; tune on samples. */
    uint8_t start_frames;       /* Consecutive voiced frames to confirm speech. */
    uint8_t end_silence_frames; /* Tail silence window; pipe discards it. */
    uint16_t max_frames;        /* Hard utterance cap, at most VB_VAD_MAX_FRAMES (8 s). */
} vb_vad_cfg_t;

typedef struct vb_vad_event {
    uint8_t voiced;
    uint8_t speech_started;
    uint8_t endpoint;
    uint8_t max_duration;
} vb_vad_event_t;

typedef struct vb_vad {
    vb_vad_cfg_t cfg;
    uint16_t voiced_run;
    uint16_t silence_run;
    uint16_t active_frames;
    uint8_t active;
} vb_vad_t;

/* Caller owns the instance. Inputs must be exactly one 10 ms PCM16 mono frame. */
int vb_vad_init(vb_vad_t *vad, const vb_vad_cfg_t *cfg);
int vb_vad_reset(vb_vad_t *vad);
int vb_vad_process(vb_vad_t *vad, const int16_t *pcm, uint16_t samples,
                   vb_vad_event_t *event);

#ifdef __cplusplus
}
#endif
#endif
