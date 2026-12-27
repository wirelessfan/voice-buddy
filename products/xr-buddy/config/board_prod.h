/* board_prod.h — XR-BUDDY-PROD（量产版）板级配置
 *
 * 规格见 products/xr-buddy/AGENTS.md §3：接口极少，仅保留必要的串口调试与烧写
 * （UART0 TX 或 TX/RX 测试焊盘），SWD 可选，去全部调试件（USB-UART/排针/LED/按键）。
 *
 * 当前状态（P0 冻结）：PROD 版 PCB/引脚表**尚未设计**（hw_design/workflow/07
 * 只定义了裁剪规则，没有实际工程）。因此 PROD profile 的板级差异项（调试串口是否
 * 带 RX、按键/LED 是否存在、SWD 焊盘）无已确认来源，禁止猜值：
 *   - 核值（时钟/Flash/PA/音频）沿用 board_resources.h，与 DBG 相同；
 *   - 接口差异项用 VB_BOARD_PROD_UNFROZEN 标注，构建时若未由实际板级表覆盖则报错。
 */
#ifndef VB_XR872_BOARD_PROD_H
#define VB_XR872_BOARD_PROD_H

#include "board_resources.h"

#define VB_BOARD_NAME               "XR-BUDDY-PROD"
#define VB_BOARD_HOSC_TYPE          40
#define VB_BOARD_SWD_ENABLED        0

/* 以下三项是 PROD 规格里"待定/可选"的项：没有硬件定稿前不允许固件假定。
 * 构建 PROD profile 时必须在构建参数里给出（例如 -DVB_BOARD_PROD_HAS_UART_RX=0），
 * 否则 #error 阻塞，避免用 DBG 的接口表冒充量产版。 */
#if !defined(VB_BOARD_PROD_HAS_UART_RX) || !defined(VB_BOARD_PROD_HAS_KEYS) || \
    !defined(VB_BOARD_PROD_HAS_LEDS)
#error "XR-BUDDY-PROD interfaces are not frozen yet (hw_design/workflow/07); define VB_BOARD_PROD_HAS_UART_RX/KEYS/LEDS from the final board table"
#endif

#define VB_BOARD_HAS_DEBUG_UART_RX  VB_BOARD_PROD_HAS_UART_RX
#define VB_BOARD_HAS_KEYS           VB_BOARD_PROD_HAS_KEYS
#define VB_BOARD_HAS_LEDS           VB_BOARD_PROD_HAS_LEDS
#define VB_BOARD_HAS_EXP_I2C        0
/* PROD 关闭详细调试日志，仅保留错误码输出（AGENTS §4）。 */
#define VB_BOARD_LOG_LEVEL          2

#endif /* VB_XR872_BOARD_PROD_H */
