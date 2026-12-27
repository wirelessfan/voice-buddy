/* vb_adpcm.c — integer IMA/DVI ADPCM codec, no file/block headers. */
#include "vb_adpcm.h"

static const int16_t step_table[89] = {
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,
    50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,
    230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,
    963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,
    3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,
    9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,
    24623,27086,29794,32767
};
static const int8_t index_table[16] = {
    -1,-1,-1,-1,2,4,6,8,-1,-1,-1,-1,2,4,6,8
};

void vb_adpcm_reset(vb_adpcm_state_t *state)
{
    if (state == NULL) return;
    state->predictor = 0;
    state->index = 0;
    state->pending_code = 0u;
    state->has_pending = 0u;
}

static uint8_t encode_code(vb_adpcm_state_t *state, int16_t sample)
{
    int32_t step = step_table[state->index];
    int32_t diff = (int32_t)sample - state->predictor;
    int32_t magnitude = diff < 0 ? -diff : diff;
    int32_t delta = step >> 3;
    uint8_t code = 0u;

    if (diff < 0) code = 8u;
    if (magnitude >= step) { code |= 4u; magnitude -= step; delta += step; }
    if (magnitude >= (step >> 1)) { code |= 2u; magnitude -= step >> 1; delta += step >> 1; }
    if (magnitude >= (step >> 2)) { code |= 1u; delta += step >> 2; }
    state->predictor += (code & 8u) != 0u ? -delta : delta;
    if (state->predictor > 32767) state->predictor = 32767;
    if (state->predictor < -32768) state->predictor = -32768;
    state->index += index_table[code];
    if (state->index < 0) state->index = 0;
    if (state->index > 88) state->index = 88;
    return code;
}

int vb_adpcm_encode(vb_adpcm_state_t *state, const int16_t *pcm,
                    uint32_t sample_count, uint8_t *out, uint32_t out_cap,
                    uint32_t *out_bytes)
{
    uint32_t need;
    uint32_t bytes = 0u;
    uint32_t i;

    if (state == NULL || (sample_count != 0u && pcm == NULL) ||
        (out_cap != 0u && out == NULL) || out_bytes == NULL) return VB_ERR_INVALID_ARG;
    *out_bytes = 0u;
    need = (sample_count + (state->has_pending ? 1u : 0u)) / 2u;
    if (need > out_cap) return VB_ERR_NO_MEM;
    for (i = 0u; i < sample_count; i++) {
        uint8_t code = encode_code(state, pcm[i]);
        if (state->has_pending == 0u) {
            state->pending_code = (uint8_t)(code << 4);
            state->has_pending = 1u;
        } else {
            out[bytes++] = (uint8_t)(state->pending_code | code);
            state->has_pending = 0u;
        }
    }
    *out_bytes = bytes;
    return VB_OK;
}

int vb_adpcm_finish(vb_adpcm_state_t *state, uint8_t *out,
                    uint32_t out_cap, uint32_t *out_bytes)
{
    if (state == NULL || out_bytes == NULL) return VB_ERR_INVALID_ARG;
    *out_bytes = 0u;
    if (state->has_pending == 0u) return VB_OK;
    if (out == NULL || out_cap == 0u) return VB_ERR_NO_MEM;
    *out = state->pending_code; /* odd-sample low nibble padding is zero */
    state->has_pending = 0u;
    *out_bytes = 1u;
    return VB_OK;
}

int vb_adpcm_decode(vb_adpcm_state_t *state, const uint8_t *data,
                    uint32_t data_bytes, uint32_t sample_count,
                    int16_t *pcm, uint32_t pcm_cap)
{
    uint32_t required = (sample_count + 1u) / 2u;
    uint32_t i;

    if (state == NULL || (data_bytes != 0u && data == NULL) ||
        (sample_count != 0u && pcm == NULL)) return VB_ERR_INVALID_ARG;
    if (sample_count > pcm_cap || data_bytes != required) return VB_ERR_INVALID_ARG;
    if ((sample_count & 1u) != 0u && data_bytes != 0u && (data[data_bytes - 1u] & 0x0fu) != 0u)
        return VB_ERR_INVALID_ARG;
    for (i = 0u; i < sample_count; i++) {
        uint8_t byte = data[i / 2u];
        uint8_t code = (i & 1u) == 0u ? (uint8_t)(byte >> 4) : (uint8_t)(byte & 0x0fu);
        int32_t step = step_table[state->index];
        int32_t delta = step >> 3;
        if ((code & 1u) != 0u) delta += step >> 2;
        if ((code & 2u) != 0u) delta += step >> 1;
        if ((code & 4u) != 0u) delta += step;
        state->predictor += (code & 8u) != 0u ? -delta : delta;
        if (state->predictor > 32767) state->predictor = 32767;
        if (state->predictor < -32768) state->predictor = -32768;
        state->index += index_table[code];
        if (state->index < 0) state->index = 0;
        if (state->index > 88) state->index = 88;
        pcm[i] = (int16_t)state->predictor;
    }
    return VB_OK;
}
