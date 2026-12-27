/* board_dbg.h — XR-BUDDY-DBG（调试版，EVT V2）板级配置
 *
 * 与 PROD 共用同一份核心值（board_resources.h）；差异仅限：
 *   - 调试串口 UART0 TX/RX 经 J6 + USB-UART 引出
 *   - 按键 SW2/SW3/SW4 与 LED D1/D2、扩展口 J7 存在
 *   - 详细调试日志打开（VB_LOG_LEVEL=DEBUG）
 * 来源：hw_design/glm_design/report.md §3、bringup.md §3.4。
 */
#ifndef VB_XR872_BOARD_DBG_H
#define VB_XR872_BOARD_DBG_H

#include "board_resources.h"

#define VB_BOARD_NAME               "XR-BUDDY-DBG"
/* 构建参数：__CONFIG_HOSC_TYPE=40 与 board_resources.h 的 VB_BOARD_HOSC_HZ 对应。 */
#define VB_BOARD_HOSC_TYPE          40
/* SWD 默认禁用：PB02/PB03 留给 QSPI IO2/IO3。需要 SWD 时按 report.md §3 临时改。 */
#define VB_BOARD_SWD_ENABLED        0
/* DBG 有：调试串口 RX（烧写恢复）、按键、LED、扩展口 */
#define VB_BOARD_HAS_DEBUG_UART_RX  1
#define VB_BOARD_HAS_KEYS           1
#define VB_BOARD_HAS_LEDS           1
#define VB_BOARD_HAS_EXP_I2C        1
/* 日志等级：0=DEBUG 1=INFO 2=WARN 3=ERROR（对应 vb_log_level_t） */
#define VB_BOARD_LOG_LEVEL          0

#endif /* VB_XR872_BOARD_DBG_H */
