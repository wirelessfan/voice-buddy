/* xr872_audio.c — XR872 audio port on the SDK sound card (snd_pcm + codec DMA).
 *
 * Capture: a worker task calls snd_pcm_read() in whole SDK half buffers
 * (period_size * period_count / 2 frames = 20 ms at the settings below) and
 * splits them into 10 ms PCM16 mono frames for on_frame(). Playback: play_ref()
 * appends a 10 ms frame to a small ring and latches the same samples as the
 * digital AEC reference; the playback worker writes whole half buffers to
 * snd_pcm_write() and blocks on the DAC's half/end interrupts.
 *
 * Constraints (see xr872_audio.h): 8/16 kHz mono 16-bit, frame_samples =
 * sample_rate / 100; one context per firmware; init/start/stop on the
 * application task; on_frame runs on the capture worker (non-blocking, no
 * allocation). Nothing here runs in an ISR.
 *
 * The SDK sound-card "block" is one half of the circular DMA buffer: qtest
 * needs whole half buffers per snd_pcm_read/write call, so the workers always
 * exchange exactly half_frames. At 16 kHz: period_size 160, period_count 4 ->
 * half = 320 frames (20 ms). At 8 kHz: period_size 80, period_count 4 ->
 * half = 160 frames (20 ms).
 */
#include "xr872_audio.h"
#include "kernel/os/os.h"

#include "audio/manager/audio_manager.h"
#include "audio/pcm/audio_pcm.h"
#include "driver/chip/hal_snd_card.h"
#include <string.h>

#define AUDIO_SND_CARD AUDIO_SND_CARD_DEFAULT
/* codec underrun/overrun thresholds (default 3): tolerate a slow host or a
 * brief stall without the SDK stopping the DMA behind our back (qtest_audio
 * uses the same 16/16 pair). */
#define VB_AUDIO_XRUN_THRESHOLD 16u
#define VB_AUDIO_WORKER_STACK   4096u
#define VB_AUDIO_WORKER_PRIO    OS_THREAD_PRIO_APP

static void pcm_cfg_from(const vb_audio_cfg_t *cfg, struct pcm_config *out)
{
    memset(out, 0, sizeof(*out));
    out->rate = cfg->sample_rate;
    out->channels = cfg->channels;
    /* 10 ms period, 4 periods: one half buffer = 2 frames (20 ms) */
    out->period_size = cfg->frame_samples;
    out->period_count = 4u;
    out->format = PCM_FORMAT_S16_LE;
}

/* play ring helpers: SPSC between play_ref() (application task) and the
 * playback worker. The lock is taken only for the short ring update. */
static uint32_t ring_used(const vb_xr872_audio_t *a)
{
    return a->play_ring_used;
}

static int ring_push(vb_xr872_audio_t *a, const int16_t *pcm, uint16_t samples)
{
    uint32_t tail, first;

    if (ring_used(a) + samples > VB_XR872_AUDIO_PLAY_RING_FRAMES) return VB_ERR_BUSY;
    tail = (a->play_ring_head + a->play_ring_used) % VB_XR872_AUDIO_PLAY_RING_FRAMES;
    first = VB_XR872_AUDIO_PLAY_RING_FRAMES - tail;
    if (first > samples) first = samples;
    memcpy(&a->play_ring[tail], pcm, (size_t)first * sizeof(int16_t));
    if (samples > first)
        memcpy(&a->play_ring[0], pcm + first, (size_t)(samples - first) * sizeof(int16_t));
    a->play_ring_used += samples;
    return VB_OK;
}

static int ring_pop_half(vb_xr872_audio_t *a, int16_t *out, uint16_t half)
{
    uint32_t first;

    if (ring_used(a) < half) return VB_ERR_NOT_READY;
    first = VB_XR872_AUDIO_PLAY_RING_FRAMES - a->play_ring_head;
    if (first > half) first = half;
    memcpy(out, &a->play_ring[a->play_ring_head], (size_t)first * sizeof(int16_t));
    if (half > first) memcpy(out + first, &a->play_ring[0], (size_t)(half - first) * sizeof(int16_t));
    a->play_ring_head = (a->play_ring_head + half) % VB_XR872_AUDIO_PLAY_RING_FRAMES;
    a->play_ring_used -= half;
    return VB_OK;
}

