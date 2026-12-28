/* board_resources.h — 板级资源表（单一定义源，DBG/PROD/EVB 共用核心值）
 *
 * 规则（products/xr-buddy/AGENTS.md §4 / config/README.md）：
 *   - 所有引脚、时钟、外设使能只在本文件与 board_dbg.h / board_prod.h /
 *     board_evb.h 里定义；固件代码、HAL 调用处不得复制常量。
 *   - 每个值注明来源；未经样机确认的值用 VB_BOARD_UNVERIFIED(值) 标注。
 *   - 目标板（EVT V2）与 EVB 参考的差异只在接口/调试件，核心值一致。
 *   - 未冻结的项（PROD 引脚表等）用 #error 明确阻塞对应 profile，不猜值。
 */
#ifndef VB_XR872_BOARD_RESOURCES_H
#define VB_XR872_BOARD_RESOURCES_H

#include <stdint.h>

/* 选择性编译时显示未确认值的告警（不阻塞编译，符合"未确认硬件事实只阻塞对应 profile"）。 */
#define VB_BOARD_UNVERIFIED(value) (value)

/* ---- 共用核心：时钟（来源 hw_design/glm_design/report.md §3.3 / bringup.md §3.1） ---- */
#define VB_BOARD_HOSC_HZ            VB_BOARD_UNVERIFIED(40000000u)   /* Y1 40 MHz 12 pF；__CONFIG_HOSC_TYPE=40 */
#define VB_BOARD_LOSC_EXTERNAL      0u                               /* 片内 32 kHz */

/* ---- 共用核心：Flash（来源 report.md §3.2） ---- */
#define VB_BOARD_FLASH_JEDEC_ID     0xEF4017u    /* W25Q64JVSSIQ 64 Mbit */
#define VB_BOARD_FLASH_SIZE_BYTES   VB_BOARD_UNVERIFIED(8u * 1024u * 1024u)
#define VB_BOARD_FLASH_QSPI_LINES   4u

/* ---- 共用核心：UART0 调试/烧写（来源 bringup.md §3.2） ---- */
#define VB_BOARD_UART_ID            0u           /* UART0_ID */
#define VB_BOARD_UART_TX_PORT       1u           /* GPIO_PORT_B */
#define VB_BOARD_UART_TX_PIN        0u           /* PB00 */
#define VB_BOARD_UART_RX_PORT       1u           /* GPIO_PORT_B */
#define VB_BOARD_UART_RX_PIN        1u           /* PB01 */
#define VB_BOARD_UART_BAUD          115200u      /* 亦支持 921600 */

/* ---- 共用核心：功放使能（来源 report.md §3.1：AMP_EN 改配 PA15，PA23 为 TEST_PD 禁拉高） ---- */
#define VB_BOARD_PA_PORT            0u           /* GPIO_PORT_A */
#define VB_BOARD_PA_PIN             15u          /* PA15 */
#define VB_BOARD_PA_ON_LEVEL        1u           /* PAM8302A active-high: 1 = output enabled, 0 = mute */
#define VB_BOARD_PA_ON_DELAY_MS     5u
#define VB_BOARD_PA_OFF_DELAY_MS    100u
#define VB_BOARD_TEST_PD_PORT       0u           /* PA23，硬件 10k 下拉；固件不得拉高/复用 */
#define VB_BOARD_TEST_PD_PIN        23u

/* ---- 共用核心：按键/LED（DBG 有；PROD 去掉调试件） ---- */
#define VB_BOARD_KEY_TALK_PORT      0u
#define VB_BOARD_KEY_TALK_PIN       7u           /* PA07, SW2，低有效 */
#define VB_BOARD_KEY_WAKE_PORT      0u
#define VB_BOARD_KEY_WAKE_PIN       8u           /* PA08, SW3，低有效 */
#define VB_BOARD_KEY_MUTE_PORT      0u
#define VB_BOARD_KEY_MUTE_PIN       9u           /* PA09, SW4，低有效 */
#define VB_BOARD_LED_STAT_PORT      0u
#define VB_BOARD_LED_STAT_PIN       1u           /* PA01，D1 绿，高点亮 */
#define VB_BOARD_LED_NET_PORT       0u
#define VB_BOARD_LED_NET_PIN        12u          /* PA12，D2 红，高点亮 */

/* ---- 共用核心：扩展口 I2C0（J7；无板上拉） ---- */
#define VB_BOARD_I2C0_SCL_PORT      0u
#define VB_BOARD_I2C0_SCL_PIN       19u          /* PA19 */
#define VB_BOARD_I2C0_SDA_PORT      0u
#define VB_BOARD_I2C0_SDA_PIN       20u          /* PA20 */

/* ---- 共用核心：音频（来源 bringup.md §4） ---- */
#define VB_BOARD_MIC_ANALOG         1u           /* 模拟驻极体 MIC，内置 Audio ADC */
#define VB_BOARD_SPK_BTL            1u           /* PAM8302A BTL，8 Ω */
#define VB_BOARD_AEC_DIGITAL_REF    1u           /* AEC 参考 = 送 DAC 的数字 PCM tee（vb_aec.h） */

/* ---- 未确认/可选：PROD 的 SWD（AGENTS §3：可选） ---- */
#define VB_BOARD_SWD_OPTIONAL       1u
#define VB_BOARD_SWD_EN             0u           /* PB02/PB03 专用于 QSPI；DBG/PROD 默认均 0 */

#endif /* VB_XR872_BOARD_RESOURCES_H */
