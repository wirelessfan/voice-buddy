/* bringup_probe.c — XR-BUDDY board bring-up self-test (no network).
 *
 * Prerequisites: platform_init() (UART0 console, clocks, sound card registry)
 * and vb_board_init() (LEDs, keys, PA off). Prints one line per board fact,
 * toggles the LEDs, samples the keys and reports the reset source.
 *
 * Not a hardware acceptance test: pin levels, key bounce, PA timing and the
 * WDG reset chain are 待样机验证 items until the EVT V2 board is on the bench.
 */
#include "bringup_probe.h"
#include "vb_board_profile.h"
#include "xr872_board.h"
#include "kernel/os/os.h"
#include "driver/chip/hal_gpio.h"
#include <stdio.h>

static void print_reset_source(uint32_t src)
{
    printf("[bringup] reset source=0x%x (power-on=%u pmu=%u wdg-all=%u wdg-count=%u)\n",
           (unsigned)src, (unsigned)(src & 1u), (unsigned)((src >> 1) & 1u),
           (unsigned)((src >> 8) & 1u), (unsigned)((src >> 9) & 3u));
}

int vb_bringup_run(const vb_bringup_cfg_t *cfg)
{
    vb_board_key_state_t keys[VB_BOARD_KEY_COUNT];
    uint32_t start;
    uint32_t i;
    unsigned odd = 0;

    printf("[bringup] board=%s hosc=%u MHz\n", vb_board_name(),
           (unsigned)(VB_BOARD_HOSC_HZ / 1000000u));
    print_reset_source(vb_board_reset_source(1));
#if PRJCONF_WDG_EN
    printf("[bringup] WDG owned by platform_init (PRJCONF_WDG_EN=1)\n");
#endif

    /* LED outputs: alternate so a scope/LED check sees both states. */
#if VB_BOARD_HAS_LEDS
    for (i = 0; i < 4; ++i) {
        vb_board_led_set(VB_BOARD_LED_STAT, (int)(i & 1u));
        vb_board_led_set(VB_BOARD_LED_NET, (int)(!(i & 1u)));
        OS_MSleep(100);
    }
    vb_board_led_set(VB_BOARD_LED_STAT, 0);
    vb_board_led_set(VB_BOARD_LED_NET, 0);
#else
    printf("[bringup] no LEDs on this profile\n");
#endif

    /* PA enable must stay low after init (safe state: PA off). */
    printf("[bringup] PA enable pin (PA%u) level=%u (want 0 = off)\n",
           (unsigned)VB_BOARD_PA_PIN,
           (unsigned)HAL_GPIO_ReadPin((GPIO_Port)VB_BOARD_PA_PORT, (GPIO_Pin)VB_BOARD_PA_PIN));

    /* TEST_PD (PA23) is hardware pulled down; firmware never drives it. */
    printf("[bringup] TEST_PD pin (PA%u) level=%u (want 0)\n",
           (unsigned)VB_BOARD_TEST_PD_PIN,
           (unsigned)HAL_GPIO_ReadPin((GPIO_Port)VB_BOARD_TEST_PD_PORT,
                                      (GPIO_Pin)VB_BOARD_TEST_PD_PIN));

#if VB_BOARD_HAS_KEYS
    for (i = 0; i < VB_BOARD_KEY_COUNT; ++i) keys[i].pressed = 0;
    printf("[bringup] keys: talk=PA%u wake=PA%u mute=PA%u (active low, 30 ms debounce)\n",
           (unsigned)VB_BOARD_KEY_TALK_PIN, (unsigned)VB_BOARD_KEY_WAKE_PIN,
           (unsigned)VB_BOARD_KEY_MUTE_PIN);
#endif

    start = OS_GetTicks();
    while (cfg != NULL && cfg->hold_ms != 0) {
        uint32_t elapsed_ms = (uint32_t)((uint64_t)(OS_GetTicks() - start) * 1000u / OS_TickRateHz);
        if (elapsed_ms >= cfg->hold_ms) break;
        vb_board_keys_poll();
#if VB_BOARD_HAS_LEDS
        vb_board_led_set(VB_BOARD_LED_NET, (int)((elapsed_ms / 500u) & 1u));
#endif
        odd++;
        OS_MSleep(10);
    }
    (void)odd;
#if VB_BOARD_HAS_KEYS
    for (i = 0; i < VB_BOARD_KEY_COUNT; ++i) {
        if (vb_board_key_state((vb_board_key_t)i, &keys[i]) == VB_OK)
            printf("[bringup] key[%u] pressed=%u irqs=%u\n", (unsigned)i,
                   (unsigned)keys[i].pressed, (unsigned)keys[i].irq_count);
    }
#endif

    if (cfg != NULL && cfg->wdg_test_ms != 0) {
        /* Expected on the bench: the chip resets after ~wgd_test_ms and the
         * next boot prints wdg-all=1. If the line below is followed by normal
         * operation the watchdog did not fire: treat as a failure. */
        printf("[bringup] arming WDG reset test: %u ms, no feed\n",
               (unsigned)cfg->wdg_test_ms);
        if (vb_board_wdg_start(cfg->wdg_test_ms) == VB_OK) {
            OS_MSleep(cfg->wdg_test_ms + 2000u);
            printf("[bringup] WDG did not reset the chip\n");
            vb_board_wdg_stop();
            return VB_ERR_IO;
        }
        printf("[bringup] WDG test not supported in this profile\n");
    }
    printf("[bringup] done\n");
    return VB_OK;
}