/* ---- capture worker: snd_pcm_read half buffers -> 10 ms frames ---- */
static void mic_worker(void *arg)
{
    vb_xr872_audio_t *a = arg;
    unsigned half_bytes = (unsigned)a->half_frames * sizeof(int16_t);
    unsigned frame = a->cfg.frame_samples;
    uint32_t frame_ms = (1000u * frame) / a->cfg.sample_rate; /* 10 */

    while (!a->stopping) {
        uint32_t n;

        if (snd_pcm_read(AUDIO_SND_CARD, a->mic_half, half_bytes) != (int)half_bytes) {
            /* a short count means the read failed or the stream closed: do not
             * spin on the error, let stop() or the next half buffer retry */
            if (!a->stopping) OS_MSleep(5);
            continue;
        }
        for (n = 0; n + frame <= a->half_frames; n += frame) {
            vb_audio_frame_t f;

            if (a->stopping) break;
            memset(&f, 0, sizeof(f));
            f.timestamp_ms = a->mic_timestamp_ms;
            f.sample_rate = a->cfg.sample_rate;
            f.channels = a->cfg.channels;
            f.bits = a->cfg.bits;
            f.samples = (uint16_t)frame;
            f.data = &a->mic_half[n];
            a->mic_timestamp_ms += frame_ms;
            a->mic_frames++;
            if (a->on_frame != NULL) a->on_frame(a->frame_ctx, &f);
        }
    }
    a->mic_started = false;
    OS_ThreadDelete(NULL); /* self-delete: the port joins by polling mic_started */
}

/* ---- playback worker: half buffers from the play ring -> snd_pcm_write ---- */
static void play_worker(void *arg)
{
    vb_xr872_audio_t *a = arg;
    unsigned half_bytes = (unsigned)a->half_frames * sizeof(int16_t);
    int16_t half[VB_XR872_AUDIO_MAX_HALF_FRAMES];

    while (!a->stopping) {
        int rc = VB_ERR_NOT_READY;

        OS_MutexLock(&a->lock, OS_WAIT_FOREVER);
        rc = ring_pop_half(a, half, a->half_frames);
        OS_MutexUnlock(&a->lock);
        if (rc != VB_OK) {
            OS_MSleep(5);
            continue;
        }
        if (snd_pcm_write(AUDIO_SND_CARD, half, half_bytes) != (int)half_bytes) {
            if (!a->stopping) OS_MSleep(5);
            continue;
        }
        a->play_frames += a->half_frames / a->cfg.frame_samples;
        a->ref_frames += a->half_frames / a->cfg.frame_samples;
    }
    a->play_started = false;
    OS_ThreadDelete(NULL);
}

int vb_xr872_audio_init(vb_xr872_audio_t *ctx, const vb_audio_cfg_t *cfg,
                        void (*on_frame)(void *ctx, const vb_audio_frame_t *frame),
                        void *frame_ctx)
{
    /* The context is fully initialised here: the caller passes a fresh (or
     * stopped) context, its previous contents are not read. Call stop() before
     * re-initialising a running context. */
    if (ctx == NULL || cfg == NULL || on_frame == NULL) return VB_ERR_INVALID_ARG;
    if (cfg->route == VB_AUDIO_ROUTE_LOOPBACK) {
        /* the internal codec route is microphone ADC -> codec; no loopback route */
        return VB_ERR_NOT_SUPPORTED;
    }
    if (cfg->route != VB_AUDIO_ROUTE_ADC && cfg->route != VB_AUDIO_ROUTE_DMIC) {
        /* only the built-in codec (analog MIC = ADC path) exists on XR872 here */
        return VB_ERR_NOT_SUPPORTED;
    }
    if ((cfg->sample_rate != 8000u && cfg->sample_rate != 16000u) ||
        cfg->channels != 1u || cfg->bits != 16u ||
        cfg->frame_samples != cfg->sample_rate / 100u)
        return VB_ERR_INVALID_ARG;

    memset(ctx, 0, sizeof(*ctx));
    ctx->card = AUDIO_SND_CARD;
    ctx->cfg = *cfg;
    ctx->half_frames = (uint16_t)(cfg->frame_samples * 2u); /* 20 ms half buffer */
    ctx->on_frame = on_frame;
    ctx->frame_ctx = frame_ctx;
    ctx->initialized = true;
    return VB_OK;
}

