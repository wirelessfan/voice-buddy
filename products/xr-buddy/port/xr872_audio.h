/* xr872_audio.h — XR872 audio port: vb_audio_ops on the SDK sound card.
 *
 * Implements the vb_audio.h contract on snd_pcm_open/read/write (internal
 * codec + circular DMA), with the capture and playback streams each driven by
 * their own worker task:
 *
 *   capture worker:  snd_pcm_read  -> 10 ms PCM16 mono frames -> on_frame()
 *   playback:        play_ref()    -> the same bytes go to snd_pcm_write AND
 *                    are latched as the digital AEC reference (tee), so the
 *                    ref is sample-for-sample what reaches the DAC.
 *
 * Frame contract: cfg->sample_rate 8000 or 16000 (8 kHz/16 kHz; the SDK codec
 * supports both), channels 1, bits 16, frame_samples == sample_rate/100 (10 ms:
 * 80 or 160 samples). The SDK PCM layer's unit is one DMA half buffer
 * (period_size * period_count / 2 frames); with period_size 160 (10 ms) and
 * period_count 4 at 16 kHz the half buffer is 320 frames = 20 ms = two 10 ms
 * frames. At 8 kHz period_size 80, period_count 4 -> half buffer 160 frames =
 * 20 ms. The worker splits/merges the SDK half buffers into 10 ms frames.
 *
 * Threading: init/start/stop are called from the application task;
 * on_frame() runs in the capture worker task (never the caller's task, never
 * an ISR); it must not block. stop() signals the worker, waits for it to
 * leave snd_pcm_read/write (bounded), then closes the streams. snd_pcm_read
 * blocks until a half buffer is full, so stop closes only after the worker
 * has been joined. play_ref() is expected from the playing worker task.
 * Not ISR-safe. No dynamic allocation after init.
 *
 * Memory: one context per firmware (caller-owned, firmware lifetime). Rings:
 * capture half-buffer staging and a 2-frame playback ring; no heap use in the
 * audio path after init.
 *
 * Sample-rate change: init() takes the rate/frame size; call stop() then init()
 * again to switch rate (the codec is reopened).
 */
#ifndef VB_XR872_AUDIO_H
#define VB_XR872_AUDIO_H

#include "vb_audio.h"
#include "kernel/os/os.h"
#include "driver/chip/hal_snd_card.h"   /* Snd_Card_Num */

#ifdef __cplusplus
extern "C" {
#endif

#define VB_XR872_AUDIO_MAX_HALF_FRAMES 320u /* 20 ms at 16 kHz, the SDK half buffer */
#define VB_XR872_AUDIO_PLAY_RING_FRAMES 320u /* 2 x 10 ms frames at 16 kHz */

typedef struct vb_xr872_audio_stats {
    uint32_t mic_frames;     /* frames delivered to on_frame */
    uint32_t mic_overruns;   /* half buffers lost because the ring was full */
    uint32_t play_frames;    /* 10 ms frames written to the DAC */
    uint32_t play_underruns; /* play_ref calls dropped because the ring was full */
    uint32_t ref_frames;     /* frames latched as digital reference */
    uint32_t play_muted;     /* play_ref called with the stream stopped */
} vb_xr872_audio_stats_t;

typedef struct vb_xr872_audio {
    Snd_Card_Num card;
    vb_audio_cfg_t cfg;
    uint16_t half_frames;    /* frames in one SDK half buffer */
    void (*on_frame)(void *ctx, const vb_audio_frame_t *frame);
    void *frame_ctx;
    OS_Thread_t mic_task, play_task;
    OS_Mutex_t lock;
    bool initialized, running;
    volatile bool mic_started, play_started, stopping;
    uint32_t mic_frames, mic_overruns, play_frames, play_underruns, ref_frames, play_muted;
    int16_t mic_half[VB_XR872_AUDIO_MAX_HALF_FRAMES];
    int16_t ref_half[VB_XR872_AUDIO_MAX_HALF_FRAMES];
    int16_t play_ring[VB_XR872_AUDIO_PLAY_RING_FRAMES];
    uint32_t play_ring_head, play_ring_used;
    uint32_t mic_timestamp_ms;
} vb_xr872_audio_t;

/* Initialise the context and validate the audio config. Does not touch the
 * codec yet; start() opens the PCM streams. The context is fully initialised
 * (its previous contents are not read); call stop() before re-initialising a
 * running context. Returns VB_OK or a negative status: VB_ERR_INVALID_ARG
 * for a config outside the contract, VB_ERR_NOT_SUPPORTED for a route this
 * port does not implement. */
int vb_xr872_audio_init(vb_xr872_audio_t *ctx, const vb_audio_cfg_t *cfg,
                        void (*on_frame)(void *ctx, const vb_audio_frame_t *frame),
                        void *frame_ctx);
/* Open the capture and playback streams and launch their worker tasks. */
int vb_xr872_audio_start(vb_xr872_audio_t *ctx);
/* Stop both workers (bounded wait), close the streams, silence the PA. Idempotent. */
void vb_xr872_audio_stop(vb_xr872_audio_t *ctx);
/* Play one 10 ms frame and latch the identical samples as the AEC reference.
 * Returns VB_OK, VB_ERR_INVALID_ARG (null/short), VB_ERR_NOT_READY or
 * VB_ERR_BUSY when the playback ring is full (frame dropped). */
int vb_xr872_audio_play_ref(vb_xr872_audio_t *ctx, const void *pcm, uint16_t samples);
/* Drop any queued playback frames and clear the latched AEC reference (used on
 * L1 barge-in so buffered PCM stops playing immediately). Safe when stopped. */
void vb_xr872_audio_play_flush(vb_xr872_audio_t *ctx);
/* Last latched reference frame (valid after a successful play_ref; the
 * copy is made before play_ref returns). Returns VB_OK or VB_ERR_STATE. */
int vb_xr872_audio_ref_copy(vb_xr872_audio_t *ctx, int16_t *out, uint16_t samples);
void vb_xr872_audio_stats(const vb_xr872_audio_t *ctx, vb_xr872_audio_stats_t *stats);
/* The vb_audio_ops view over this context (registers with the platform). */
const vb_audio_ops_t *vb_xr872_audio_ops(void);

#ifdef __cplusplus
}
#endif

#endif /* VB_XR872_AUDIO_H */
