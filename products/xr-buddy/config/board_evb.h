/* board_evb.h — XR872_EVB_AI 官方参考板 profile（无目标板硬件时的编译/回归基线）
 *
 * 来源：xr872-vb `project/common/board/xr872_evb_ai/board_config.*`。本 profile 用于
 * 在没有 EVT V2 板时保持硬件工程可编译与 QEMU/EVB 回归；不代表目标板资源。
 */
#ifndef VB_XR872_BOARD_EVB_H
#define VB_XR872_BOARD_EVB_H

#include "board_resources.h"

#define VB_BOARD_NAME               "XR872-EVB-AI"
#define VB_BOARD_HOSC_TYPE          24           /* EVB 参考时钟；目标板为 40 */
#define VB_BOARD_SWD_ENABLED        0
#define VB_BOARD_HAS_DEBUG_UART_RX  1
#define VB_BOARD_HAS_KEYS           0
#define VB_BOARD_HAS_LEDS           0
#define VB_BOARD_HAS_EXP_I2C        1
#define VB_BOARD_LOG_LEVEL          0
/* EVB 参考板的功放使能沿用 SDK 的 PA23（xr872_evb_ai board_config.c）。 */
#undef  VB_BOARD_PA_PIN
#define VB_BOARD_PA_PIN             23u

#endif /* VB_XR872_BOARD_EVB_H */
