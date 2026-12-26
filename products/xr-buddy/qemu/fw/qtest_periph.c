/*
 * qtest_periph.c — low-level peripheral checks against the on-chip ROM HAL.
 *
 * Covers the peripherals QEMU models for parallel driver bring-up:
 *   - TIMER1: repeat IRQ, CUR_VAL countdown, pause and continue
 *   - WDG:    feed resets the countdown, timeout raises the WDG IRQ, stop
 *   - GPIO:   output write/readback, pull-up/down read on an input pin and a
 *             real falling-edge external interrupt (GPIOC IRQ 33) handled
 *             by the ROM GPIO_IRQHandler
 *   - I2C0:   HAL_I2C_Master_Transmit_Mem_IT / Receive_Mem_IT roundtrip
 *             against QEMU's virtual register-file slave (AT24C16 style)
 *   - GPADC:  HAL_ADC_Conv_Polling on VBAT and channel 0, GetValue readback
 *   - RTC:    free-run counter rate (32768 Hz LFCLK) and calendar set/get
 */
#include <stdio.h>
#include <string.h>

#include "driver/chip/hal_adc.h"
#include "driver/chip/hal_gpio.h"
#include "driver/chip/hal_i2c.h"
#include "driver/chip/hal_rtc.h"
#include "driver/chip/hal_timer.h"
#include "driver/chip/hal_wdg.h"
#include "kernel/os/os.h"

#include "qtest.h"

static volatile uint32_t timer1_irqs;
static volatile uint32_t wdg_irqs;
static volatile uint32_t gpio_irqs;

static void timer1_cb(void *arg)
{
    (void)arg;
    timer1_irqs++;
}

static void wdg_cb(void *arg)
{
    (void)arg;
    wdg_irqs++;
}

static void gpio_cb(void *arg)
{
    (void)arg;
    gpio_irqs++;
}

static int check_timer(void)
{
    TIMER_InitParam param;
    uint32_t v1, v2, c1, c2;
    uint32_t n;

    memset(&param, 0, sizeof(param));
    param.cfg = HAL_TIMER_MakeInitCfg(TIMER_MODE_REPEAT, TIMER_CLK_SRC_HFCLK,
                                      TIMER_CLK_PRESCALER_128);
    /* HFCLK 24 MHz / 128 = 187500 Hz: 1875 ticks = 10 ms */
    param.period = 1875;
    param.isEnableIRQ = 1;
    param.callback = timer1_cb;
    param.arg = NULL;

    if (HAL_TIMER_Init(TIMER1_ID, &param) != HAL_OK) {
        printf("[qtest] timer1 init failed\n");
        return -1;
    }
    timer1_irqs = 0;
    HAL_TIMER_Start(TIMER1_ID);

    v1 = HAL_TIMER_GetCurrentValue(TIMER1_ID);
    OS_MSleep(2);               /* 2 ms = ~375 ticks at 24 MHz / 128 */
    v2 = HAL_TIMER_GetCurrentValue(TIMER1_ID);

    OS_MSleep(55);
    n = timer1_irqs;

    HAL_TIMER_Pause(TIMER1_ID);
    c1 = HAL_TIMER_GetCurrentValue(TIMER1_ID);
    OS_MSleep(25);
    c2 = HAL_TIMER_GetCurrentValue(TIMER1_ID);

    HAL_TIMER_Continue(TIMER1_ID);
    OS_MSleep(25);
    HAL_TIMER_Stop(TIMER1_ID);
    HAL_TIMER_DeInit(TIMER1_ID);

    printf("[qtest] timer1: cur %u->%u, %u irqs in 55ms, pause %u->%u, "
           "cont irqs %u (total)\n", v1, v2, n, c1, c2, timer1_irqs);

    if (v1 <= v2 || v1 == 0) {
        printf("[qtest] timer1 CUR_VAL is not counting down\n");
        return -1;
    }
    if (n < 3 || n > 8) {
        printf("[qtest] timer1 unexpected irq count %u\n", n);
        return -1;
    }
    if (c1 != c2) {
        printf("[qtest] timer1 pause did not hold CUR_VAL\n");
        return -1;
    }
    return 0;
}

