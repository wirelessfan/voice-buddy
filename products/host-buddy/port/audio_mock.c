/* audio_mock.c — host 侧音频 mock：16 kHz/10 ms 单声道 int16，play_ref 即参考 tee */
#include "host_buddy.h"
#include <stdio.h>
#include <string.h>

static int host_audio_init(void *ctx, const vb_audio_cfg_t *cfg,
                           void (*on_frame)(void *ctx, const vb_audio_frame_t *frame), void *frame_ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL || cfg == NULL || on_frame == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (cfg->sample_rate != VB_HOST_SAMPLE_RATE || cfg->channels != 1u || cfg->bits != 16u) {
        return VB_ERR_NOT_SUPPORTED; /* M1 仅 16 kHz / mono / int16 */
    }
    if (cfg->frame_samples != VB_HOST_FRAME_SAMPLES) {
        return VB_ERR_INVALID_ARG; /* M1 仅 10 ms 帧（160 点） */
    }

    memset(&h->audio, 0, sizeof(h->audio));
    h->audio.cfg = *cfg;
    h->audio.on_frame = on_frame;
    h->audio.frame_ctx = frame_ctx;
    h->audio.initialized = true;
    return VB_OK;
}

static int host_audio_start(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL) {
        return VB_ERR_INVALID_ARG;
    }
    if (!h->audio.initialized) {
        return VB_ERR_NOT_READY;
    }
    h->audio.started = true;
    return VB_OK;
}

static void host_audio_stop(void *ctx)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;
    if (h != NULL) {
        h->audio.started = false;
    }
}

static int host_audio_play_ref(void *ctx, const void *pcm, uint16_t samples)
{
    vb_host_ctx_t *h = (vb_host_ctx_t *)ctx;

    if (h == NULL || pcm == NULL || samples == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    if (!h->audio.initialized) {
        return VB_ERR_NOT_READY;
    }
    h->audio.play_calls++;
    if (samples > VB_HOST_FRAME_SAMPLES) {
        h->audio.play_dropped++;
        return VB_ERR_INVALID_ARG;
    }
    /* 锁存「送 DAC 的最终 PCM」：mock 的播放即以此形式被 AEC 当作参考 tee */
    memcpy(h->audio.played, pcm, (size_t)samples * sizeof(int16_t));
    h->audio.played_samples = samples;
    return VB_OK;
}

const vb_audio_ops_t vb_host_audio_ops = {
    .init = host_audio_init,
    .start = host_audio_start,
    .stop = host_audio_stop,
    .play_ref = host_audio_play_ref
};

int vb_host_audio_emit(vb_host_ctx_t *h, const int16_t *mic, uint16_t samples)
{
    vb_audio_frame_t frame;

    if (h == NULL || mic == NULL || samples == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    if (!h->audio.initialized) {
        return VB_ERR_NOT_READY;
    }
    if (!h->audio.started) {
        return VB_ERR_STATE;
    }
    if (samples != h->audio.cfg.frame_samples) {
        return VB_ERR_INVALID_ARG;
    }

    memset(&frame, 0, sizeof(frame));
    frame.timestamp_ms = h->osal.now_ms;
    frame.sample_rate = h->audio.cfg.sample_rate;
    frame.channels = h->audio.cfg.channels;
    frame.bits = h->audio.cfg.bits;
    frame.samples = samples;
    frame.data = mic;

    h->audio.frames_emitted++;
    /* 模拟 DMA 完成回调：同步触发上层 on_frame，与真实 port 的回调语义一致（不阻塞、不分配） */
    h->audio.on_frame(h->audio.frame_ctx, &frame);
    return VB_OK;
}

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

int vb_host_wav_write(const char *path, const int16_t *pcm, uint32_t samples, uint32_t sample_rate)
{
    uint8_t hdr[44];
    uint8_t s[2];
    FILE *f;
    uint32_t data_bytes;
    uint32_t i;

    if (path == NULL || pcm == NULL || samples == 0u || sample_rate == 0u) {
        return VB_ERR_INVALID_ARG;
    }
    data_bytes = samples * 2u;
    memcpy(hdr + 0, "RIFF", 4u);
    put_le32(hdr + 4, 36u + data_bytes);
    memcpy(hdr + 8, "WAVEfmt ", 8u);
    put_le32(hdr + 16, 16u);              /* fmt chunk size */
    put_le16(hdr + 20, 1u);               /* PCM */
    put_le16(hdr + 22, 1u);               /* mono */
    put_le32(hdr + 24, sample_rate);
    put_le32(hdr + 28, sample_rate * 2u); /* byte rate */
    put_le16(hdr + 32, 2u);               /* block align */
    put_le16(hdr + 34, 16u);              /* bits */
    memcpy(hdr + 36, "data", 4u);
    put_le32(hdr + 40, data_bytes);

    f = fopen(path, "wb");
    if (f == NULL) {
        return VB_ERR_IO;
    }
    if (fwrite(hdr, 1u, sizeof(hdr), f) != sizeof(hdr)) {
        (void)fclose(f);
        return VB_ERR_IO;
    }
    for (i = 0u; i < samples; i++) {
        put_le16(s, (uint16_t)pcm[i]);
        if (fwrite(s, 1u, 2u, f) != 2u) {
            (void)fclose(f);
            return VB_ERR_IO;
        }
    }
    if (fclose(f) != 0) {
        return VB_ERR_IO;
    }
    return VB_OK;
}
