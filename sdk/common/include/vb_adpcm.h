/* vb_adpcm.h — stateful continuous IMA/DVI ADPCM, one channel, 4-bit codes. */
#ifndef VB_ADPCM_H
#define VB_ADPCM_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vb_adpcm_state {
    int32_t predictor;
    int16_t index;
    uint8_t pending_code;
    uint8_t has_pending;
} vb_adpcm_state_t;

/*
 * Caller owns state and output. Initialize once per utterance; preserve the
 * state across PCM frames. Code nibbles are packed high first. Capacity failure
 * writes no samples and returns VB_ERR_NO_MEM; out_bytes is zero on failure.
 */
void vb_adpcm_reset(vb_adpcm_state_t *state);
int vb_adpcm_encode(vb_adpcm_state_t *state, const int16_t *pcm,
                    uint32_t sample_count, uint8_t *out, uint32_t out_cap,
                    uint32_t *out_bytes);
/* Finish an utterance. If one code is pending, low nibble is padded with 0. */
int vb_adpcm_finish(vb_adpcm_state_t *state, uint8_t *out,
                    uint32_t out_cap, uint32_t *out_bytes);
/* Decode exactly sample_count codes; trailing low-nibble padding is ignored. */
int vb_adpcm_decode(vb_adpcm_state_t *state, const uint8_t *data,
                    uint32_t data_bytes, uint32_t sample_count,
                    int16_t *pcm, uint32_t pcm_cap);

#ifdef __cplusplus
}
#endif
#endif
