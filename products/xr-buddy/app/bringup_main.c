/* bringup_main.c — XR-BUDDY board bring-up entry (VB_APP=bringup, no network).
 *
 * Same platform_init() and vendor startup as the product; adds the board
 * profile self-test (LED/keys/PA/TEST_PD/reset source) and asserts the OSAL
 * on the real RTOS. Used on the EVT V2 bench before the voice app is wired:
 * UART0 115200 (J6), flash read back, reset reason, LED/keys, optional WDG.
 */
#include "bringup_probe.h"
#include "xr872_board.h"
#include "xr872_osal.h"
#include "common/framework/platform_init.h"
#include "kernel/os/os.h"
#include <stdio.h>

#ifndef VB_BOARD_WDG_TEST_MS
#define VB_BOARD_WDG_TEST_MS 0u
#endif
#ifndef VB_BOARD_HOLD_MS
#define VB_BOARD_HOLD_MS 0u
#endif

static vb_xr872_osal_t osal;

int main(void)
{
    const vb_bringup_cfg_t cfg = { VB_BOARD_WDG_TEST_MS, VB_BOARD_HOLD_MS };
    int rc;

    platform_init();
    vb_xr872_osal_init(&osal);
    rc = vb_board_init();
    if (rc == VB_OK) rc = vb_bringup_run(&cfg);
    printf("[bringup] result=%d\n", rc);
    while (1) OS_MSleep(1000);
}