int vb_xr872_audio_start(vb_xr872_audio_t *ctx)
{
    struct pcm_config pcm;
    uint32_t sw_cfg = (VB_AUDIO_XRUN_THRESHOLD << 16) | VB_AUDIO_XRUN_THRESHOLD;

    if (ctx == NULL || !ctx->initialized) return VB_ERR_INVALID_ARG;
    if (ctx->running) return VB_OK;
    if (OS_MutexCreate(&ctx->lock) != OS_OK) return VB_ERR_NO_MEM;
    pcm_cfg_from(&ctx->cfg, &pcm);
    if (snd_pcm_open(AUDIO_SND_CARD, PCM_IN, &pcm) != 0) {
        OS_MutexDelete(&ctx->lock);
        return VB_ERR_IO;
    }
    if (snd_pcm_open(AUDIO_SND_CARD, PCM_OUT, &pcm) != 0) {
        snd_pcm_close(AUDIO_SND_CARD, PCM_IN);
        OS_MutexDelete(&ctx->lock);
        return VB_ERR_IO;
    }
    /* The QEMU virtual clock (and a loaded host) can delay the audio task past
     * the SDK's default 3-callback underrun/overrun threshold: widen it. */
    HAL_SndCard_Ioctl(AUDIO_SND_CARD, CODEC_IOCTL_SW_CONFIG, &sw_cfg, 1);
    audio_manager_handler(AUDIO_SND_CARD, AUDIO_MANAGER_SET_VOLUME_LEVEL,
                          AUDIO_IN_DEV_AMIC, VOLUME_LEVEL3);
    audio_manager_handler(AUDIO_SND_CARD, AUDIO_MANAGER_SET_VOLUME_LEVEL,
                          AUDIO_OUT_DEV_SPK, VOLUME_LEVEL25);

    ctx->stopping = false;
    ctx->play_ring_head = 0;
    ctx->play_ring_used = 0;
    ctx->mic_timestamp_ms = 0;
    ctx->mic_started = ctx->play_started = true;
    if (OS_ThreadCreate(&ctx->mic_task, "vb_audio_mic", mic_worker, ctx,
                        VB_AUDIO_WORKER_PRIO, VB_AUDIO_WORKER_STACK) != OS_OK) {
        ctx->mic_started = false;
        ctx->play_started = false;
        snd_pcm_close(AUDIO_SND_CARD, PCM_OUT);
        snd_pcm_close(AUDIO_SND_CARD, PCM_IN);
        OS_MutexDelete(&ctx->lock);
        return VB_ERR_NO_MEM;
    }
    if (OS_ThreadCreate(&ctx->play_task, "vb_audio_play", play_worker, ctx,
                        VB_AUDIO_WORKER_PRIO, VB_AUDIO_WORKER_STACK) != OS_OK) {
        ctx->play_started = false;
        ctx->stopping = true;
        while (ctx->mic_started) OS_MSleep(2);
        OS_ThreadSetInvalid(&ctx->mic_task);
        snd_pcm_close(AUDIO_SND_CARD, PCM_OUT);
        snd_pcm_close(AUDIO_SND_CARD, PCM_IN);
        OS_MutexDelete(&ctx->lock);
        return VB_ERR_NO_MEM;
    }
    ctx->running = true;
    return VB_OK;
}

void vb_xr872_audio_stop(vb_xr872_audio_t *ctx)
{
    uint32_t waited;

    if (ctx == NULL || !ctx->initialized || !ctx->running) return;
    ctx->stopping = true;
    /* The workers check `stopping` after each blocking SDK call. A pending
     * snd_pcm_read/write returns at the next codec half/end interrupt (20 ms);
     * the bounded wait below leaves margin for a slow host. A worker still
     * inside the SDK after 200 ms is deleted; the stream close then recycles
     * the codec (a half-read DMA buffer is discarded). */
    for (waited = 0; waited < 200 && (ctx->mic_started || ctx->play_started); waited += 5)
        OS_MSleep(5);
    if (ctx->mic_started) {
        OS_ThreadDelete(&ctx->mic_task);
        ctx->mic_started = false;
    }
    if (ctx->play_started) {
        OS_ThreadDelete(&ctx->play_task);
        ctx->play_started = false;
    }
    /* A worker that exited by itself (OS_ThreadDelete(NULL)) leaves its handle
     * in ctx: OS_ThreadCreate asserts the handle is invalid, so clear both
     * before the next start. */
    OS_ThreadSetInvalid(&ctx->mic_task);
    OS_ThreadSetInvalid(&ctx->play_task);
    snd_pcm_close(AUDIO_SND_CARD, PCM_OUT);
    snd_pcm_close(AUDIO_SND_CARD, PCM_IN);
    ctx->play_ring_used = 0;
    ctx->running = false;
    /* Delete the mutex on stop so re-init (rate switch) never leaks it and a
     * force-deleted play_task cannot leave the lock stuck for the next start. */
    OS_MutexDelete(&ctx->lock);
    /* PA is switched off by the SDK when the playback stream closes. */
}

