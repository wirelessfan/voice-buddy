/*
 * qtest_audio.c — playback and capture through the xradio SDK sound card.
 *
 * Both directions use the audio manager and the pcm layer exactly like the
 * product will (snd_pcm_open/write/read). The pcm layer paces a writer or
 * reader on the half/end interrupts of the codec's circular DMA buffer, so
 * every call has to hand over whole half buffers; that is the BLOCK_* unit
 * below. Streams are mono 16 bit: one frame is one int16_t.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio/manager/audio_manager.h"
#include "audio/pcm/audio_pcm.h"
#include "driver/chip/hal_snd_card.h"
#include "kernel/os/os.h"

#include "qtest.h"

#define BYTES_PER_FRAME     2   /* PCM_FORMAT_S16_LE, mono */

/* frames in one half of the DMA ring: the unit snd_pcm_write/read consume */
#define BLOCK_FRAMES        (VB_QTEST_PERIOD_FRAMES * VB_QTEST_PERIOD_COUNT / 2)
#define BLOCK_BYTES         (BLOCK_FRAMES * BYTES_PER_FRAME)
/* blocks that cover the requested duration, rounded up to a whole block */
#define BLOCKS              ((VB_QTEST_SAMPLE_RATE * VB_QTEST_TONE_MS / 1000u + \
                              BLOCK_FRAMES - 1) / BLOCK_FRAMES)
#define TONE_PERIOD_FRAMES  (VB_QTEST_SAMPLE_RATE / VB_QTEST_TONE_HZ)

/*
 * One period of the test tone, sin(2 * pi * i / 16) * 8000. The tone has to
 * divide the sample rate for a table of whole frames to be exact, and the
 * block has to hold a whole number of periods for one block to repeat.
 */
static const int16_t tone_period[TONE_PERIOD_FRAMES] = {
           0,  3061,  5657,  7391,  8000,  7391,  5657,  3061,
           0, -3061, -5657, -7391, -8000, -7391, -5657, -3061,
};

static void vb_qtest_stream_cfg(struct pcm_config *cfg)
{
    cfg->rate = VB_QTEST_SAMPLE_RATE;
    cfg->channels = VB_QTEST_CHANNELS;
    cfg->period_size = VB_QTEST_PERIOD_FRAMES;
    cfg->period_count = VB_QTEST_PERIOD_COUNT;
    cfg->format = PCM_FORMAT_S16_LE;
}

int vb_qtest_play_tone(void)
{
    struct pcm_config cfg;
    int16_t *block;
    unsigned int i;
    unsigned int n;
    int ret = -1;

    vb_qtest_stream_cfg(&cfg);
    /* opening the speaker route also switches the board's PA on */
    audio_manager_handler(AUDIO_SND_CARD_DEFAULT, AUDIO_MANAGER_SET_VOLUME_LEVEL,
                          AUDIO_OUT_DEV_SPK, VOLUME_LEVEL25);
    if (snd_pcm_open(AUDIO_SND_CARD_DEFAULT, PCM_OUT, &cfg) != 0) {
        printf("[qtest] snd_pcm_open(PCM_OUT) failed\n");
        return -1;
    }
    /* QEMU's virtual clock is host-timer driven, so a slow host can delay
     * the guest's audio thread past the SDK's 3-callback underrun threshold
     * even though no sample was lost. Give the test a wider tolerance. */
    {
        uint32_t sw_cfg = (16u << 16) | 16u;

        HAL_SndCard_Ioctl(AUDIO_SND_CARD_DEFAULT, CODEC_IOCTL_SW_CONFIG,
                          &sw_cfg, 1);
    }
    block = malloc(BLOCK_BYTES);
    if (block == NULL) {
        printf("[qtest] no memory for a %u byte playback block\n",
               (unsigned int)BLOCK_BYTES);
        goto out;
    }
    for (i = 0; i < BLOCK_FRAMES; i++) {
        block[i] = tone_period[i % TONE_PERIOD_FRAMES];
    }
    for (n = 0; n < BLOCKS; n++) {
        if (snd_pcm_write(AUDIO_SND_CARD_DEFAULT, block, BLOCK_BYTES) !=
            (int)BLOCK_BYTES) {
            printf("[qtest] snd_pcm_write failed at block %u\n", n);
            goto out;
        }
    }
    /* The DMA ring still holds the last blocks and keeps raising half/end
     * callbacks while they drain. Feeding silence blocks (instead of just
     * sleeping) consumes those callbacks; otherwise the SDK's underrun
     * detector trips after three unconsumed callbacks. */
    memset(block, 0, BLOCK_BYTES);
    for (n = 0; n < 2; n++) {
        if (snd_pcm_write(AUDIO_SND_CARD_DEFAULT, block, BLOCK_BYTES) !=
            (int)BLOCK_BYTES) {
            printf("[qtest] snd_pcm_write failed at silence block %u\n", n);
            goto out;
        }
    }
    ret = 0;
out:
    free(block);
    snd_pcm_close(AUDIO_SND_CARD_DEFAULT, PCM_OUT);
    return ret;
}

int vb_qtest_capture_tone(struct vb_qtest_tone_stat *st)
{
    struct pcm_config cfg;
    int16_t *block;
    unsigned int n;
    int ret = -1;

    vb_qtest_stream_cfg(&cfg);
    audio_manager_handler(AUDIO_SND_CARD_DEFAULT, AUDIO_MANAGER_SET_VOLUME_LEVEL,
                          AUDIO_IN_DEV_AMIC, VOLUME_LEVEL3);
    if (snd_pcm_open(AUDIO_SND_CARD_DEFAULT, PCM_IN, &cfg) != 0) {
        printf("[qtest] snd_pcm_open(PCM_IN) failed\n");
        return -1;
    }
    block = malloc(BLOCK_BYTES);
    if (block == NULL) {
        printf("[qtest] no memory for a %u byte capture block\n",
               (unsigned int)BLOCK_BYTES);
        goto out;
    }
    for (n = 0; n < BLOCKS; n++) {
        if (snd_pcm_read(AUDIO_SND_CARD_DEFAULT, block, BLOCK_BYTES) !=
            (int)BLOCK_BYTES) {
            printf("[qtest] snd_pcm_read failed at block %u\n", n);
            goto out;
        }
        vb_qtest_tone_feed(st, block, BLOCK_FRAMES);
    }
    ret = 0;
out:
    free(block);
    snd_pcm_close(AUDIO_SND_CARD_DEFAULT, PCM_IN);
    return ret;
}
