# products/xr-buddy — XR872 平台与双硬件版本规格

> 需求来源：`products/目标.txt` 与 `products/xr-buddy/需要实现两个版本.txt`。本文件是 `xr-buddy` 的硬件版本与软件配置契约，适用于在此目录工作的 AI Agent。

## 1. 两个硬件版本

| 版本 | 代号 | 定位 | 接口策略 |
|---|---|---|---|
| **调试版** | `DBG` | bring-up、驱动调试、AEC/音频/联网调优、AI 比赛验证 | 引出必要调试与扩展接口，方便焊接、测量与抓波形 |
| **量产版** | `PROD` | 嵌入玩具的量产模块 | 接口极少，仅保留最必要的**串口调试与烧写**；**SWD 可选** |

**核心原则：一套核心电路，两套接口/外设配置。** 两版必须共用同一份最小系统（主控、电源树、时钟、存储、RF、音频前端/AEC、BOOT/复位上拉下拉、去耦/ESD），差异只允许出现在调试与烧写接口及调试辅助器件上。这样固件可以共用一套，避免两版电气不等价导致软件分叉。

## 2. 共用核心（两版必须一致）

- 主控：XR872AT / XR872ET（具体型号两版相同，按 `hw_design/XR872_offical` 与选型论证确定）。
- 电源树与上电时序、PMU/LDO、VCAP、复位电路与去耦。
- 高速晶振（按 SDK 配置 24/26/40 MHz）与低功耗 32 kHz RTC 晶振（如采用）。
- 存储配置（按所选型号的内置/外置 SPI Nor Flash，两版一致）。
- WiFi 天线匹配网络、π 型匹配与净空区、ESD 保护。
- 麦克风/扬声器音频链路与 AEC 参考通道、Codec 配置。
- BOOT/RESET 的默认上下拉与进入下载模式时序。

## 3. 差异矩阵

| 项目 | `DBG` 调试版 | `PROD` 量产版 |
|---|---|---|
| 板框/布局 | 较大，留出测试与焊接空间 | 最小，适配玩具腔体与成本 |
| 调试串口 | UART0 TX/RX，经 USB-UART（如 CH340/CP2102）引出 Type-C/Micro-USB | 仅 UART0 TX（或 TX/RX 两个测试焊盘），**不板载 USB-UART** |
| SWD | 引出 SWDIO / SWCLK / GND / VCC 排针 | **可选**：测试焊盘或 0Ω 跳线隔离，默认不焊排针 |
| 烧写方式 | 串口 + BOOT/RESET 按键 | 串口焊盘 + BOOT 测试点/上电下载时序，兼容产测治具 |
| 电源调试 | 电流测量跳线/0Ω、关键电源测试点 TP | 无跳线，测试点最小化 |
| 按键与指示 | BOOT、RESET 按键；状态 LED | 仅保留产品必需的输入/指示（由玩具需求定） |
| 扩展 IO | 剩余 GPIO / I2C / SPI / PWM 排针 | 不引出，仅板内必要连接 |
| 音频接口 | 麦克风/扬声器排针 + 板载器件 | 板载器件与焊盘，不引出调试排针 |
| 天线 | 板载 PCB 天线（可留 IPEX/测试座） | 板载 PCB 天线，匹配网络与 DBG 一致 |
| BOM | 含 USB-UART、LED、排针、跳线等调试件 | 去掉全部调试件，BOM 与成本最小 |
| 丝印标识 | `XR-BUDDY-DBG v1.0` | `XR-BUDDY-PROD v1.0` |

## 4. 软件配合：一套固件，双板配置

- `sdk/` 与 `products/xr-buddy/app/` **不分叉**；板级差异集中在 `config/board_dbg.h` 与 `config/board_prod.h`，通过构建参数 `VB_BOARD=dbg|prod` 选择。
- 差异项仅限：引脚复用、调试串口使能与波特率、SWD 引脚是否复用为 GPIO、LED/按键映射、日志等级。
- `PROD` 版默认关闭详细调试日志，禁止输出密钥、对话内容或设备凭证；保留必要的串口烧写与错误码输出。
- 两版的 OTA 与低功耗行为必须一致；`PROD` 版在禁用 SWD 时仍需保证：串口烧写失败可恢复、OTA 失败可回滚、复位能稳定进入下载模式。
- 引脚/外设配置必须与 `hw_design/` 定稿的引脚表逐项一致，变更时同步更新 `config/` 与硬件文档，禁止在代码里复制引脚常量。

## 5. 推进顺序与验证

1. **先 DBG 后 PROD**：先完成 `DBG` 打样与 bring-up（电源、晶振、串口、烧写、音频/AEC、WiFi、云端对话、OTA、低功耗），冻结核心电路；再从同一原理图的共用核心派生 `PROD`，仅裁剪调试接口。
2. **QEMU / host 回归**：`products/xr-buddy/qemu/` 用于 OSAL、协议、会话与状态机的无硬件回归，不能替代真板音频/AEC/RF/功耗验证；无法实测的项标「待样机验证」。
3. **双版交付核对**：两版各自的 ERC/DRC、网表逐脚比对、Gerber/BOM/坐标与读回验证；两版共用同一网表金标准，核心网络必须一致。

## 6. AI 协作边界

- 硬件设计与两版原理图/PCB 走 `hw_design/workflow/` 流程与 `hw_design/skills/` 中的 EDA skill，不直接读写 `.eprj3` 源文件。
- 两版规格变更先改本文件与 `hw_design/workflow/07_xr_buddy_two_versions.md`，再同步 `config/` 与硬件工程。
- 遵循根 `AGENTS.md`、`products/AGENTS.md`、`sdk/AGENTS.md` 及 `products/skills/` 的软件 skill。
