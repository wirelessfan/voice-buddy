/* xr872_board.c — XR-BUDDY board bring-up helpers on the vendor HAL.
 *
 * Only the board profile functions live here: LED outputs, key inputs with a
 * debounced level and an ISR-latched edge count, the watchdog reset chain and
 * the reset-source latch. Pins come from config/board_resources.h (single
 * source); this file contains no pin number of its own.
 *
 * Single-instance state: the board is one physical board per firmware, so
 * the key debounce latches below are the only module-level state, initialised
 * by vb_board_init() on the application task. The GPIO ISR only increments a
 * counter (no blocking, no allocation, no state machine).
 */
#include "xr872_board.h"
#include "vb_board_profile.h"   /* VB_BOARD_HAS_KEYS / VB_BOARD_HAS_LEDS / VB_BOARD_NAME */
#include "driver/chip/hal_gpio.h"
#include "driver/chip/hal_wdg.h"
#include "driver/chip/hal_prcm.h"
#include "kernel/os/os.h"
#include <string.h>

#define KEY_DEBOUNCE_SAMPLES 3u  /* 3 consecutive 10 ms samples = 30 ms */

typedef struct vb_board_key_hw {
    GPIO_Port port;
    GPIO_Pin pin;
    uint8_t has_irq;
    volatile uint16_t irq_count;
    uint8_t stable;            /* debounced: 1 = pressed */
    uint8_t last_raw;
    uint8_t same_count;
} vb_board_key_hw_t;

static vb_board_key_hw_t g_keys[VB_BOARD_KEY_COUNT];
static uint8_t g_board_ready;

static void key_irq(void *arg)
{
    vb_board_key_hw_t *k = arg;
    if (k->irq_count < 0xffffu) k->irq_count++;
}

static void key_setup(vb_board_key_hw_t *k, GPIO_Port port, GPIO_Pin pin)
{
    GPIO_InitParam in_cfg;
    GPIO_IrqParam irq_cfg;

    memset(&in_cfg, 0, sizeof(in_cfg));
    in_cfg.mode = GPIOx_Pn_F6_EINT;
    in_cfg.driving = GPIO_DRIVING_LEVEL_1;
    in_cfg.pull = GPIO_PULL_UP;          /* keys are active low, 10k pull-up on board */
    HAL_GPIO_Init(port, pin, &in_cfg);
    memset(&irq_cfg, 0, sizeof(irq_cfg));
    irq_cfg.event = GPIO_IRQ_EVT_FALLING_EDGE;
    irq_cfg.callback = key_irq;
    irq_cfg.arg = k;
    k->port = port;
    k->pin = pin;
    k->has_irq = HAL_GPIO_EnableIRQ(port, pin, &irq_cfg) == HAL_OK ? 1u : 0u;
}

int vb_board_init(void)
{
    GPIO_InitParam out_cfg;
    GPIO_InitParam pa_cfg;

    memset(&out_cfg, 0, sizeof(out_cfg));
    out_cfg.mode = GPIOx_Pn_F1_OUTPUT;
    out_cfg.driving = GPIO_DRIVING_LEVEL_1;
    out_cfg.pull = GPIO_PULL_NONE;

#if VB_BOARD_HAS_LEDS
    /* LEDs off (active high): drive low before switching to output. */
    HAL_GPIO_Init((GPIO_Port)VB_BOARD_LED_STAT_PORT, (GPIO_Pin)VB_BOARD_LED_STAT_PIN, &out_cfg);
    HAL_GPIO_WritePin((GPIO_Port)VB_BOARD_LED_STAT_PORT, (GPIO_Pin)VB_BOARD_LED_STAT_PIN,
                      GPIO_PIN_LOW);
    HAL_GPIO_Init((GPIO_Port)VB_BOARD_LED_NET_PORT, (GPIO_Pin)VB_BOARD_LED_NET_PIN, &out_cfg);
    HAL_GPIO_WritePin((GPIO_Port)VB_BOARD_LED_NET_PORT, (GPIO_Pin)VB_BOARD_LED_NET_PIN,
                      GPIO_PIN_LOW);
#endif

    /* PA enable: force off (active-high PAM8302A, hardware pull-down keeps it
     * off anyway). PA23 / TEST_PD is deliberately not touched by firmware. */
    memset(&pa_cfg, 0, sizeof(pa_cfg));
    pa_cfg.mode = GPIOx_Pn_F1_OUTPUT;
    pa_cfg.driving = GPIO_DRIVING_LEVEL_1;
    pa_cfg.pull = GPIO_PULL_NONE;
    HAL_GPIO_Init((GPIO_Port)VB_BOARD_PA_PORT, (GPIO_Pin)VB_BOARD_PA_PIN, &pa_cfg);
    HAL_GPIO_WritePin((GPIO_Port)VB_BOARD_PA_PORT, (GPIO_Pin)VB_BOARD_PA_PIN, GPIO_PIN_LOW);
    /* one 10 ms debounce sample period is assumed by vb_board_keys_poll() */

#if VB_BOARD_HAS_KEYS
    memset(g_keys, 0, sizeof(g_keys));
    key_setup(&g_keys[VB_BOARD_KEY_TALK], (GPIO_Port)VB_BOARD_KEY_TALK_PORT,
              (GPIO_Pin)VB_BOARD_KEY_TALK_PIN);
    key_setup(&g_keys[VB_BOARD_KEY_WAKE], (GPIO_Port)VB_BOARD_KEY_WAKE_PORT,
              (GPIO_Pin)VB_BOARD_KEY_WAKE_PIN);
    key_setup(&g_keys[VB_BOARD_KEY_MUTE], (GPIO_Port)VB_BOARD_KEY_MUTE_PORT,
              (GPIO_Pin)VB_BOARD_KEY_MUTE_PIN);
#endif
    g_board_ready = 1u;
    return VB_OK;
}

