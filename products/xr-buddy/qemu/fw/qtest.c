/*
 * qtest.c — xr-buddy QEMU bring-up self-test runner and tone analysis.
 *
 * The analysis is a hysteresis zero-crossing counter: it needs no float
 * math and no window over the whole capture, and it is exact enough to tell
 * a 1 kHz sine from silence or from the DMA ring dropping blocks.
 */
#include <stdio.h>
#include <string.h>

#include "qtest.h"

void vb_qtest_tone_reset(struct vb_qtest_tone_stat *st)
{
    memset(st, 0, sizeof(*st));
}

void vb_qtest_tone_feed(struct vb_qtest_tone_stat *st, const int16_t *frames,
                        unsigned int count)
{
    /* the band keeps noise around zero from counting as edges */
    const int16_t band = VB_QTEST_PEAK_MIN / 4;
    unsigned int i;
    unsigned int mag;

    for (i = 0; i < count; i++) {
        mag = (unsigned int)(frames[i] < 0 ? -frames[i] : frames[i]);
        if (mag > st->peak) {
            st->peak = mag;
        }
        if (frames[i] >= band && st->sign != 1) {
            st->sign = 1;
            st->crossings++;
        } else if (frames[i] <= -band && st->sign != -1) {
            st->sign = -1;
            st->crossings++;
        }
    }
    st->samples += count;
}

unsigned int vb_qtest_tone_hz(const struct vb_qtest_tone_stat *st)
{
    uint64_t periods_x_samples;

    if (st->samples == 0) {
        return 0;
    }
    /* hz = crossings / 2 / (samples / rate), rounded to nearest */
    periods_x_samples = (uint64_t)st->crossings * VB_QTEST_SAMPLE_RATE;
    return (unsigned int)((periods_x_samples + st->samples) /
                          ((uint64_t)st->samples * 2));
}

static int vb_qtest_tone_matches(unsigned int hz, unsigned int want)
{
    unsigned int tol = want * VB_QTEST_TONE_TOL_PCT / 100u;

    return hz >= want - tol && hz <= want + tol;
}

static int vb_qtest_check_playback(void)
{
    printf("[qtest] playback: %u Hz tone, %u ms, %u Hz %u ch\n",
           VB_QTEST_TONE_HZ, VB_QTEST_TONE_MS, VB_QTEST_SAMPLE_RATE,
           VB_QTEST_CHANNELS);
    if (vb_qtest_play_tone() != 0) {
        printf("[qtest] playback FAILED\n");
        return VB_QTEST_PLAY_FAIL;
    }
    printf("[qtest] playback ok\n");
    return 0;
}

static int vb_qtest_check_capture(void)
{
    struct vb_qtest_tone_stat st;
    unsigned int hz;
    unsigned int tol = VB_QTEST_MIC_TONE_HZ * VB_QTEST_TONE_TOL_PCT / 100u;

    vb_qtest_tone_reset(&st);
    printf("[qtest] capture: %u ms, %u Hz %u ch, expect a %u Hz tone\n",
           VB_QTEST_TONE_MS, VB_QTEST_SAMPLE_RATE, VB_QTEST_CHANNELS,
           VB_QTEST_MIC_TONE_HZ);
    if (vb_qtest_capture_tone(&st) != 0) {
        printf("[qtest] capture FAILED\n");
        return VB_QTEST_RECORD_FAIL;
    }
    hz = vb_qtest_tone_hz(&st);
    printf("[qtest] capture: %u samples, tone %u Hz (want %u..%u), peak %u (min %u)\n",
           st.samples, hz, VB_QTEST_MIC_TONE_HZ - tol,
           VB_QTEST_MIC_TONE_HZ + tol, st.peak, VB_QTEST_PEAK_MIN);
    if (!vb_qtest_tone_matches(hz, VB_QTEST_MIC_TONE_HZ) ||
        st.peak < VB_QTEST_PEAK_MIN) {
        printf("[qtest] capture FAILED: not the expected tone\n");
        return VB_QTEST_RECORD_FAIL;
    }
    printf("[qtest] capture ok\n");
    return 0;
}

int vb_qtest_run(void)
{
    unsigned int result = 0;

    result |= vb_qtest_check_playback();
    result |= vb_qtest_check_capture();
    result |= (unsigned int)vb_qtest_periph_run();
    result |= (unsigned int)vb_qtest_periph2_run();
    if (vb_qtest_osal_run() != 0) {
        result |= VB_QTEST_OSAL_FAIL;
    }
    if (vb_qtest_audio_port_run() != 0) {
        result |= VB_QTEST_AUDIO_PORT_FAIL;
    }
    if (vb_qtest_net_run() != 0) {
        result |= VB_QTEST_NET_FAIL;
    }

    printf("[qtest] %s (result 0x%x)\n", result ? "FAILED" : "passed", result);
    return (int)result;
}
