/*
 * qtest.h — xr-buddy QEMU bring-up self-test.
 *
 * Checks the platform path the product code will stand on, on the QEMU
 * "xr872" machine with the real xradio SDK:
 *   - playback: PCM_OUT -> audio manager -> internal codec DAC (DMA ring + FIFO)
 *   - capture:  virtual microphone -> internal codec ADC (FIFO + DMA ring) -> PCM_IN
 *
 * Context: main thread, after platform_init(); log on stdout (UART0).
 * Failure semantics: vb_qtest_run() returns 0 when every check passed,
 * otherwise the OR of the VB_QTEST_*_FAIL bits.
 */
#ifndef VB_QTEST_H
#define VB_QTEST_H

#include <stdint.h>

/* result bits of vb_qtest_run(); a set bit means that check failed */
#define VB_QTEST_PLAY_FAIL      (1u << 0)
#define VB_QTEST_RECORD_FAIL    (1u << 1)
#define VB_QTEST_TIMER_FAIL     (1u << 4)
#define VB_QTEST_WDG_FAIL       (1u << 5)
#define VB_QTEST_GPIO_FAIL      (1u << 6)
#define VB_QTEST_I2C_FAIL       (1u << 7)
#define VB_QTEST_ADC_FAIL       (1u << 8)
#define VB_QTEST_RTC_FAIL       (1u << 9)
#define VB_QTEST_SPI_FAIL       (1u << 10)
#define VB_QTEST_PWM_FAIL       (1u << 11)
#define VB_QTEST_I2S_FAIL       (1u << 12)
#define VB_QTEST_SD_FAIL        (1u << 14)
#define VB_QTEST_NET_FAIL       (1u << 15)
#define VB_QTEST_OSAL_FAIL      (1u << 16)
#define VB_QTEST_AUDIO_PORT_FAIL (1u << 17)

/* stream format and tone shared by both checks */
#define VB_QTEST_SAMPLE_RATE    16000u
#define VB_QTEST_CHANNELS       1u
#define VB_QTEST_PERIOD_FRAMES  512u    /* one DMA block of the sound card */
#define VB_QTEST_PERIOD_COUNT   4u
#define VB_QTEST_TONE_HZ        1000u
#define VB_QTEST_TONE_MS        1000u

/*
 * Tone QEMU synthesises into the virtual microphone when started with
 * -global xr872-codec.mic-tone=<hz>; the capture check expects it back.
 * VB_QTEST_PEAK_MIN is the smallest peak that counts as a signal.
 */
#define VB_QTEST_MIC_TONE_HZ    1000u
#define VB_QTEST_TONE_TOL_PCT   3u
#define VB_QTEST_PEAK_MIN       2000

/*
 * Incremental zero-crossing analyser: the capture is fed one sound card
 * block at a time, so no long capture buffer is needed.
 */
struct vb_qtest_tone_stat {
    unsigned int samples;       /* frames seen */
    unsigned int crossings;     /* edges through the hysteresis band */
    unsigned int peak;          /* largest absolute sample */
    int sign;                   /* +1 above / -1 below the band, 0 at start */
};

void vb_qtest_tone_reset(struct vb_qtest_tone_stat *st);
void vb_qtest_tone_feed(struct vb_qtest_tone_stat *st, const int16_t *frames,
                        unsigned int count);
unsigned int vb_qtest_tone_hz(const struct vb_qtest_tone_stat *st);

/* qtest_audio.c: xradio SDK sound card access, 0 on success */
int vb_qtest_play_tone(void);
int vb_qtest_capture_tone(struct vb_qtest_tone_stat *st);

/* qtest_periph.c: ROM HAL timer, WDG, GPIO EINT and I2C master checks */
int vb_qtest_periph_run(void);

/* qtest_periph2.c: SPI, PWM, I2S and SD/MMC checks */
int vb_qtest_periph2_run(void);

/* qtest_net.c: virtual WIFIC + lwIP round trips to the P0 gateway contract, 0 on success */
int vb_qtest_net_run(void);

/* qtest_osal.c: XR872 OSAL port on real SDK FreeRTOS primitives, 0 on success */
int vb_qtest_osal_run(void);

/* qtest_audio_port.c: XR872 audio port (snd_pcm + codec DMA) -> vb_pipe, 0 on success */
int vb_qtest_audio_port_run(void);

int vb_qtest_run(void);

#endif /* VB_QTEST_H */
