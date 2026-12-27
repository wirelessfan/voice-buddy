/* vb_vad.c — overflow-safe RMS threshold and bounded endpoint counters. */
#include "vb_vad.h"

#include <string.h>

int vb_vad_init(vb_vad_t *vad, const vb_vad_cfg_t *cfg)
{
    if (vad == NULL || cfg == NULL ||
        (cfg->sample_rate != 8000u && cfg->sample_rate != 16000u) ||
        cfg->rms_threshold == 0u || cfg->start_frames == 0u ||
        cfg->start_frames > 5u || cfg->end_silence_frames == 0u ||
        cfg->end_silence_frames > 30u || cfg->max_frames == 0u ||
        cfg->max_frames < cfg->start_frames ||
        cfg->max_frames > cfg->sample_rate / 100u * 8u) return VB_ERR_INVALID_ARG;
    memset(vad, 0, sizeof(*vad));
    vad->cfg = *cfg;
    return VB_OK;
}

int vb_vad_reset(vb_vad_t *vad)
{
    if (vad == NULL || vad->cfg.sample_rate == 0u) return VB_ERR_INVALID_ARG;
    vad->voiced_run = 0u;
    vad->silence_run = 0u;
    vad->active_frames = 0u;
    vad->active = 0u;
    return VB_OK;
}

int vb_vad_process(vb_vad_t *vad, const int16_t *pcm, uint16_t samples,
                   vb_vad_event_t *event)
{
    uint16_t expected;
    uint16_t i;
    uint64_t energy = 0u;
    uint64_t threshold;
    int voiced;

    if (vad == NULL || pcm == NULL || event == NULL) return VB_ERR_INVALID_ARG;
    expected = (uint16_t)(vad->cfg.sample_rate / 100u);
    if (samples != expected) return VB_ERR_INVALID_ARG;
    memset(event, 0, sizeof(*event));
    for (i = 0u; i < samples; i++) {
        int32_t sample = pcm[i];
        energy += (uint64_t)(sample * sample);
    }
    threshold = (uint64_t)vad->cfg.rms_threshold * vad->cfg.rms_threshold * samples;
    voiced = energy >= threshold;
    event->voiced = (uint8_t)voiced;

    if (vad->active == 0u) {
        vad->voiced_run = voiced ? (uint16_t)(vad->voiced_run + 1u) : 0u;
        if (vad->voiced_run >= vad->cfg.start_frames) {
            vad->active = 1u;
            vad->active_frames = vad->voiced_run;
            vad->silence_run = 0u;
            event->speech_started = 1u;
            if (vad->active_frames >= vad->cfg.max_frames) {
                event->max_duration = 1u;
                event->endpoint = 1u;
                vad->active = 0u;
            }
        }
        return VB_OK;
    }

    if (vad->active_frames < UINT16_MAX) vad->active_frames++;
    if (voiced) vad->silence_run = 0u;
    else if (vad->silence_run < UINT16_MAX) vad->silence_run++;

    if (vad->active_frames >= vad->cfg.max_frames) {
        event->max_duration = 1u;
        event->endpoint = 1u;
        vad->active = 0u;
    } else if (vad->silence_run >= vad->cfg.end_silence_frames) {
        event->endpoint = 1u;
        vad->active = 0u;
    }
    return VB_OK;
}
