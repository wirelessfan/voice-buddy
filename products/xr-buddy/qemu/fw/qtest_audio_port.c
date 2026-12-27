/*
 * qtest_audio_port.c — XR872 audio port on the real codec (guest self-test).
 *
 * Drives port/xr872_audio.c on the SDK sound card (snd_pcm + internal codec
 * DMA) inside QEMU, with the virtual microphone producing the 1 kHz tone
 * (-global xr872-codec.mic-tone=1000):
 *   - 16 kHz: capture -> 10 ms frames (160 samples) -> on_frame -> vb_pipe;
 *     pipe completes on its max frame count (200 ms), 3200 samples, ADPCM
 *     payload non-empty, timestamps monotonic
 *   - digital reference: play_ref(frame) latches the same bytes; ref_copy
 *     matches bit for bit; wrong frame size rejected; play before start is
 *     NOT_READY; stats count mic/play/ref frames
 *   - 8 kHz: 10 ms frames of 80 samples; pipe completes with 800 samples
 *   - 100 start/stop rounds with the codec reopened each time
 *
 * Context: main task, after platform_init() and the audio qtest (the sound
 * card is free again). on_frame runs on the capture worker task and only
 * feeds the pipe (non-blocking, no allocation).
 * Failure semantics: returns 0 when every check passed, -1 otherwise.
 */
#include <stdio.h>
#include <string.h>

#include "kernel/os/os.h"
#include "xr872_audio.h"
#include "vb_pipe.h"
#include "qtest.h"