int vb_xr872_audio_play_ref(vb_xr872_audio_t *ctx, const void *pcm, uint16_t samples)
{
    int rc;

    if (ctx == NULL || pcm == NULL) return VB_ERR_INVALID_ARG;
    if (samples != ctx->cfg.frame_samples) return VB_ERR_INVALID_ARG;
    if (!ctx->initialized) return VB_ERR_INVALID_ARG;
    if (!ctx->running) {
        ctx->play_muted++;
        return VB_ERR_NOT_READY;
    }
    /* Digital reference tee: latch under the ring lock only when the frame is
     * accepted into the playback ring, avoiding torn reads and dropped-frame
     * corruption in vb_xr872_audio_ref_copy(). */
    OS_MutexLock(&ctx->lock, OS_WAIT_FOREVER);
    rc = ring_push(ctx, (const int16_t *)pcm, samples);
    if (rc == VB_OK)
        memcpy(ctx->ref_half, pcm, (size_t)samples * sizeof(int16_t));
    OS_MutexUnlock(&ctx->lock);
    if (rc != VB_OK) {
        ctx->play_underruns++; /* playback ring full: frame dropped */
        return VB_ERR_BUSY;
    }
    return VB_OK;
}

void vb_xr872_audio_play_flush(vb_xr872_audio_t *ctx)
{
    if (ctx == NULL || !ctx->initialized) return;
    if (ctx->running) {
        OS_MutexLock(&ctx->lock, OS_WAIT_FOREVER);
        ctx->play_ring_head = 0;
        ctx->play_ring_used = 0;
        memset(ctx->ref_half, 0, sizeof(ctx->ref_half));
        OS_MutexUnlock(&ctx->lock);
    } else {
        ctx->play_ring_head = 0;
        ctx->play_ring_used = 0;
        memset(ctx->ref_half, 0, sizeof(ctx->ref_half));
    }
}

int vb_xr872_audio_ref_copy(vb_xr872_audio_t *ctx, int16_t *out, uint16_t samples)
{
    if (ctx == NULL || out == NULL || samples != ctx->cfg.frame_samples) return VB_ERR_INVALID_ARG;
    if (!ctx->initialized) return VB_ERR_INVALID_ARG;
    if (ctx->running) {
        OS_MutexLock(&ctx->lock, OS_WAIT_FOREVER);
        memcpy(out, ctx->ref_half, (size_t)samples * sizeof(int16_t));
        OS_MutexUnlock(&ctx->lock);
    } else {
        memcpy(out, ctx->ref_half, (size_t)samples * sizeof(int16_t));
    }
    return VB_OK;
}

/* ---- vb_audio_ops view ---- */
static int ops_init(void *ctx, const vb_audio_cfg_t *cfg,
                    void (*on_frame)(void *ctx, const vb_audio_frame_t *frame), void *frame_ctx)
{
    return vb_xr872_audio_init(ctx, cfg, on_frame, frame_ctx);
}

static int ops_start(void *ctx)
{
    return vb_xr872_audio_start(ctx);
}

static void ops_stop(void *ctx)
{
    vb_xr872_audio_stop(ctx);
}

static int ops_play_ref(void *ctx, const void *pcm, uint16_t samples)
{
    return vb_xr872_audio_play_ref(ctx, pcm, samples);
}

const vb_audio_ops_t *vb_xr872_audio_ops(void)
{
    static const vb_audio_ops_t ops = { ops_init, ops_start, ops_stop, ops_play_ref };
    return &ops;
}

void vb_xr872_audio_stats(const vb_xr872_audio_t *ctx, vb_xr872_audio_stats_t *stats)
{
    if (stats == NULL) return;
    memset(stats, 0, sizeof(*stats));
    if (ctx == NULL) return;
    stats->mic_frames = ctx->mic_frames;
    stats->mic_overruns = ctx->mic_overruns;
    stats->play_frames = ctx->play_frames;
    stats->play_underruns = ctx->play_underruns;
    stats->ref_frames = ctx->ref_frames;
    stats->play_muted = ctx->play_muted;
}
