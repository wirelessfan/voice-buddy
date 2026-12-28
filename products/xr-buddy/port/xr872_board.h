/* xr872_board.h — XR-BUDDY board bring-up helpers (DBG/PROD profile).
 *
 * Thin wrappers around the vendor HAL for the fixed board resources (config/
 * board_resources.h): LED, keys with debounce/IRQ latch, WDG reset reason and
 * the safe-state rule for the PA and TEST_PD pins. Platform code only; the
 * common layer never calls these directly.
 *
 * Context: after platform_init() on the application task. IRQ callbacks only
 * latch (no blocking, no allocation). All values are pins from the single
 * board table, never literals.
 */
#ifndef VB_XR872_BOARD_H
#define VB_XR872_BOARD_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum vb_board_led {
    VB_BOARD_LED_STAT = 0, /* D1 green, PA01, active high */
    VB_BOARD_LED_NET = 1   /* D2 red,   PA12, active high */
} vb_board_led_t;

typedef enum vb_board_key {
    VB_BOARD_KEY_TALK = 0, /* SW2, PA07, active low */
    VB_BOARD_KEY_WAKE = 1, /* SW3, PA08, active low */
    VB_BOARD_KEY_MUTE = 2  /* SW4, PA09, active low (EVT: software key) */
} vb_board_key_t;

#define VB_BOARD_KEY_COUNT 3u

typedef struct vb_board_key_state {
    uint8_t pressed;        /* debounced level: 1 = pressed */
    uint16_t irq_count;     /* edges seen since init (saturating) */
} vb_board_key_state_t;

/* Initialise the board profile: LED outputs (off), key inputs with pull-up
 * and falling-edge IRQ, PA enable forced off, and the TEST_PD pin left as the
 * hardware pull-down (never driven). Returns VB_OK or a negative status. */
int vb_board_init(void);

/* LEDs: 0 = off, non-zero = on. */
void vb_board_led_set(vb_board_led_t led, int on);

/* Keys: current debounced level and edge count since init. On PROD without
 * keys both return 0 / VB_ERR_NOT_SUPPORTED. */
int vb_board_key_state(vb_board_key_t key, vb_board_key_state_t *out);

/* Poll the keys once (called from the application task every ~10 ms):
 * samples the input, applies a 3-of-3 debounce (30 ms at a 10 ms period) and
 * updates the debounced level. An IRQ edge only latches a counter; it never
 * runs application logic. */
void vb_board_keys_poll(void);

/* Reset reason latched by the chip on the last reset (PRCM CPU_RESET_SOURCE):
 * bit 0 power-on, bit 1 PMU, bit 8 WDG all-reset, bits 9..10 WDG count.
 * Cleared after read so the next boot can tell the causes apart. */
uint32_t vb_board_reset_source(int clear);

/* Watchdog: arm (MS), feed, stop. Used by the bring-up app to prove the WDG
 * reset chain; returns VB_ERR_NOT_SUPPORTED when PRJCONF_WDG_EN is 1
 * (platform_init owns the watchdog). */
int vb_board_wdg_start(uint32_t timeout_ms);
void vb_board_wdg_feed(void);
void vb_board_wdg_stop(void);

const char *vb_board_name(void);

#ifdef __cplusplus
}
#endif

#endif /* VB_XR872_BOARD_H */
