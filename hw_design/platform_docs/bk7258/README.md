# BK7258 官方资料与平台信息包

> 供 voice-buddy 硬件设计与 `bk-buddy` 软件移植共用；与 `workflow/08_wifi_audio_soc_candidates.md` 的 8.6–8.8 节互为索引。本目录入库**轻量、可直接查阅的官方资料**；原厂大体积 SDK 与方案仓仅本地验证，不入库。

## 1. 已入库的官方资料

| 文件 | 说明 |
|---|---|
| `BK7258_Datasheet_V2.2.pdf` | 博通集成官方 `DS-BK7258-E13 V2.2`（2025/8/4，113 页），来自[立创商城公开镜像](https://atta.szlcsc.com/upload/public/pdf/source/20251127/3E2C5A125F7501CF8881A2782356EC17.pdf)，1.43 MB；[官方 PDF](https://docs.bekencorp.com/spec/BK7258/BK7258%C2%A0Datasheet.pdf) |

## 2. 关键规格速查（以 Datasheet V2.2 为准）

| 项目 | 规格 |
|---|---|
| CPU | Arm v8-M STAR-MC1，最高 480 MHz，双精度 FPU，DSP/SIMD，16 KB ITCM + 16 KB DTCM，TrustZone，3.84 CoreMark/MHz |
| Wi-Fi | 2.4 GHz 1×1 802.11b/g/n/ax（Wi-Fi 6），20/40 MHz，MCS9，TWT、OFDMA、DL MU-MIMO、DCM、LDPC、CSI sensing；STA / SoftAP / P2P / STA+SoftAP；+20 dBm TX，-98 dBm RX；WPA3-Personal |
| 蓝牙 | Dual-mode BT 5.4（部分型号带独立低功耗收发器：QN88617 / QN6868） |
| 存储 | SiP Flash 4/8 MB，SiP PSRAM 4/8/16 MB（按型号），640 KB Share SRAM，64 KB ROM，eFuse，QSPI 扩展至 4 GB |
| 供电与功耗 | VBAT 2.5–4.35 V，片上 DC-DC + LDO、POR/BOD；Wi-Fi RX 17.5 mA；Sleep 43 µA；**Deep sleep 16 µA**；Shutdown 2.5 µA |
| 音频外设 | 1× DMIC、2× Audio ADC（按型号）、1× Mono Audio DAC、3× I2S（按型号）、1× 四段数字 EQ、1× SBC 加速器 |
| 其他接口 | 3× UART（UART0 支持串口下载）、2× SPI、2× QSPI、2× I2C、HS USB2.0、SDIO、CAN/LIN（部分）、12× PWM、12-bit AUX ADC、16× Touch、26 MHz + 32 kHz 晶振 |
| 封装与温区 | QFN88 9×9×0.9 mm；QFN68 8×8×0.9 mm / 7×7×0.9 mm；-40 ~ +85 °C；官方应用列表含 **Toy** |

**型号差异（选型必查 Datasheet Table 2-1 / 2-2）**：

| 型号 | 封装 | Flash / PSRAM | GPIO | I2S | Audio ADC | 备注 |
|---|---|---|---:|---:|---:|---|
| QFN88 顶配 | 9×9 QFN88 | 8 MB / 8 或 16 MB | 56 | 3 | 2 | 显示/摄像头接口最全，成本最高 |
| `BK7258QN6854` | 8×8 QFN68 | 4 MB / 4 MB | 46 | 3 | — | 有 I2S、无 Audio ADC；1000+ 华秋 ¥12.41 |
| **`BK7258QN6855`** | **8×8 QFN68** | **4 MB / 4 MB** | **40** | **—** | **1** | 主推性价比款；**无 I2S**，音频走 DMIC / Audio ADC + Mono DAC；1000+ ¥10.024 |
| `BK7258QN6868` | 7×7 QFN68 | 8 MB / 8 MB | 38 | 2 | 2 | 最小封装、独立 BLE 收发器；1000+ ¥14.65 |

> **硬件设计警示**：QN6855 不带 I2S，若规划外挂 I2S Codec 必须改选 QN6854 / QN6868 / QFN88；QN6855 的音频链路以 DMIC 或内置 Audio ADC（MICP/MICN）+ 内置 Mono Audio DAC 为主，参考 Datasheet 第 3 章引脚复用表（Table 3-5）逐脚核对。
>
> **AEC 选型澄清**：QN6855 仅 **1 路 Audio ADC 已足够做 AEC**——参考信号（ref）从播放侧 PCM 数字旁路取得（混音/音量/EQ 后、DAC 前），不需要第二路 ADC 回采扬声器或功放输出；只有「参考只在模拟域」的场景（模拟 AUX/Line-in 直通、外部前级驱动发声单元、模拟电话线）才需要 QN6868 / QFN88 的 2 路 Audio ADC。为抑制削波非线性，功放与喇叭须留约 6 dB headroom。详见 `products/bk-buddy/AGENTS.md` §4。

## 3. 在线文档、SDK 与工具链

| 类别 | 资源 | 链接 |
|---|---|---|
| 在线文档 | BK7258 AI 方案 / Armino SMP SDK / AIDK 硬件资料 | [AI 方案](https://docs.bekencorp.com/arminodoc/bk_ai_smp/bk7258/en/v3.1.1/index.html) · [SDK](https://docs.bekencorp.com/arminodoc/bk_avdk_smp/smp_doc/bk7258/en/v3.1.1/index.html) · [硬件参考](https://docs.bekencorp.com/arminodoc/bk_ai_smp/bk7258/en/v3.1.1/hw-reference/index.html) |
| 基础 SDK | `bekencorp/bk_avdk_smp`（Armino SMP，AP/CP 双核架构） | [GitHub](https://github.com/bekencorp/bk_avdk_smp) · [Gitee](https://gitee.com/bekencorp/bk_avdk_smp) |
| AI 整机方案 | `bk_solution_ai`（`beken_genie` / `volc_rtc` / `volc_rtc_ab`）、`bk_solution_doorbell` | [AI](https://github.com/bekencorp/bk_solution_ai) · [门铃](https://github.com/bekencorp/bk_solution_doorbell) |
| 旧版 AIDK | `bekencorp/bk_aidk` 分支 `ai_release/v2.0.1` | [GitHub](https://github.com/bekencorp/bk_aidk) |
| 编译与烧录 | BKFIL（DL_UART0）、网页烧录、Docker 镜像、Armino Bash | [BKFIL](https://dl.bekencorp.com/tools/bkfil/v4) · [网页烧录](https://connect.aclsemi.com/) · `bekencorp/armino-idk:1.5+` · [Armino Bash](https://dl.bekencorp.com/tools/arminosdk/WindowsInstaller/Armino-Bash-Setup_0.3.0.exe) |
| 硬件/社区 | AIDK 板与芯片（博通淘宝店）、开发者论坛 | [AIDK 板](https://item.taobao.com/item.htm?id=899826514287) · [芯片](https://item.taobao.com/item.htm?id=952954434009) · [论坛](https://armino.bekencorp.com/) |

**版本分界（已实测确认，必须遵守）**：`release/v3.1.1.x` = **BK7258**（AI 玩具三工程）；`release/v4.0.1.x` = **BK7259**（机器人 `beken_robot` / `make bk7259`）。SDK 与方案须锁定同一 `release/v3.1.1.x` 标签，本机已 clone 并验证 `release/v3.1.1.8`；Windows 需 `core.longpaths true` + `core.autocrlf false`。

## 4. 开放边界与价格信息

- **开放层**：整机工程、构建脚本、驱动、硬件参考与 API 头文件公开，GitHub / Gitee 可审计、可自建 CI；GitLab 仅企业客户。
- **不开放层**：AEC / NS / VAD / AGC / KWS 与第三方 SDK（声网、火山、CS2P2P、wanson ASR）以**预编译静态库 `.a` + 公开头文件**交付（`libaec.a`、`libaec_v3.a`、`libaud_ns.a`、`libaud_vad.a`、`libagc.a`、`aec.h`、`aec_v3.h`），**算法实现源码不开放**；双讲 ERLE、播放并发唤醒与打断时延需实机或原厂书面指标确认。
- **价格（2026-12-26 公开渠道）**：QN6855 1+ ¥16.65 → 1000+ ¥10.024（华秋/立创现货）；10K 估算 ¥9.0–9.6，100K 估算 ¥7.8–8.8（受 SiP 存储地板与供应端涨价约束，非公开挂牌价）。详见 `workflow/08_wifi_audio_soc_candidates.md` 8.6 与价格走势分析。
- **本地验证仓库**：`vendor/bekencorp/{bk_avdk_smp,bk_solution_ai}`（`.gitignore` 已忽略，不入库），详见 `workflow/08_wifi_audio_soc_candidates.md` 8.8。
