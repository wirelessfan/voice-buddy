/*
 * qtest_periph2.c — SPI, PWM, I2S and SD/MMC checks.
 *
 * Covers the P1/P2 peripherals added on top of the original ROM HAL set:
 *   - SPI0/SPI1: JEDEC RDID against the virtual flash responder, poll
 *                full-duplex loopback, DMA transmit and DMA loopback
 *   - PWM:       cycle-mode period IRQ count, pulse mode self-clearing
 *                PLUSE_START, capture cycle result
 *   - I2S:       SND_CARD_3 loopback through the SDK platform driver and
 *                snd_pcm (16 kHz, 2ch, S32_LE), DMA paced by the model
 *   - SD/MMC:    ROM SDXC host driver against a QEMU SD card image, single
 *                and multi-block writes/reads over IDMA
 */
#include <stdio.h>
#include <string.h>

#include "driver/chip/hal_spi.h"
#include "driver/chip/hal_pwm.h"
#include "driver/chip/hal_dma.h"
#include "driver/chip/hal_snd_card.h"
#include "driver/chip/sdmmc/hal_sdhost.h"
#include "driver/chip/sdmmc/sdmmc.h"
#include "audio/pcm/audio_pcm.h"
#include "audio/manager/audio_manager.h"
#include "kernel/os/os.h"

#include "qtest.h"

static volatile uint32_t pwm_irqs;

static void pwm_out_cb(void *arg, PWM_IrqEvent event)
{
    (void)arg;
    (void)event;
    pwm_irqs++;
}

static int spi_flash_rdid(SPI_Port port, SPI_Operation_Mode mode)
{
    SPI_Global_Config gcfg;
    SPI_Config cfg = SPI_CONFIG_DEFAULT;
    uint8_t cmd = 0x9F;
    uint8_t id[3] = { 0, 0, 0 };
    HAL_Status st;

    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.cs_level = 0;
    gcfg.mclk = 48000000;
    cfg.sclk = 24000000;
    cfg.opMode = mode;

    if (HAL_SPI_Init(port, &gcfg) != HAL_OK) {
        printf("[qtest] spi%u init failed\n", (unsigned)port);
        return -1;
    }
    st = HAL_SPI_Open(port, SPI_TCTRL_SS_SEL_SS0, &cfg, 5000);
    if (st != HAL_OK) {
        printf("[qtest] spi%u open failed (%d)\n", (unsigned)port, (int)st);
        HAL_SPI_Deinit(port);
        return -1;
    }

    HAL_SPI_CS(port, 1);
    if (HAL_SPI_Transmit(port, &cmd, 1) != HAL_OK ||
        HAL_SPI_Receive(port, id, 3) != HAL_OK) {
        printf("[qtest] spi%u rdid transfer failed\n", (unsigned)port);
        HAL_SPI_CS(port, 0);
        HAL_SPI_Close(port);
        HAL_SPI_Deinit(port);
        return -1;
    }
    HAL_SPI_CS(port, 0);

    printf("[qtest] spi%u rdid: %02x %02x %02x\n", (unsigned)port,
           id[0], id[1], id[2]);

    HAL_SPI_Close(port);
    HAL_SPI_Deinit(port);

    if (id[0] != 0xEF || id[1] != 0x40 || id[2] != 0x17) {
        printf("[qtest] spi%u unexpected flash id\n", (unsigned)port);
        return -1;
    }
    return 0;
}