static int check_wdg(void)
{
    WDG_InitParam param;
    uint32_t after_stop;

    memset(&param, 0, sizeof(param));
    param.hw.event = WDG_EVT_INTERRUPT;
    param.hw.timeout = WDG_TIMEOUT_500MS;
    param.hw.resetCycle = 0xA;
    param.callback = wdg_cb;
    param.arg = NULL;

    if (HAL_WDG_Init(&param) != HAL_OK) {
        printf("[qtest] wdg init failed\n");
        return -1;
    }
    wdg_irqs = 0;
    HAL_WDG_Start();

    OS_MSleep(300);
    HAL_WDG_Feed();
    OS_MSleep(300);
    {
        uint32_t before_expiry = wdg_irqs;
        OS_MSleep(300);
        HAL_WDG_Stop();

        after_stop = wdg_irqs;
        OS_MSleep(600);

        printf("[qtest] wdg: after 600ms total (300ms after feed) irqs=%u, "
               "at 900ms irqs=%u, after 600ms stopped irqs=%u\n",
               before_expiry, after_stop, wdg_irqs);

        HAL_WDG_DeInit();
        if (before_expiry != 0 || after_stop < 1 || wdg_irqs != after_stop) {
            printf("[qtest] wdg feed/timeout/stop behaviour mismatch\n");
            return -1;
        }
    }
    return 0;
}

static int check_gpio(void)
{
    GPIO_InitParam out_cfg = {
        .mode = GPIOx_Pn_F1_OUTPUT,
        .driving = GPIO_DRIVING_LEVEL_1,
        .pull = GPIO_PULL_NONE,
    };
    GPIO_InitParam eint_cfg = {
        .mode = GPIOx_Pn_F6_EINT,
        .driving = GPIO_DRIVING_LEVEL_1,
        .pull = GPIO_PULL_UP,
    };
    GPIO_IrqParam irq_cfg = {
        .event = GPIO_IRQ_EVT_FALLING_EDGE,
        .callback = gpio_cb,
        .arg = NULL,
    };

    /* PC2 output, clear of UART0/flash/PA pins */
    HAL_GPIO_Init(GPIO_PORT_C, GPIO_PIN_2, &out_cfg);
    HAL_GPIO_WritePin(GPIO_PORT_C, GPIO_PIN_2, GPIO_PIN_HIGH);
    if (HAL_GPIO_ReadPin(GPIO_PORT_C, GPIO_PIN_2) != 1) {
        printf("[qtest] gpio PC2 write-high readback failed\n");
        return -1;
    }
    HAL_GPIO_WritePin(GPIO_PORT_C, GPIO_PIN_2, GPIO_PIN_LOW);
    if (HAL_GPIO_ReadPin(GPIO_PORT_C, GPIO_PIN_2) != 0 ||
        (HAL_GPIO_ReadPort(GPIO_PORT_C) & (1u << GPIO_PIN_2)) != 0) {
        printf("[qtest] gpio PC2 write-low readback failed\n");
        return -1;
    }

    /* PC1 EINT with pull-up (level 1), then pull-down causes a falling edge */
    gpio_irqs = 0;
    HAL_GPIO_Init(GPIO_PORT_C, GPIO_PIN_1, &eint_cfg);
    if (HAL_GPIO_ReadPin(GPIO_PORT_C, GPIO_PIN_1) != 1) {
        printf("[qtest] gpio PC1 pull-up did not read high\n");
        return -1;
    }
    if (HAL_GPIO_EnableIRQ(GPIO_PORT_C, GPIO_PIN_1, &irq_cfg) != HAL_OK) {
        printf("[qtest] gpio PC1 EnableIRQ failed\n");
        return -1;
    }
    HAL_GPIO_SetPull(GPIO_PORT_C, GPIO_PIN_1, GPIO_PULL_DOWN);
    OS_MSleep(10);
    {
        uint32_t count = gpio_irqs;
        uint32_t level = HAL_GPIO_ReadPin(GPIO_PORT_C, GPIO_PIN_1);

        HAL_GPIO_DisableIRQ(GPIO_PORT_C, GPIO_PIN_1);
        HAL_GPIO_SetPull(GPIO_PORT_C, GPIO_PIN_1, GPIO_PULL_UP);
        OS_MSleep(10);

        printf("[qtest] gpio: PC1 level=%u, falling-edge irqs=%u, "
               "after disable+pullup irqs=%u\n", level, count, gpio_irqs);
        HAL_GPIO_DeInit(GPIO_PORT_C, GPIO_PIN_1);
        HAL_GPIO_DeInit(GPIO_PORT_C, GPIO_PIN_2);
        if (level != 0 || count != 1 || gpio_irqs != count) {
            printf("[qtest] gpio EINT behaviour mismatch\n");
            return -1;
        }
    }
    return 0;
}