void vb_board_led_set(vb_board_led_t led, int on)
{
#if VB_BOARD_HAS_LEDS
    GPIO_Port port;
    GPIO_Pin pin;

    if (led == VB_BOARD_LED_STAT) {
        port = (GPIO_Port)VB_BOARD_LED_STAT_PORT;
        pin = (GPIO_Pin)VB_BOARD_LED_STAT_PIN;
    } else if (led == VB_BOARD_LED_NET) {
        port = (GPIO_Port)VB_BOARD_LED_NET_PORT;
        pin = (GPIO_Pin)VB_BOARD_LED_NET_PIN;
    } else {
        return;
    }
    HAL_GPIO_WritePin(port, pin, on ? GPIO_PIN_HIGH : GPIO_PIN_LOW);
#else
    (void)led;
    (void)on;
#endif
}

void vb_board_keys_poll(void)
{
#if VB_BOARD_HAS_KEYS
    uint32_t i;

    if (!g_board_ready) return;
    for (i = 0; i < VB_BOARD_KEY_COUNT; ++i) {
        vb_board_key_hw_t *k = &g_keys[i];
        uint8_t raw;

        raw = HAL_GPIO_ReadPin(k->port, k->pin) == GPIO_PIN_LOW ? 1u : 0u;
        if (raw == k->last_raw) {
            if (k->same_count < KEY_DEBOUNCE_SAMPLES) k->same_count++;
        } else {
            k->last_raw = raw;
            k->same_count = 1u;
        }
        if (k->same_count >= KEY_DEBOUNCE_SAMPLES) k->stable = raw;
    }
#endif
}

int vb_board_key_state(vb_board_key_t key, vb_board_key_state_t *out)
{
#if VB_BOARD_HAS_KEYS
    if (out == NULL || (unsigned)key >= VB_BOARD_KEY_COUNT) return VB_ERR_INVALID_ARG;
    if (!g_board_ready) return VB_ERR_NOT_READY;
    out->pressed = g_keys[key].stable;
    out->irq_count = g_keys[key].irq_count;
    return VB_OK;
#else
    (void)key;
    (void)out;
    return VB_ERR_NOT_SUPPORTED;
#endif
}

uint32_t vb_board_reset_source(int clear)
{
    uint32_t src = HAL_PRCM_GetResetSource();
    if (clear) HAL_PRCM_ClrResetSource();
    return src;
}

/* WDG timeout values the chip offers, in milliseconds (WDG_Timeout enum). */
static const struct { uint16_t ms; WDG_Timeout value; } g_wdg_timeouts[] = {
    { 500, WDG_TIMEOUT_500MS }, { 1000, WDG_TIMEOUT_1SEC }, { 2000, WDG_TIMEOUT_2SEC },
    { 3000, WDG_TIMEOUT_3SEC }, { 4000, WDG_TIMEOUT_4SEC }, { 5000, WDG_TIMEOUT_5SEC },
    { 6000, WDG_TIMEOUT_6SEC }, { 8000, WDG_TIMEOUT_8SEC }, { 10000, WDG_TIMEOUT_10SEC },
    { 12000, WDG_TIMEOUT_12SEC }, { 14000, WDG_TIMEOUT_14SEC }, { 16000, WDG_TIMEOUT_16SEC },
};

int vb_board_wdg_start(uint32_t timeout_ms)
{
#if PRJCONF_WDG_EN
    /* platform_init() owns the watchdog when PRJCONF_WDG_EN is 1 (it runs its
     * own feed timer): the board helper must not re-arm it behind its back. */
    (void)timeout_ms;
    return VB_ERR_NOT_SUPPORTED;
#else
    WDG_InitParam param;
    uint32_t i;

    for (i = 0; i < HAL_ARRAY_SIZE(g_wdg_timeouts); ++i) {
        if (g_wdg_timeouts[i].ms >= timeout_ms) {
            memset(&param, 0, sizeof(param));
            param.hw.event = WDG_EVT_RESET;
            param.hw.timeout = g_wdg_timeouts[i].value;
            param.hw.resetCycle = WDG_DEFAULT_RESET_CYCLE;
            if (HAL_WDG_Init(&param) != HAL_OK) return VB_ERR_IO;
            HAL_WDG_Start();
            return VB_OK;
        }
    }
    return VB_ERR_INVALID_ARG;
#endif
}

void vb_board_wdg_feed(void)
{
#if !PRJCONF_WDG_EN
    HAL_WDG_Feed();
#endif
}

void vb_board_wdg_stop(void)
{
#if !PRJCONF_WDG_EN
    HAL_WDG_Stop();
    HAL_WDG_DeInit();
#endif
}

const char *vb_board_name(void)
{
    return VB_BOARD_NAME;
}
