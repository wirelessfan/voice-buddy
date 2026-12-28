# xr-buddy 板级资源清单（P0 冻结）

本目录冻结 XR872 目标板的硬件事实与来源。每项都标注来源；来源不是"目标板已确认"的项
不得被固件当作定值使用（构建时须明确报缺项或只能用 EVB/QEMU 参考值）。

## 1. 目标板与版本

| 项 | 值 | 状态 | 来源 |
|---|---|---|---|
| 目标板 | `XR-BUDDY-DBG`（EVT V2，工程 `voice-buddy-xr872-v2`） | 已确认（设计评审通过，`REVIEW_ONLY`，未回板） | `hw_design/glm_design/report.md` §1；`hw_design/glm_design/manifest.json` |
| 量产版 `XR-BUDDY-PROD` | 由 DBG 同一核心派生，裁剪调试接口 | 待设计（尚无 PCB/引脚表） | `products/xr-buddy/AGENTS.md` §3；`hw_design/workflow/07_xr_buddy_two_versions.md` |
| 主控 | XR872AT，QFN52（6×6 mm，EP 4.5×4.5 mm，16 散热过孔） | 已确认 | `hw_design/glm_design/report.md` §2 P0-01 |
| 板框 | 4 层 `JLC04161H-3313`，1.6 mm，75×55 mm；单面顶层 SMT | 已确认 | `hw_design/glm_design/report.md` §1 |

## 2. 时钟、存储、电源

| 项 | 值 | 状态 | 来源 |
|---|---|---|---|
| 主晶振（HOSC） | `Y1` 40 MHz 12 pF | 已确认（打样前工厂 EQ 与首板起振裕量待验） | `hw_design/glm_design/report.md` §3.3、§6；`bringup.md` §3.1 |
| `__CONFIG_HOSC_TYPE` | **40** | 已确认（与 QEMU 固件的 24 MHz 不同，目标板构建必须用 40） | `hw_design/glm_design/report.md` §3.3 |
| 低速时钟（LOSC） | 片内 32 kHz（`BOARD_LOSC_EXTERNAL=0`） | 已确认（无外部 32 k 晶振） | `bringup.md`（未列外部晶振）；`hw_design/glm_design/report.md` §2 |
| Flash | `W25Q64JVSSIQ`（SOIC-8，64 Mbit = 8 MB，JEDEC `0xEF4017`），4 线 QSPI（IO2/IO3 用于 BOOT2/BOOT3） | 已确认（80 MHz QSPI 稳定性待样机验证） | `hw_design/glm_design/report.md` §3.2、§6；`bringup.md` §3.3 |
| PSRAM | 未装 | 已确认（BOM 无 PSRAM；`__CONFIG_PSRAM` 不启用） | `hw_design/glm_design/report.md` §1-6（43 项 BOM 清单） |
| 供电 | 外部限流稳压 3.6–4.2 V 经 `J1`（`VBAT_IN`→`R1` 电流测量跳线→`VBAT`）；片内 LDO：`VDDIO_3V3`、`VDD_ANA_1V8`、`VDD_DIG_1V1`、`AVDD_2V8` | 已确认（电压/纹波待样机验证） | `hw_design/glm_design/bringup.md` §2 |

## 3. 引脚（目标板 EVT V2，全部来源 `hw_design/glm_design/bringup.md` §3 与 `report.md` §3）

