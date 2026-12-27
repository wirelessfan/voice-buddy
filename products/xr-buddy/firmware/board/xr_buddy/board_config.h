/*
 * board_config.h — XR-BUDDY board profile (XR872AT, EVT V2 / DBG).
 *
 * Replaces the SDK's project/common/board/xr872_evb_ai board for hardware
 * builds. The numeric pin/clock facts come from products/xr-buddy/config/
 * (board_dbg.h / board_resources.h), which is the single source; this file
 * only translates them into the symbols the vendor board.c / platform_init
 * and the board_config.c in this directory expect.
 *
 * Sources: hw_design/glm_design/bringup.md §3, report.md §3.
 */
#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include "driver/chip/hal_chip.h"
#include "driver/hal_board.h"
#include "driver/hal_dev.h"

#include "vb_board_profile.h"   /* VB_BOARD_NAME, VB_BOARD_HOSC_TYPE, VB_BOARD_SWD_ENABLED */

#ifdef __cplusplus
extern "C" {
#endif

/* ---- chip clock (common core, same values as the SDK EVB: 240 MHz CPU,
 * 192 MHz dev, 48 MHz APBS) ---- */
#define BOARD_LOSC_EXTERNAL     0
#define BOARD_CPU_CLK_SRC       PRCM_CPU_CLK_SRC_SYSCLK
#if defined(__CONFIG_CHIP_XR872)
#define BOARD_CPU_CLK_FACTOR    PRCM_SYS_CLK_FACTOR_240M
#elif defined(__CONFIG_CHIP_XR808)
#define BOARD_CPU_CLK_FACTOR    PRCM_SYS_CLK_FACTOR_160M
#endif
#define BOARD_DEV_CLK_FACTOR    PRCM_DEV_CLK_FACTOR_192M
#define BOARD_AHB2_CLK_DIV      CCM_AHB2_CLK_DIV_2
#define BOARD_APB_CLK_SRC       CCM_APB_CLK_SRC_HFCLK
#define BOARD_APB_CLK_DIV       CCM_APB_CLK_DIV_1
#define BOARD_APBS_CLK_SRC      CCM_APBS_CLK_SRC_DEVCLK
#define BOARD_APBS_CLK_FACTOR   CCM_APBS_CLK_DEV_FACTOR_48M

/* ---- UART0: console + flash download (J6, PB00 TX / PB01 RX, 3.3 V) ---- */
#define BOARD_MAIN_UART_ID      UART0_ID
#define BOARD_UART_BAUD_RATE    VB_BOARD_UART_BAUD
#define BOARD_UART_PARITY       UART_PARITY_NONE
#define BOARD_UART_STOP_BITS    UART_STOP_BITS_1
#define BOARD_UART_DATA_BITS    UART_DATA_BITS_8
#define BOARD_UART_HW_FLOW_CTRL 0

/* ---- SPI flash (same as EVB reference for the W25Q64JV: 96 MHz flashc clock,
 * dual-output read; the 80 MHz QSPI eye/stability is a sample-validation item) ---- */
#define BOARD_SPI_MCLK          (48 * 1000 * 1000)
#define BOARD_SPI_CS_LEVEL      0
#define BOARD_SPI_PORT          SPI0

/* ---- PA enable (AMP_EN -> PA15; PA23 is TEST_PD, must never be driven) ---- */
#define BOARD_PA_PORT           (GPIO_Port)VB_BOARD_PA_PORT
#define BOARD_PA_PIN            (GPIO_Pin)VB_BOARD_PA_PIN

/* Preprocessor guards used by the SDK's shared board code. */
#define BOARD_SWD_EN            VB_BOARD_SWD_ENABLED

#ifdef __cplusplus
}
#endif

#endif /* _BOARD_CONFIG_H_ */