static int spi_loopback(SPI_Port port, SPI_Operation_Mode mode, uint32_t size)
{
    SPI_Global_Config gcfg;
    SPI_Config cfg = SPI_CONFIG_DEFAULT;
    uint8_t tx[64], rx[64];
    uint32_t i;
    HAL_Status st;

    if (size > sizeof(tx)) {
        size = sizeof(tx);
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.cs_level = 0;
    gcfg.mclk = 48000000;
    cfg.sclk = 24000000;
    cfg.opMode = mode;

    for (i = 0; i < size; i++) {
        tx[i] = (uint8_t)(i * 7u + 3u);
        rx[i] = 0;
    }

    if (HAL_SPI_Init(port, &gcfg) != HAL_OK) {
        return -1;
    }
    st = HAL_SPI_Open(port, SPI_TCTRL_SS_SEL_SS0, &cfg, 5000);
    if (st != HAL_OK) {
        printf("[qtest] spi%u open (%s) failed (%d)\n", (unsigned)port,
               mode == SPI_OPERATION_MODE_DMA ? "dma" : "poll", (int)st);
        HAL_SPI_Deinit(port);
        return -1;
    }
    HAL_SPI_CS(port, 1);
    st = HAL_SPI_TransmitReceive(port, tx, rx, size);
    HAL_SPI_CS(port, 0);
    HAL_SPI_Close(port);
    HAL_SPI_Deinit(port);

    if (st != HAL_OK) {
        printf("[qtest] spi%u %s loopback transfer failed (%d)\n",
               (unsigned)port,
               mode == SPI_OPERATION_MODE_DMA ? "dma" : "poll", (int)st);
        return -1;
    }
    for (i = 0; i < size; i++) {
        if (rx[i] != tx[i]) {
            printf("[qtest] spi%u %s loopback mismatch at %u: got %02x want %02x\n",
                   (unsigned)port,
                   mode == SPI_OPERATION_MODE_DMA ? "dma" : "poll",
                   (unsigned)i, rx[i], tx[i]);
            return -1;
        }
    }
    printf("[qtest] spi%u %s loopback %u bytes ok\n", (unsigned)port,
           mode == SPI_OPERATION_MODE_DMA ? "dma" : "poll", (unsigned)size);
    return 0;
}

static int spi_dma_tx(SPI_Port port, uint32_t size)
{
    SPI_Global_Config gcfg;
    SPI_Config cfg = SPI_CONFIG_DEFAULT;
    uint8_t tx[64];
    uint32_t i;
    HAL_Status st;

    if (size > sizeof(tx)) {
        size = sizeof(tx);
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.cs_level = 0;
    gcfg.mclk = 48000000;
    cfg.sclk = 24000000;
    cfg.opMode = SPI_OPERATION_MODE_DMA;
    for (i = 0; i < size; i++) {
        tx[i] = (uint8_t)(0xA0u + i);
    }

    if (HAL_SPI_Init(port, &gcfg) != HAL_OK) {
        return -1;
    }
    st = HAL_SPI_Open(port, SPI_TCTRL_SS_SEL_SS0, &cfg, 5000);
    if (st != HAL_OK) {
        printf("[qtest] spi%u dma open failed (%d)\n", (unsigned)port, (int)st);
        HAL_SPI_Deinit(port);
        return -1;
    }
    HAL_SPI_CS(port, 1);
    st = HAL_SPI_Transmit(port, tx, size);
    HAL_SPI_CS(port, 0);
    HAL_SPI_Close(port);
    HAL_SPI_Deinit(port);
    if (st != HAL_OK) {
        printf("[qtest] spi%u dma tx failed (%d)\n", (unsigned)port, (int)st);
        return -1;
    }
    printf("[qtest] spi%u dma tx %u bytes ok\n", (unsigned)port,
           (unsigned)size);
    return 0;
}

static int check_spi(void)
{
    if (spi_flash_rdid(SPI0, SPI_OPERATION_MODE_POLL) != 0) {
        return -1;
    }
    if (spi_loopback(SPI0, SPI_OPERATION_MODE_POLL, 32) != 0) {
        return -1;
    }
    if (spi_dma_tx(SPI0, 32) != 0) {
        return -1;
    }
    if (spi_loopback(SPI0, SPI_OPERATION_MODE_DMA, 64) != 0) {
        return -1;
    }
    if (spi_flash_rdid(SPI1, SPI_OPERATION_MODE_POLL) != 0) {
        return -1;
    }
    return 0;
}

static int check_pwm(void)
{
    PWM_ClkParam clk_param;
    PWM_ChInitParam ch_param;
    PWM_IrqParam irq_param;
    PWM_CapResult cap;
    int max_duty;
    uint32_t n;

    clk_param.clk = PWM_CLK_HOSC;
    clk_param.div = PWM_SRC_CLK_DIV_1;

    /* cycle mode: 1 kHz output on group 0 channel 0 */
    if (HAL_PWM_GroupClkCfg(0, &clk_param) != HAL_OK) {
        printf("[qtest] pwm group clk cfg failed\n");
        return -1;
    }
    ch_param.hz = 1000;
    ch_param.mode = PWM_CYCLE_MODE;
    ch_param.polarity = PWM_HIGHLEVE;
    max_duty = HAL_PWM_ChInit(PWM_GROUP0_CH0, &ch_param);
    if (max_duty <= 0) {
        printf("[qtest] pwm ch0 init failed (%d)\n", max_duty);
        return -1;
    }
    if (HAL_PWM_ChSetDutyRatio(PWM_GROUP0_CH0, (uint16_t)(max_duty / 2)) !=
        HAL_OK) {
        printf("[qtest] pwm ch0 set duty failed\n");
        return -1;
    }
    if (HAL_PWM_EnableCh(PWM_GROUP0_CH0, PWM_CYCLE_MODE, 1) != HAL_OK) {
        printf("[qtest] pwm ch0 enable failed\n");
        return -1;
    }
    irq_param.arg = NULL;
    irq_param.callback = pwm_out_cb;
    irq_param.event = PWM_IRQ_OUTPUT;
    if (HAL_PWM_EnableIRQ(PWM_GROUP0_CH0, &irq_param) != HAL_OK) {
        printf("[qtest] pwm ch0 enable irq failed\n");
        return -1;
    }
    pwm_irqs = 0;
    OS_MSleep(50);
    n = pwm_irqs;
    printf("[qtest] pwm: max_duty=%d, 1kHz IRQs in 50ms = %u\n",
           max_duty, (unsigned)n);
    HAL_PWM_DisableIRQ(PWM_GROUP0_CH0);
    HAL_PWM_EnableCh(PWM_GROUP0_CH0, PWM_CYCLE_MODE, 0);
    /* Wall-clock OS_MSleep(50) can overshoot on a loaded host, so allow a
     * wide window while still catching a grossly wrong PWM frequency. */
    if (n < 10 || n > 150) {
        printf("[qtest] pwm cycle irq count out of range\n");
        return -1;
    }

    /* pulse mode on group 1 channel 2: PLUSE_START must self-clear */
    if (HAL_PWM_GroupClkCfg(1, &clk_param) != HAL_OK) {
        return -1;
    }
    ch_param.hz = 1000;
    ch_param.mode = PWM_PLUSE_MODE;
    ch_param.polarity = PWM_HIGHLEVE;
    if (HAL_PWM_ChInit(PWM_GROUP1_CH2, &ch_param) <= 0) {
        printf("[qtest] pwm ch2 pulse init failed\n");
        return -1;
    }
    if (HAL_PWM_EnableCh(PWM_GROUP1_CH2, PWM_PLUSE_MODE, 1) != HAL_OK) {
        return -1;
    }
    if (HAL_PWM_OutputPluse(PWM_GROUP1_CH2) != HAL_OK) {
        printf("[qtest] pwm ch2 pulse start failed\n");
        return -1;
    }
    OS_MSleep(2);
    if (PWM->CH_REG[PWM_GROUP1_CH2].PCR & PWM_PCR_PLUSE_START) {
        printf("[qtest] pwm ch2 PLUSE_START did not self-clear\n");
        return -1;
    }
    if (HAL_PWM_OutputPluse(PWM_GROUP1_CH2) != HAL_OK) {
        printf("[qtest] pwm ch2 second pulse failed\n");
        return -1;
    }
    HAL_PWM_EnableCh(PWM_GROUP1_CH2, PWM_PLUSE_MODE, 0);
    printf("[qtest] pwm pulse mode ok\n");

    /* capture mode on group 0 channel 1 */
    ch_param.hz = 1000;
    ch_param.mode = PWM_CAPTURE_MODE;
    ch_param.polarity = PWM_HIGHLEVE;
    if (HAL_PWM_ChInit(PWM_GROUP0_CH1, &ch_param) < 0) {
        printf("[qtest] pwm ch1 capture init failed\n");
        return -1;
    }
    if (HAL_PWM_EnableCh(PWM_GROUP0_CH1, PWM_CAPTURE_MODE, 1) != HAL_OK) {
        return -1;
    }
    OS_MSleep(2);
    cap = HAL_PWM_CaptureResult(PWM_CAP_CYCLE, PWM_GROUP0_CH1);
    HAL_PWM_EnableCh(PWM_GROUP0_CH1, PWM_CAPTURE_MODE, 0);
    printf("[qtest] pwm capture: high=%u low=%u period=%u\n",
           (unsigned)cap.highLevelTime, (unsigned)cap.lowLevelTime,
           (unsigned)cap.periodTime);
    if (cap.periodTime == 0 || cap.highLevelTime == 0 ||
        cap.lowLevelTime == 0 ||
        cap.periodTime != cap.highLevelTime + cap.lowLevelTime) {
        printf("[qtest] pwm capture result invalid\n");
        return -1;
    }

    return 0;
}

static int check_i2s(void)
{
    uint32_t cmd_param[3];
    struct pcm_config cfg;
    uint32_t tx[32], rx[32];
    uint32_t pattern[8];
    uint32_t i;
    int phase = -1;

    /* The loopback stream is circular, so any window is a rotation of the
     * transmitted pattern; make the pattern period 8 words and both DMA
     * halves identical (16 words each), then verify the rotation. */
    for (i = 0; i < 8; i++) {
        pattern[i] = 0xA5000000u + i * 0x01010101u;
    }
    for (i = 0; i < 32; i++) {
        tx[i] = pattern[i & 7u];
    }
    memset(rx, 0, sizeof(rx));

    cmd_param[0] = (1u << 24) | (0u << 16) | (0x20u << 8) | 0x2u;
    cmd_param[1] = (2u + 1u) / 2u * 32u;
    cmd_param[2] = 24576000u;
    if (audio_maneger_ioctl(SND_CARD_3, PLATFORM_IOCTL_HW_CONFIG,
                            cmd_param, 3) != 0) {
        printf("[qtest] i2s hw config ioctl failed\n");
        return -1;
    }
    cmd_param[0] = (256u << 16) | 256u;
    audio_maneger_ioctl(SND_CARD_3, PLATFORM_IOCTL_SW_CONFIG, cmd_param, 1);

    memset(&cfg, 0, sizeof(cfg));
    cfg.rate = 16000;
    cfg.channels = 2;
    cfg.format = PCM_FORMAT_S32_LE;
    cfg.period_count = 1;
    cfg.period_size = (sizeof(tx) / (4u * cfg.channels)) / cfg.period_count;

    if (snd_pcm_open(SND_CARD_3, PCM_OUT, &cfg) != 0) {
        printf("[qtest] i2s snd_pcm_open(PCM_OUT) failed\n");
        return -1;
    }
    if (snd_pcm_open(SND_CARD_3, PCM_IN, &cfg) != 0) {
        printf("[qtest] i2s snd_pcm_open(PCM_IN) failed\n");
        snd_pcm_close(SND_CARD_3, PCM_OUT);
        return -1;
    }

    if (snd_pcm_write(SND_CARD_3, tx, sizeof(tx)) != (int)sizeof(tx)) {
        printf("[qtest] i2s snd_pcm_write failed\n");
        snd_pcm_close(SND_CARD_3, PCM_IN);
        snd_pcm_close(SND_CARD_3, PCM_OUT);
        return -1;
    }
    /* Let the TX stream settle into a steady loop before capturing. */
    OS_MSleep(5);
    if (snd_pcm_read(SND_CARD_3, rx, sizeof(rx)) != (int)sizeof(rx)) {
        printf("[qtest] i2s snd_pcm_read failed\n");
        snd_pcm_close(SND_CARD_3, PCM_IN);
        snd_pcm_close(SND_CARD_3, PCM_OUT);
        return -1;
    }

    snd_pcm_close(SND_CARD_3, PCM_IN);
    snd_pcm_close(SND_CARD_3, PCM_OUT);

    for (i = 0; i < 8; i++) {
        if (rx[0] == pattern[i]) {
            phase = (int)i;
            break;
        }
    }
    if (phase < 0) {
        printf("[qtest] i2s loopback unexpected first word 0x%08x\n",
               (unsigned)rx[0]);
        return -1;
    }
    for (i = 0; i < 32; i++) {
        if (rx[i] != pattern[(phase + (int)i) & 7]) {
            printf("[qtest] i2s loopback mismatch at %u: got 0x%08x want 0x%08x\n",
                   (unsigned)i, (unsigned)rx[i],
                   (unsigned)pattern[(phase + (int)i) & 7]);
            return -1;
        }
    }
    printf("[qtest] i2s loopback ok: 128 bytes, phase %d\n", phase);
    return 0;
}

static uint8_t sd_wbuf[4096];
static uint8_t sd_rbuf[4096];

static int check_sd(void)
{
    SDC_InitTypeDef sdc;
    SDCard_InitTypeDef card_param;
    struct mmc_host *host;
    struct mmc_card *card;
    unsigned int i;
    int err = -1;

    memset(&sdc, 0, sizeof(sdc));
    sdc.cd_mode = CARD_ALWAYS_PRESENT;
    sdc.dma_use = 1;

    host = HAL_SDC_Create(0, &sdc);
    if (host == NULL) {
        printf("[qtest] sd HAL_SDC_Create failed\n");
        return -1;
    }
    if (HAL_SDC_Init(host) == NULL) {
        printf("[qtest] sd HAL_SDC_Init failed\n");
        HAL_SDC_Destory(host);
        return -1;
    }

    memset(&card_param, 0, sizeof(card_param));
    card_param.type = MMC_TYPE_SD;
    if (mmc_card_create(0, &card_param) != 0) {
        printf("[qtest] sd mmc_card_create failed\n");
        goto out_host;
    }
    card = mmc_card_open(0);
    if (card == NULL) {
        printf("[qtest] sd mmc_card_open failed\n");
        goto out_card;
    }
    if (!mmc_card_present(card)) {
        if (mmc_rescan(card, 0) != 0) {
            printf("[qtest] sd mmc_rescan failed\n");
            goto out_close;
        }
    }
    printf("[qtest] sd card: capacity=%u KB\n",
           (unsigned)mmc_get_capacity(card));

    /* single block (512 bytes -> IDMA path, > 64 byte threshold) */
    for (i = 0; i < 512; i++) {
        sd_wbuf[i] = (uint8_t)(i * 3u + 7u);
    }
    if (mmc_block_write(card, sd_wbuf, 4, 1) != 0) {
        printf("[qtest] sd single block write failed\n");
        goto out_close;
    }
    memset(sd_rbuf, 0, 512);
    if (mmc_block_read(card, sd_rbuf, 4, 1) != 0) {
        printf("[qtest] sd single block read failed\n");
        goto out_close;
    }
    if (memcmp(sd_wbuf, sd_rbuf, 512) != 0) {
        printf("[qtest] sd single block data mismatch\n");
        goto out_close;
    }

    /* multiple blocks (8 x 512 = 4096 bytes -> IDMA + auto CMD12) */
    for (i = 0; i < 4096; i++) {
        sd_wbuf[i] = (uint8_t)(i * 5u + (i >> 8) + 1u);
    }
    if (mmc_block_write(card, sd_wbuf, 16, 8) != 0) {
        printf("[qtest] sd multi block write failed\n");
        goto out_close;
    }
    memset(sd_rbuf, 0, 4096);
    if (mmc_block_read(card, sd_rbuf, 16, 8) != 0) {
        printf("[qtest] sd multi block read failed\n");
        goto out_close;
    }
    if (memcmp(sd_wbuf, sd_rbuf, 4096) != 0) {
        printf("[qtest] sd multi block data mismatch\n");
        goto out_close;
    }
    printf("[qtest] sd block rw ok: 1 block + 8 blocks (IDMA)\n");
    err = 0;

out_close:
    if (err == 0) {
        mmc_card_deinit(card);
    }
    mmc_card_close(0);
out_card:
    mmc_card_delete(0);
out_host:
    HAL_SDC_Deinit(0);
    HAL_SDC_Destory(host);
    return err;
}

int vb_qtest_periph2_run(void)
{
    unsigned int result = 0;

    if (check_spi() != 0) {
        result |= VB_QTEST_SPI_FAIL;
    }
    if (check_pwm() != 0) {
        result |= VB_QTEST_PWM_FAIL;
    }
    if (check_i2s() != 0) {
        result |= VB_QTEST_I2S_FAIL;
    }
    if (check_sd() != 0) {
        result |= VB_QTEST_SD_FAIL;
    }

    printf("[qtest] periph2 %s (result 0x%x)\n",
           result ? "FAILED" : "ok", result);
    return (int)result;
}