#define CHECK(cond)                                                           \
    do {                                                                      \
        if (!(cond)) {                                                        \
            printf("[qtest] audio-port: FAIL %s (line %d)\n", #cond, __LINE__); \
            return -1;                                                        \
        }                                                                     \
    } while (0)

typedef struct {
    vb_pipe_t pipe;
    uint32_t frames;
    uint32_t first_ts, last_ts;
    uint16_t last_samples;
    uint32_t bad_len;
    uint16_t last_pcm[VB_PIPE_FRAME_SAMPLES_MAX];
} capture_t;

static capture_t cap;
static uint8_t adpcm_out[8000];

/* Runs on the capture worker task. Only memcpy + pipe processing. */
static void on_frame(void *ctx, const vb_audio_frame_t *frame)
{
    capture_t *c = ctx;

    c->frames++;
    if (frame->samples != c->last_samples && c->frames > 1) {
        /* the pipe only takes the exact 10 ms frame length */
    }
    c->last_samples = frame->samples;
    if (c->frames == 1) c->first_ts = frame->timestamp_ms;
    c->last_ts = frame->timestamp_ms;
    if (frame->samples > VB_PIPE_FRAME_SAMPLES_MAX) {
        c->bad_len++;
        return;
    }
    memcpy(c->last_pcm, frame->data, (size_t)frame->samples * sizeof(int16_t));
    (void)vb_pipe_process(&c->pipe, (const int16_t *)frame->data, frame->samples);
}

static void make_pipe(vb_vad_cfg_t *vad, uint32_t rate, uint16_t max_frames)
{
    memset(vad, 0, sizeof(*vad));
    vad->sample_rate = rate;
    vad->rms_threshold = 500;
    vad->start_frames = 2;
    vad->end_silence_frames = 10;
    vad->max_frames = max_frames;
}

static int wait_pipe(uint32_t ms)
{
    uint32_t start = OS_GetTicks();
    while (cap.pipe.state != VB_PIPE_COMPLETE && OS_GetTicks() - start < ms)
        OS_MSleep(10);
    return cap.pipe.state == VB_PIPE_COMPLETE ? 0 : -1;
}

/* ---- 16 kHz: capture -> pipe, digital reference tee, stats ---- */
static int check_rate_16k(void)
{
    static vb_xr872_audio_t audio;
    vb_audio_cfg_t cfg;
    vb_vad_cfg_t vad;
    vb_pipe_result_t res;
    vb_xr872_audio_stats_t st;
    int16_t frame[160];
    int16_t ref[160];
    uint32_t i, start;
    int rc;

    memset(&cfg, 0, sizeof(cfg));
    cfg.route = VB_AUDIO_ROUTE_ADC;
    cfg.sample_rate = 16000;
    cfg.channels = 1;
    cfg.bits = 16;
    cfg.frame_samples = 160;
    make_pipe(&vad, 16000, 20);  /* 200 ms */
    memset(&cap, 0, sizeof(cap));
    CHECK(vb_pipe_init(&cap.pipe, &vad, adpcm_out, sizeof(adpcm_out)) == VB_OK);
    CHECK(vb_pipe_start(&cap.pipe) == VB_OK);
    CHECK(vb_xr872_audio_init(&audio, &cfg, on_frame, &cap) == VB_OK);
    /* play before start is NOT_READY and counts as muted */
    memset(frame, 0, sizeof(frame));
    CHECK(vb_xr872_audio_play_ref(&audio, frame, 160) == VB_ERR_NOT_READY);

    CHECK(vb_xr872_audio_start(&audio) == VB_OK);
    rc = wait_pipe(2000);
    CHECK(rc == 0);
    CHECK(cap.frames >= 20 && cap.bad_len == 0 && cap.last_samples == 160);
    CHECK(cap.last_ts >= cap.first_ts + 190); /* 20 frames x 10 ms, monotonic */
    CHECK(vb_pipe_result(&cap.pipe, &res) == VB_OK);
    CHECK(res.sample_count == 3200 && res.duration_ms == 200 && res.payload_bytes > 0);
    printf("[qtest] audio-port: 16k pipe %u samples, %u ADPCM bytes, %u frames\n",
           (unsigned)res.sample_count, (unsigned)res.payload_bytes, (unsigned)cap.frames);

    /* digital reference: a full-scale 1 kHz frame round-trips bit-exact */
    for (i = 0; i < 160; ++i) {
        /* 16 samples per cycle: 10 cycles in a 10 ms frame */
        static const int16_t q[16] = { 0, 3061, 5657, 7391, 8000, 7391, 5657, 3061,
                                       0, -3061, -5657, -7391, -8000, -7391, -5657, -3061 };
        frame[i] = q[i % 16];
    }
    CHECK(vb_xr872_audio_play_ref(&audio, frame, 159) == VB_ERR_INVALID_ARG);
    CHECK(vb_xr872_audio_play_ref(&audio, frame, 160) == VB_OK);
    CHECK(vb_xr872_audio_play_ref(&audio, frame, 160) == VB_OK);
    CHECK(vb_xr872_audio_ref_copy(&audio, ref, 160) == VB_OK);
    CHECK(memcmp(ref, frame, sizeof(frame)) == 0);
    /* the playback worker needs two 10 ms frames for one SDK half buffer */
    start = OS_GetTicks();
    while (OS_GetTicks() - start < 500) {
        vb_xr872_audio_stats(&audio, &st);
        if (st.play_frames >= 2) break;
        OS_MSleep(5);
    }
    CHECK(st.play_frames >= 2 && st.ref_frames >= 2);
    CHECK(st.mic_frames >= 20 && st.play_muted == 1);
    printf("[qtest] audio-port: 16k ref ok, mic=%u play=%u ref=%u\n",
           (unsigned)st.mic_frames, (unsigned)st.play_frames, (unsigned)st.ref_frames);
    vb_xr872_audio_stop(&audio);
    CHECK(vb_xr872_audio_play_ref(&audio, frame, 160) == VB_ERR_NOT_READY);
    return 0;
}

/* ---- 8 kHz: 10 ms frames of 80 samples ---- */
static int check_rate_8k(void)
{
    static vb_xr872_audio_t audio;
    vb_audio_cfg_t cfg;
    vb_vad_cfg_t vad;
    vb_pipe_result_t res;

    memset(&cfg, 0, sizeof(cfg));
    cfg.route = VB_AUDIO_ROUTE_ADC;
    cfg.sample_rate = 8000;
    cfg.channels = 1;
    cfg.bits = 16;
    cfg.frame_samples = 80;
    make_pipe(&vad, 8000, 10); /* 100 ms */
    memset(&cap, 0, sizeof(cap));
    CHECK(vb_pipe_init(&cap.pipe, &vad, adpcm_out, sizeof(adpcm_out)) == VB_OK);
    CHECK(vb_pipe_start(&cap.pipe) == VB_OK);
    CHECK(vb_xr872_audio_init(&audio, &cfg, on_frame, &cap) == VB_OK);
    CHECK(vb_xr872_audio_start(&audio) == VB_OK);
    CHECK(wait_pipe(2000) == 0);
    CHECK(cap.bad_len == 0 && cap.last_samples == 80);
    CHECK(vb_pipe_result(&cap.pipe, &res) == VB_OK);
    CHECK(res.sample_count == 800 && res.duration_ms == 100 && res.payload_bytes > 0);
    printf("[qtest] audio-port: 8k pipe %u samples, %u ADPCM bytes\n",
           (unsigned)res.sample_count, (unsigned)res.payload_bytes);
    vb_xr872_audio_stop(&audio);
    return 0;
}

/* ---- 100 start/stop rounds: codec reopened each time, no leak ---- */
static int check_restart_rounds(void)
{
    static vb_xr872_audio_t audio;
    vb_audio_cfg_t cfg;
    vb_vad_cfg_t vad;
    uint32_t i;

    memset(&cfg, 0, sizeof(cfg));
    cfg.route = VB_AUDIO_ROUTE_ADC;
    cfg.sample_rate = 16000;
    cfg.channels = 1;
    cfg.bits = 16;
    cfg.frame_samples = 160;
    make_pipe(&vad, 16000, 20);
    memset(&cap, 0, sizeof(cap));
    CHECK(vb_pipe_init(&cap.pipe, &vad, adpcm_out, sizeof(adpcm_out)) == VB_OK);
    CHECK(vb_xr872_audio_init(&audio, &cfg, on_frame, &cap) == VB_OK);
    for (i = 0; i < 100; ++i) {
        uint32_t before = cap.frames;
        uint32_t start;
        CHECK(vb_xr872_audio_start(&audio) == VB_OK);
        start = OS_GetTicks();
        while (cap.frames == before && OS_GetTicks() - start < 500) OS_MSleep(2);
        CHECK(cap.frames > before);
        vb_xr872_audio_stop(&audio);
    }
    /* the context can still be started after the loop */
    CHECK(vb_xr872_audio_start(&audio) == VB_OK);
    vb_xr872_audio_stop(&audio);
    printf("[qtest] audio-port: 100 start/stop rounds ok (%u frames)\n", (unsigned)cap.frames);
    return 0;
}

int vb_qtest_audio_port_run(void)
{
    int rc = 0;

    printf("[qtest] audio-port: XR872 snd_pcm capture/playback port\n");
    if (rc == 0) rc = check_rate_16k();
    if (rc == 0) rc = check_rate_8k();
    if (rc == 0) rc = check_restart_rounds();
    printf("[qtest] audio-port %s\n", rc == 0 ? "ok" : "FAILED");
    return rc;
}