| 功能 | 引脚 | 说明 |
|---|---|---|
| UART0 调试/烧写 | `PB00` TX、`PB01` RX（经 `J6`，3.3 V 电平，115200 或 921600） | 与 SWDIO/SWCLK 复用；`BOARD_SWD_EN=0` 时不启用 SWD |
| SWD | **禁用**（`BOARD_SWD_EN=0`），`PB02`/`PB03` 专用于 Flash IO2/IO3 | 需 SWD 时按 `report.md` §3 临时关闭 QSPI 并切 Func4 |
| QSPI Flash | `PB02` IO2/BOOT2、`PB03` IO3/BOOT3、`PB04`–`PB07` QSPI（按 SDK `xr872_evb_ai` 的 `g_pinmux_flashc`） | `FLASH_CLK` 串 `R5` 22 Ω；`J2` 短接 1-3/2-4 进入本地串口下载恢复 |
| 复位 / 下载恢复 | `SW1` 接 `RESET_N`（`CHIP_PWD`）；`J2` 跳线帽 | `bringup.md` §3.3–3.4 |
| 功放使能 `AMP_EN` | **`PA15`**（`PAM8302A`，`R14` 100 kΩ 下拉，上电默认关断） | `report.md` §3.1：固件必须用 `PA15`，不是 `PA23` |
| 测试模式保护 | `PA23` 永久 10 kΩ 下拉（`TEST_PD`），**禁止拉高/复用** | `report.md` §3.1；`bringup.md` 安全警告 3 |
| 按键 | `SW2 TALK`=`PA07`、`SW3 WAKE`=`PA08`、`SW4 MUTE_SW`=`PA09`，低电平有效（外部 10 kΩ 上拉） | `bringup.md` §3.4 |
| LED | `D1` 绿=`PA01 LED_STAT`、`D2` 红=`PA12 LED_NET`，高电平点亮 | `bringup.md` §3.4 |
| 扩展口 `J7` | I2C0 SCL=`PA19`、SDA=`PA20`（无板上拉）；`PA21`/`PA22` 为通用 GPIO | `report.md` §3.3；`bringup.md` §3.4 |
| 麦克风 | 模拟驻极体 MIC，`MICP/MICN`（`J4`，偏置由 `AVDD_2V8` 经 `R10/R11` 提供） | `bringup.md` §4.1；`report.md` §3.3 |
| 扬声器 | `SPK_P/SPK_N` BTL 接 `J5`（8 Ω/1 W，严禁接地） | `bringup.md` §4.2 |
| AEC 模拟回采 | `LINEP/LINEN` 经二阶差分 LPF（`fc≈39.8 kHz`，衰减约 20.8 dB）到 `TP11/TP12` | 仅作对照测量；产品 AEC 参考必须用 DAC 前数字 tee（`vb_aec.h` 契约），不得用 ADC 回采替代 |

## 4. 能力矩阵（目标板 EVT V2）

| 能力 | 结论 | 依据 |
|---|---|---|
| Audio Codec（内置 ADC/DAC） | 有，单路模拟 MIC + 单路 DAC + 外部 PA（`PAM8302A`） | `report.md` §3.3；`bringup.md` §4 |
| DMIC / I2S 外挂 Codec | 无（`PA21/PA22` 仅为 GPIO；未布 I2S 外设） | `report.md` §3.3 |
| WiFi | XR872 片内 2.4 GHz + 板载天线/`J3` U.FL 测试座 | `bringup.md` §4.4 |
| Flash 8 MB | 有，QSPI 4 线 | `report.md` §3.2 |
| PSRAM | 无 | BOM |
| SD 卡 / 屏幕 / 摄像头 | 无 | BOM |
| AEC 算法库 | **无**（SDK 只有 `project/example/speech/AecAsr.c` 的占位 TODO，无 `.a` 库） | `xr872-vb` 源码核查（2026-12-27） |

## 5. 未决项（不得猜值）

1. 晶振起振裕量、负阻裕量、频偏（SDD 校准）：待样机。
2. Flash 80 MHz QSPI 眼图与 XIP 稳定性、OTA 掉电恢复：待样机。
3. 50 Ω CPWG 线宽与孔环：待嘉立创工厂 EQ。
4. 各电源域纹波、Wi-Fi TX + 功放满载温升与电流：待样机。
5. MIC 灵敏度/底噪、PA THD+N、AEC LPF 实测衰减/群延迟、ERLE 与双讲：待样机。
6. `XR-BUDDY-PROD` 引脚表、BOM 裁剪与测试点：待硬件设计（当前只有规格，`hw_design/workflow/07_xr_buddy_two_versions.md`）。
7. PROD 版的 SWD 有无（可选），烧写/下载时序：待定。

## 6. 配置映射（固件构建参数）

| 参数 | 目标板 DBG (EVT V2) | QEMU 参考 | 说明 |
|---|---|---|---|
| `VB_BOARD` | `dbg` | `qemu`（默认 qtest 构建不设） | `config/board_dbg.h` / `board_prod.h` / `board_evb.h` |
| `__CONFIG_HOSC_TYPE` | `40` | `24` | 由 `config/board_<name>.h` 导出，构建必须在命令行/`.config` 一致 |
| `BOARD_SWD_EN` | `0` | `0` | `PRJCONF_SWD_EN=0` |
| 功放使能引脚 | `PA15` | EVB 参考 `PA23`（QEMU 板 `board_config.c`） | `xr872_board.c` 的 `pa_switch_ctl` |
| 调试串口 | UART0 115200 | UART0 115200 | `BOARD_UART_BAUD_RATE` |
| 日志等级 | DBG：DEBUG/INFO；PROD：WARN/ERROR | 默认 INFO | `VB_LOG_LEVEL` |

## 7. Flash 布局与恢复（P5）

冻结的 8 MB Flash 布局（boot 32 KiB、slot 0/1 各 988 KiB、sysinfo/OTA cfg 4 KiB、
scratch 64 KiB、NV 2×4 KiB、golden 1.875 MiB）和恢复方案见 `FLASH_LAYOUT.md`，
代码常量在 `../port/xr872_flash.h`。