static int check_i2c(void)
{
    I2C_InitParam init = {
        .addrMode = I2C_ADDR_MODE_7BIT,
        .clockFreq = 200000,
    };
    uint8_t wbuf[16];
    uint8_t rbuf[16];
    int32_t len;
    unsigned i;

    for (i = 0; i < sizeof(wbuf); i++) {
        wbuf[i] = (uint8_t)(0x31 + i * 7);
        rbuf[i] = 0;
    }

    if (HAL_I2C_Init(I2C0_ID, &init) != HAL_OK) {
        printf("[qtest] i2c0 init failed\n");
        return -1;
    }
    len = HAL_I2C_Master_Transmit_Mem_IT(I2C0_ID, 0x50, 0x20,
                                          I2C_MEMADDR_SIZE_8BIT, wbuf, 16);
    if (len != 16) {
        printf("[qtest] i2c0 Transmit_Mem len=%d (want 16)\n", (int)len);
        HAL_I2C_DeInit(I2C0_ID);
        return -1;
    }
    OS_MSleep(2);
    len = HAL_I2C_Master_Receive_Mem_IT(I2C0_ID, 0x50, 0x20,
                                         I2C_MEMADDR_SIZE_8BIT, rbuf, 16);
    if (len != 16 || memcmp(wbuf, rbuf, 16) != 0) {
        printf("[qtest] i2c0 Receive_Mem len=%d mismatch:", (int)len);
        for (i = 0; i < 16; i++) {
            printf(" %02x", rbuf[i]);
        }
        printf("\n");
        HAL_I2C_DeInit(I2C0_ID);
        return -1;
    }
    printf("[qtest] i2c0: 16-byte register write/read at 0x50:0x20 verified\n");
    HAL_I2C_DeInit(I2C0_ID);
    return 0;
}

static int check_adc(void)
{
    ADC_InitParam init;
    uint32_t vbat = 0, ch0 = 0;

    memset(&init, 0, sizeof(init));
    init.freq = 20000;
    init.vref_mode = ADC_VREF_MODE_1;
    init.mode = ADC_CONTI_CONV;

    if (HAL_ADC_Init(&init) != HAL_OK) {
        printf("[qtest] adc init failed\n");
        return -1;
    }
    if (HAL_ADC_Conv_Polling(ADC_CHANNEL_VBAT, &vbat, 100) != HAL_OK ||
        HAL_ADC_Conv_Polling(ADC_CHANNEL_0, &ch0, 100) != HAL_OK) {
        printf("[qtest] adc polling conversion failed/timeout\n");
        HAL_ADC_DeInit();
        return -1;
    }
    printf("[qtest] adc: VBAT raw=0x%x (GetValue=0x%x), ch0 raw=0x%x\n",
           vbat, HAL_ADC_GetValue(ADC_CHANNEL_VBAT), ch0);
    HAL_ADC_DeInit();

    if (vbat == 0 || vbat != HAL_ADC_GetValue(ADC_CHANNEL_VBAT) ||
        ch0 == 0 || vbat > 0xFFF || ch0 > 0xFFF) {
        printf("[qtest] adc value mismatch\n");
        return -1;
    }
    return 0;
}

static int check_rtc(void)
{
    uint64_t t1, t2, dt;
    uint8_t leap = 0, y = 0, m = 0, d = 0;
    uint8_t hour = 0, min = 0, sec = 0;
    RTC_WeekDay wd = RTC_WDAY_MONDAY;

    t1 = HAL_RTC_GetFreeRunTime();
    OS_MSleep(25);
    t2 = HAL_RTC_GetFreeRunTime();
    dt = t2 - t1;

    HAL_RTC_SetYYMMDD(0, 26, 12, 26);
    HAL_RTC_SetDDHHMMSS(RTC_WDAY_MONDAY, 10, 20, 30);
    HAL_RTC_GetYYMMDD(&leap, &y, &m, &d);
    HAL_RTC_GetDDHHMMSS(&wd, &hour, &min, &sec);

    printf("[qtest] rtc: freerun dt=%u us in 25ms; date 20%02u-%02u-%02u "
           "%02u:%02u:%02u wd=%d\n", (unsigned int)dt, y, m, d, hour, min, sec,
           (int)wd);

    if (dt < 15000 || dt > 80000) {
        printf("[qtest] rtc free-run counter rate wrong\n");
        return -1;
    }
    if (y != 26 || m != 12 || d != 26 || hour != 10 || min != 20 ||
        sec < 30 || sec > 35) {
        printf("[qtest] rtc calendar set/get mismatch\n");
        return -1;
    }
    return 0;
}

int vb_qtest_periph_run(void)
{
    unsigned int result = 0;

    if (check_timer() != 0) {
        result |= VB_QTEST_TIMER_FAIL;
    }
    if (check_wdg() != 0) {
        result |= VB_QTEST_WDG_FAIL;
    }
    if (check_gpio() != 0) {
        result |= VB_QTEST_GPIO_FAIL;
    }
    if (check_i2c() != 0) {
        result |= VB_QTEST_I2C_FAIL;
    }
    if (check_adc() != 0) {
        result |= VB_QTEST_ADC_FAIL;
    }
    if (check_rtc() != 0) {
        result |= VB_QTEST_RTC_FAIL;
    }

    printf("[qtest] periph %s (result 0x%x)\n", result ? "FAILED" : "ok", result);
    return (int)result;
}
