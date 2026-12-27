/* bringup_probe.h — XR-BUDDY board bring-up self-test (no network).
 *
 * Runs on the application task after platform_init() and vb_board_init():
 *   - prints the board name, reset source, LED toggle, key levels/IRQ count
 *   - checks the PA enable is off (safe state) and TEST_PD stays pulled low
 *   - optional WDG reset run: when VB_BOARD_WDG_TEST_MS > 0, arms the
 *     watchdog for that timeout, waits without feeding and expects the chip
 *     to reset (the next boot reports the WDG reset source). Only use that on
 *     the DBG board; the default is off.
 */
#ifndef VB_XR872_BRINGUP_PROBE_H
#define VB_XR872_BRINGUP_PROBE_H

#include "vb_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vb_bringup_cfg {
    uint32_t wdg_test_ms;   /* 0 = do not run the WDG reset test */
    uint32_t hold_ms;       /* > 0: keep running (keys/LED loop) this long */
} vb_bringup_cfg_t;

int vb_bringup_run(const vb_bringup_cfg_t *cfg);

#ifdef __cplusplus
}
#endif

#endif /* VB_XR872_BRINGUP_PROBE_H */
