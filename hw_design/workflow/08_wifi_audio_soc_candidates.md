# 08 — WiFi + Audio SoC 候选调研与后续移植计划

> 调研时间：2026-12-26。目标：为 voice-buddy 的「可嵌入玩具的联网语音模块（唤醒 + 端侧 AEC/降噪 + 云端大模型对话）」建立 XR872 之外的候选芯片池，并确定 `products/<platform>-buddy/` 的移植优先级。
> 价格口径：除特别注明外均为 **2026-12 渠道现货/官网样品价**，非原厂年框价；2026 年 NOR Flash 与 PSRAM 涨价显著，实际量产 BOM 需按当季报价复核。

## 0. 核心结论

1. **真正的分水岭不是单价，而是"能否直接拿到两麦 AEC + 自定义唤醒 + 语音打断的现成工程"**。2026 年底能开箱拿到的只有两家：**乐鑫 ESP32-S3（ESP-SR V3.0）** 与 **博通集成 BK7258（Armino AIDK / 门铃方案）**。
2. **移植优先级建议**：`xr-buddy`（现有基准）→ **`esp-buddy`（ESP32-S3，P0 生态参照）** → **`bk-buddy`（BK7258，P0 性价比/音频集成度最优）** → `rtl-buddy`（RTL8726E，P1 商业级语音 DSP）→ `ws-buddy`（WS63 + GX8006 双芯，P2 国产化低成本观察）→ 低价纯云端方案（P3）。
3. **不建议把"芯片便宜"等同于"整机便宜"**：2026 年 NOR/PSRAM 涨价，带 8–16 MB 存储的方案（ESP32-S3-N16R8、BK7258 8M+8M）成本上浮明显；半导体缺存储使 C3/H2 等小容量料相对抗跌。
4. **GD32VW553 不是语音 SoC**（无 I2S、无内置音频 Codec），不要列入语音主控候选。

## 1. 选型判据（voice-buddy 专属）

| 维度 | 要求 | 说明 |
|---|---|---|
| 端侧音频前端 | AEC（全双工对话/打断）、NS、VAD、KWS | 无 AEC 就只能做按键半双工录音，体验与"打断唤醒"目标不符 |
| 麦克风与功放接口 | PDM/DMIC 或 I2S/模拟 Audio ADC，参考回采通道 | AEC 需要一路参考信号；内置 Codec 可减少外围 BOM |
| 内存 | ≥ 512 KB SRAM 或 PSRAM 支持 | 音频缓冲 + AEC + TLS + RTC 协议栈 |
| 无线 | 2.4G Wi-Fi 4 可用，**Wi-Fi 6 更抗干扰**；BLE 用于配网 | 玩具密集环境 2.4G 拥塞，Wi-Fi 6（OFDMA/TWT/BSS Coloring）优势明显 |
| 软件可移植性 | 是否有公开 SDK / OSAL 可对接 `sdk/` | 决定能否复用 `app/` 与统一注册契约 |
| 供货与成本 | 立创/华秋/JLCPCB 可查现货、封装可贴片、1k 量价 | 2026 年需同时看芯片与 Flash/PSRAM 两类价格 |

## 2. 第一梯队：可直接承接全双工语音对话（推荐移植）

### 2.1 乐鑫 ESP32-S3 → `esp-buddy`（P0，生态与算法参照）

| 项 | 参数/数据 |
|---|---|
| 内核 | 双核 Xtensa LX7 240 MHz，向量指令 + 神经网络加速 |
| 存储 | 512 KB SRAM（TCM）+ 外置 Flash/PSRAM；S3R8 / S3FN8 / S3R16V 等 SiP 变体 |
| 无线 | 2.4 GHz Wi-Fi 4 (b/g/n, HT20/40) + BLE 5.0 |
| 语音 | **ESP-SR V3.0**：1–4 麦 AFE（`AFE_TYPE_FD` / `FAR_FIELD` / `MIMO`）、AEC（SR/FD/VOIP 多模式 + `AECNET1` 神经残余回声抵消）、NSNet、VADNet1、DOA/GSC/FixBeam、多语种 `WakeNet10`、免重训 `MultiNet` 命令词 |
| AEC 开销（官方实测 @240MHz） | `FD_LOW_COST`：内部 RAM 30.9 KB + PSRAM 90 KB，6.28 ms / 32 ms 帧，CPU 19.6%；`FD_HIGH_PERF`：20.3 KB + 126.2 KB，8.08 ms / 32 ms，25.3% |
| 价格（2026-12） | 官网样品 ¥16（裸片）/ ¥19（S3R8）/ ¥20.5（S3FN8）/ ¥25（S3R16V）；研报口径批量芯片约 ¥10（2025 为 ¥8）；模组 2026 提价至 ¥15–16，WROOM-1 渠道 ¥23–33 |
| 生态 | ESP-IDF + ESP-ADF + ESP-SR + ESP-WebRTC，中文文档与开源项目数量压倒性；真实量产拆解常见 `ESP32-S3-N16R8 + NS4168` |
| 风险 | Wi-Fi 4 仅 2.4G；2026 模组与 PSRAM 涨价；大 Flash+PSRAM 料号受存储产能挤压最重 |

**定位**：第一个移植的"算法与 SDK 参照平台"。`sdk/` 的 OSAL、AEC、云端对话接口先按 ESP-IDF 跑通，再向其他平台抽象。

### 2.2 博通集成 BK7258 → `bk-buddy`（P0，性价比与音视频集成度最优）

| 项 | 参数/数据 |
|---|---|
| 内核 | ARMv8-M Star M33F 480 MHz，双精度 FPU、SIMD DSP、TrustZone |
| 存储 | 640 KB 共享 SRAM + SiP Flash 最高 16 MB + SiP PSRAM 最高 16 MB |
| 无线 | Wi-Fi 6 (2.4 GHz, 1x1, OFDMA/MU-MIMO/TWT) + BLE 5.4（LE Audio/AoA/AoD） |
| 音频/多媒体 | **2× 音频 ADC、1× 音频 DAC、1× DMIC、3× I2S**、SBC 加速器、4 频段 EQ；另有 720p H.264、JPEG 编解码、DVP 摄像头、RGB/8080 屏、USB 2.0 HS |
| 语音方案 | `bk_solution_ai`（Armino AIDK `beken_genie`）提供**端侧 AEC、NS、G711/G722、KWS 关键字打断唤醒**，直连 OpenAI / 豆包 / DeepSeek / 声网 Agora RTC / 火山引擎 RTC；`bk_solution_doorbell` 提供双向对讲 + AEC |
| 价格（华秋 2026-12-26 口径） | QN6855 (4M+4M, QFN68) 1+ ¥16.65 → 1k+ 约 ¥9.8；QN6854 (4M+4M, RGB 屏) 1+ ¥20.69 → 1k+ ¥12.41；QN6868 (8M+8M) 1+ ¥18.93；QN8868 (8M PSRAM, QFN88) 1+ ¥19.65 → 1k+ 约 ¥14.65 |
| 功耗 | Active RX 17.5 mA，Sleep 43 µA，Deep Sleep 16 µA，Shutdown 2.5 µA |
| 风险 | 社区规模远小于 ESP32；Armino 工具链（Armino Bash / Docker）需单独搭建；**方案代码与 SDK 必须严格同版本标签**（如 `release/v3.1.1.8`） |

**获取入口**：
- SDK：`https://github.com/bekencorp/bk_avdk_smp`（或 Gitee `bekencorp/bk_avdk_smp`）
- AI 方案：`https://github.com/bekencorp/bk_solution_ai`（`beken_genie` / `volc_rtc` / `volc_rtc_ab` 含 OTA A/B 双分区）
- 门铃方案：`https://github.com/bekencorp/bk_solution_doorbell`
- 注意 Windows 克隆前执行 `git config --global core.autocrlf false`，避免 CRLF 导致编译失败。

**定位**：若 voice-buddy 后续要走带屏/带摄像头的陪伴玩具，BK7258 是单芯片全包、且 1k 单价低于 `ESP32-S3+P8R8` 的优选。

### 2.3 博通集成 BK7236 → `bk-buddy` 小封装分支（P1，仅连接+语音采集）

- 同 Armino SDK（bk_idk），M33F 320 MHz，640 KB SRAM，SiP 4/8 MB Flash + 4 MB PSRAM，Wi-Fi 6 + BLE 5.4，IPSS 安全套件（TrustZone/TEE_M/国密 SM2/SM3/SM4），QFN40 5×5 mm，-40~+105 ℃。
- JLCPCB `BK7236QH4150`（C54570474）：1+ $2.62 → 1000+ **$1.57**，49 片现货。
- **重要核对项**：官方 BK7236 通用产品页的外设表未列 I2S / Audio ADC / DAC / DMIC；不同料号（QH6850 / QH4150 等）音频接口差异需以对应 datasheet 为准，选型前务必逐料号核实，不能按 BK7258 推断。

### 2.4 瑞昱 RTL8726E / RTL8730E → `rtl-buddy`（P1，高端双频/商业级语音 DSP）

| 型号 | 架构 | 无线 | 语音能力 |
|---|---|---|---|
| **RTL8726E**（Ameba Lite Plus） | 三核：Real-M300 (M55 兼容) 400 MHz + KR4 RISC-V 400 MHz + **HiFi 5 DSP 500 MHz**（8×32-bit MAC/cycle，256 KB DTCM）；512 KB SRAM + **16 MB PSRAM SiP**，QFN68 | Wi-Fi 6 (2.4G) + BT 双模 (BR/EDR + BLE) | 内置 Audio Codec、2× I2S、1× PDM、4× DMIC、3× AMIC；官方 AIVoice 支持双/三麦 AFE、通话 AEC、BF、SSL 360°、自定义唤醒词、离线 ASR |
| **RTL8730E**（Ameba Smart） | Cortex-A32 1.2 GHz + DSP，DDR3L | Wi-Fi 6 **双频 (2.4G+5G)** + BT 双模 | Linux / FreeRTOS / Zephyr，AIVoice 全功能 + MIPI DSI；适合带屏中控/机器人 HMI |

- 功耗（RTL8726E）：Deep-Sleep 57.4 µA，WoWLAN DTIM=10 1.36 mA，Active 12.7 mA。
- **价格**：公开渠道无批量芯片报价（询价制），开发板 RTL8722DM mini NT$499、RTL8735B 模组 NT$799 仅作量级参考。
- **文档口径冲突提醒**：`aiot.realmcu.com` 的 Ameba 大模型语音方案矩阵将 RTL8721Dx 列为"单麦识别模式 Y"，但 `ameba-aiot.github.io` 的 AIVoice 支持表明确写 **RTL8721Dx / RTL8720E = N，仅 RTL8726E / RTL8730E = Y**。选型以官方 AIVoice 文档为准；RTL8721Dx 不要按双麦/自定义唤醒方案评估。
- **定位**：需要 5 GHz 抗干扰、HiFi 5 DSP 商业级 3A、或未来上 Linux 带屏时启用；先向原厂/代理拿报价与 AIVoice 授权边界再决定是否建 `rtl-buddy`。

### 2.5 海思 WS63（Hi3863V100）+ 国芯微 GX8006 → `ws-buddy`（P2，双芯国产化路线）

- WS63：RISC-V 240 MHz，606 KB SRAM + 300 KB ROM + **内置 4 MB Flash**，Wi-Fi 6 (2.4G) + BLE 5.4 + 星闪 SLE 1.0，1× I2S，QFN40 5×5 mm，OpenHarmony / LiteOS；WS63E 另加 6 m 人体雷达感知。
- **单芯片无内置 Audio Codec / PSRAM**，量产 AI 玩具采用 **WS63 + 国芯微 GX8006 离线语音芯片**的双芯架构（大联大世平方案）；海思官方案例「润和小池 AI 陪伴玩具」用 WS63 + 离线语音芯片实现 5 m 远场唤醒、语音打断、自定义唤醒词、对接千问/火山引擎。
- **定位**：符合国产化与"主控+语音"双芯压 BOM 的路线，但跨芯片协同与双份工具链会增加 `sdk/` 抽象成本，排 P2 观察。

## 3. 第二梯队：低成本"Wi-Fi + 音频采集 + 云端对话"（端侧 AEC 需自补）

这些芯片单价更低，但**没有 ESP-SR / Armino AIDK / AIVoice 级别的端侧全双工 AEC 闭环**，适合按键触发、半双工上云的入门玩具；若要全双工打断，需外挂语音 DSP 或依赖云端处理。

| 芯片 | 内核/存储 | 无线/音频 | 价格（2026-12） | SDK 与边界 |
|---|---|---|---|---|
| **中科蓝讯 AB6003G** | RISC-V + DSP 扩展 200 MHz，FPU，16 Mbit Flash + 320 KB RAM，QFN48 | Wi-Fi 4 (2.4G, 1x1) + **BT 6.0 双模**，24-bit Audio Codec，内置充电，已过 WFA | 行业媒体口径 **¥1.3–1.5**（需向代理核定） | RT-Thread 体系；已展示火山引擎豆包 AI 玩具方案；2026 年计划升级版 Wi-Fi 4 + Wi-Fi 6 SoC |
| **泰芯 TXW81X**（TXW812/813/816/817/818） | 2.4G Wi-Fi + BLE 双模，内置 MJPEG 编解码与轻量端侧推理 | Audio + Video 同步处理，蓝牙配网 | CEO 公开口径 **<$1（约 ¥7 内）**，入门整机目标 10 元内 | 官方 `TXW81x_FPV-v2.5.4.7`（2026-09）新增 AI 大模型支持，原生对接豆包/DeepSeek/通义/百度/扣子等八大平台；端侧 AEC 能力需实测确认 |
| **联盛德 W801 / W801S** | XT804 240 MHz，DSP+FPU，2 MB Flash + 288 KB RAM，PSRAM 扩展最大 64 MB，QFN56 | Wi-Fi 4 + BT/BLE 4.2，1× Duplex I2S、44 GPIO、15 Touch、LCD 控制器 | ¥6.65–8.56（渠道 100+ / 1+） | `WM IoT SDK` / CDK；官方 `W80X_SDK_VOICE` 为"按键录音+图灵云"形态，**无公开端侧 AEC/唤醒套件**；社区活跃度下降 |
| **泰芯 TXW82X**（TXW826/827/828） | 双核 E804 240 MHz，内置 PSRAM | **2.4G Wi-Fi + BLE + 星闪**，模拟 Audio ADC/DAC、I2S、PDM；MIPI CSI + ISP + H.264 + MIPI DSI | 未公开批量价 | `TXW82x_FPV-v2.7` 含 AI 语音/视觉示例与 `TXSDK LLM 开发指南`；面向带屏/带摄像头设备，比 TXW81X 更重 |
| **博通集成 BK7252N** | 32-bit MCU 160 MHz，544 KB SRAM + 4 MB SiP Flash（**无 PSRAM**），QFN40/48 | Wi-Fi 4 + BLE 5.2，16-bit Audio ADC + Mono DAC + 4 段 EQ，**内置 200 mA 锂电充电器** + 双 Balun；Deep Sleep 16 µA，Active RX 42 mA | 批量芯片需代理核价（无 PSRAM 抗涨价；开发板约 ¥150） | 奥嘟比+火山豆包入门 AI 玩具已商用；适合按键/轻量 VAD 半双工上云（契合 `vb_pipe+vb_vad+vb_adpcm`），与 BK7258 的 Armino SMP 3.1.x 有 SDK 代差 |
| **博流智能 BL616 / BL618**（安信可 `Ai-M61-32S` 模组） | 32-bit RISC-V 320 MHz，可选 SiP 2–8 MB Flash / PSRAM | Wi-Fi 6 + BLE 5.3 + 802.15.4，内置 **Audio Codec** | 过认证模组 `Ai-M61-32S` 零售约 ¥14.8、开发板约 ¥37 | `bouffalo_sdk` 全开源，原生 FreeRTOS + lwIP + mbedTLS + CMake，小批量免调 RF；短板是无开箱商业级 AEC/KWS，适合半双工语音 + 桌面时钟礼品 |
| **杰理 AC791N**（AC7911 / AC7913 / AC7916） | 双核 320 MHz 浮点 DSP | Wi-Fi 4 + 双模蓝牙 5.0，全集成 Audio ADC/DAC + RGB 推屏 + 摄像头 | 行业极致低成本（AC7911 社区口径低至 ¥1.6 档，具体 SiP 料号需代理核价） | Gitee 公开 `Jieli-Tech/fw-AC79_AIoT_SDK`，明确基于 FreeRTOS + lwIP + mbedTLS，比闭源 AB6003G 更易对接 `voice-buddy`；需适配私有工具链与 `board_79xx_cfg.h` |

> 补充：RiseLink **BK7239N**（22 nm、QFN40 3×3 mm、Wi-Fi 6 + BLE，DTIM10 约 45 µA）是极致低功耗连接 MCU，适合做独立从机/传感器节点，不作为语音主控。

## 4. 明确排除 / 仅观察

| 型号 | 结论 |
|---|---|
| **兆易 GD32VW553** | 160 MHz RISC-V、2/4 MB Flash + 320 KB SRAM、Wi-Fi 6 + BLE 5.2、宽温 −40~105 ℃；**I2S 数为 0，未列 Audio Codec / DMIC**，是连接 MCU 不是语音 SoC，排除 |
| **ESP32-C3 / C5 / C6** | 乐鑫选型表明确仅支持**单麦基础采集**，不支持多麦 AEC；C5/C6 的 5 GHz/双频优势适合纯连接，不适合本产品主芯片 |
| **ESP32-S31** | 2026-05 新品，双核 RISC-V 320 MHz、512 KB SRAM + 16/32 MB PSRAM、60 GPIO，官网样品 ¥30–34（研报称批量约 ¥10）；`ESP32-S31-Korvo-1` 双麦开发板 ¥399。生态尚新，列 P2 观察 |
| **BK7259**（RiseLink） | 2026 发布，双 Cortex-M55 + Ethos-U65 NPU 0.3 TOPS、Wi-Fi 6 + BT 6.0 + 802.15.4（Matter/Thread）、Audio ADC/DAC、维持电流 <60 µA；仍基于 Armino SDK。面向下一代端侧 AI/带屏机器人，价格未公开，列 P2 观察 |
| **ESP32-P4** | 400 MHz RISC-V、无 Wi-Fi/BT，需外挂连接芯片，不作为单芯片首选 |
| **博通集成 BK7256** | 双核 RISC-V 320 MHz、512 KB SRAM + 4 MB Flash + **8 MB SiP PSRAM**、Wi-Fi 6 + BT 5.2、1×Audio ADC/DAC + 1×I2S、QFN68；Active RX 63 mA（远高于 BK7258 的 17.5 mA），带 8 MB PSRAM 成本不占优且非当前 AI 玩具主力分支，**不建议新立项** |

## 5. 移植计划（对齐 `products/AGENTS.md` 平台矩阵）

| 顺序 | 目录 | 目标芯片/方案 | 目标与验收门槛 |
|---|---|---|---|
| 1 | `xr-buddy/` | XR872 / XR872AT | 已完成 DBG/PROD 双版本规格；先跑通 OSAL、WiFi/lwIP、voice/AEC 与云端对话最小闭环，把可复用契约沉淀到 `sdk/` |
| 2 | `esp-buddy/` | **ESP32-S3（S3R8 / S3FN8 起）** | 用 ESP-IDF + ESP-SR V3.0 验证 1–2 麦 AFE/AEC + WakeNet10 + 语音打断；作为 `sdk/` 接口与 `linux-buddy` CI 回归的第二个实现 |
| 3 | `bk-buddy/` | **BK7258（QN6855 / QN8868）** | 基于 `bk_avdk_smp` + `bk_solution_ai` 同版本标签，验证端侧 AEC/NS/KWS、火山 RTC、OTA A/B；评估 1k 成本与双屏扩展 |
| 4 | `rtl-buddy/` | RTL8726E（AIVoice） | **先完成询价与授权确认**；再验证 HiFi 5 DSP 侧 2 麦 AEC/BF/自定义唤醒与 FreeRTOS 主核集成 |
| 5 | `ws-buddy/` | WS63 + GX8006 | 评估双芯协同、星闪配网与 OpenHarmony/LiteOS 下的 `sdk/` 适配成本 |
| 6 | 按需 | AB6003G / TXW81X / W801 | 仅在成本压到入门档、且接受云端/半双工或外挂语音 DSP 时启动；对应 `ab-buddy` / `tx-buddy` / `wm-buddy` |
| 常驻 | `linux-buddy/` / `win-buddy/` | host | 构建、协议/状态机回归与调试工具，不替代真板音频/AEC/RF/功耗验证 |

**统一移植验收门槛（任一平台进入量产候选前必过）**：
1. `port/` 实现 `sdk/AGENTS.md` 的 OSAL / WiFi / audio-aec / PM / OTA 注册契约，`app/` 零改动切换平台；
2. 真板全双工：播放 TTS 时近端可唤醒并可打断，AEC 回声抑制达标（参考瑞昱声学回采门槛：100 Hz THD≤10%、200–500 Hz≤6%、500 Hz–8 kHz≤3%、气密性 >15 dB）；
3. 音频链路端到端延迟与丢包可测，弱网重连/唤醒后音频与 WiFi 自动恢复；
4. OTA 签名校验 + 双分区/回滚 + 断点续传，见 `voice-buddy-ota-lowpower`；
5. 核心网表逐脚一致、ERC/DRC 0 错，DBG/PROD 双版本电气等价（见 `07_xr_buddy_two_versions.md`）；
6. 无密钥入库，VPS 网关地址与鉴权仅经构建参数/环境变量注入。

## 6. 数据口径与风险声明

- 本表综合官网产品页、官方 SDK 仓库、立创/华秋/JLCPCB 渠道页与行业研报，**渠道现货价 ≠ 原厂年框价**；乐鑫 2026 年提价与"渠道现货 ¥18"分属不同价格线。
- 2026 年 NOR Flash（上半年合约价 +100%~120%）与 DRAM/PSRAM 大幅涨价，直接推高带大存储的 S3/BK7258 模组成本；等降价不可作为排期假设。
- AB6003G、TXW81X 单价来自行业媒体/厂商公开口径，**下单前必须向代理复核**；瑞昱、BK7259 无公开批量报价。
- 所有 AEC/KWS 能力宣称以官方 SDK 示例为准，最终以**自研板真板全双工实测**为准；不同厂商的"AEC"在滤波器长度、NLP 激进度、双麦支持上差异很大。

## 7. 主要参考来源

- 乐鑫：ESP32-S3 产品页 `https://www.espressif.com/zh-hans/node/4994`、ESP-SR 用户指南 `https://docs.espressif.com/projects/esp-sr/zh_CN/latest/index.html`、AEC 文档 `https://github.com/espressif/esp-sr`、LLM 方案 `https://docs.espressif.com/projects/esp-techpedia/zh_CN/latest/esp-friends/solution-introduction/ai/llm-solution.html`
- 博通集成：BK7258 `https://www.bekencorp.com/index/goods/detail/cid/60.html`、BK7236 `https://www.bekencorp.com/index/goods/detail/cid/61.html`、`https://github.com/bekencorp/bk_solution_ai`、`https://github.com/bekencorp/bk_solution_doorbell`、`https://github.com/bekencorp/bk_avdk_smp`、`https://docs.bekencorp.com/spec/BK7259/BK7259_Datasheet.pdf`、`https://www.riselink.ai/`
- 瑞昱：`https://aiot.realmcu.com/zh/product/rtl8726e.html`、`https://aiot.realmcu.com/zh/solution/hmi.html`、`https://aiot.realmcu.com/zh/solution/asr.html`、`https://ameba-aiot.github.io/ameba-iot-docs/freertos/cn/latest/rst_rtos/4_ai_voice/1_ai_voice_toprst_cn.html`
- 海思：WS63 `https://www.hisilicon.com/cn/products/connectivity/short-range-iot/wifi-nearlink-ble/ws63`、`https://docs.hisilicon.com/projects/fbb_ws63/master`、案例库 `https://developers.hisilicon.com/cn/caselibrary/runhe_xcaipbwj`
- 中科蓝讯：AB6003G `https://www.bluetrum.com/product/showproduct.php?id=92`、`https://www.bluetrum.com/news/shownews.php?id=377`
- 泰芯：`https://www.taixin-semi.com/zh/news/ai-soc`、`https://taixin-semi.com/zh/downloads`、`https://taixin-semi.com/zh/docs/txw81x/latest/TXW81x%20SDK%E9%80%89%E5%9E%8B%E8%A1%A8`
- 联盛德：W801 `https://www.winnermicro.com/html/1/156/158/569.html`
- 兆易：GD32VW553 开发板与 SDK 资料 `https://lckfb.com/`

## 8. 产品部署总得分（价格 30% / WiFi 10% / 语音 25% / 体积·模组 20% / 开发容易度 5% / 低功耗 10%）

**模型定义**：面向产品部署的相对得分，**越高越优**；六项均归一到「候选池内最优 = 10 分」的同一标尺，语音合并为单一维度（不再重复计分）。

| 维度 | 权重 | 标尺（池内最优 = 10 分） |
|---|---:|---|
| 价格 | **30%** | `10 × C_min / C_i`，`C_min = ¥1.50`（AB6003G，1k 量「芯片+必需存储/音频外围」方案价，不含扬声器/电池/功放等共通件） |
| WiFi 基础能力 | **10%** | 按 Wi-Fi 代际·频段·OFDMA/MU-MIMO/TWT·射频前端集成与共存相对折算；**RTL8730E**（唯一 2.4G+5G 双频 Wi-Fi 6）= 10 |
| 语音能力 | **25%** | 端侧全双工 AEC / 降噪 / 自定义唤醒 / 播放中打断完整度；**ESP32-S3**（ESP-SR V3.0 全链路 + AECNET1）= 10 |
| 体积·模组适配 | **20%** | 封装面积、SiP 集成度与模组/开发板可得性；**BK7236**（QFN40 5×5 + SiP 存储 + Armino 模组）= 10 |
| 开发容易度 | **5%** | 工具链、文档、社区与现成工程；**ESP32-S3**（IDF/ADF/社区）= 10 |
| 低功耗 | **10%** | 深睡/关断电流、DTIM/TWT 省电、电源管理集成与低功耗语音唤醒可行性；**BK7259**（deep sleep0 2.5 µA + 3×Buck + NPU 常开唤醒）= 10 |

**部署总得分 = 价格×0.30 + WiFi×0.10 + 语音×0.25 + 体积×0.20 + 难度×0.05 + 低功耗×0.10**，满分 10。

> **价格可信度提醒**：本表价格列含媒体/估值口径，AB6003G ¥1.50 与 TXW81X ¥7.00 在立创/华秋均无公开报价，ESP32-S3 ¥16.00 为裸芯片样品价而非全方案价。详见 **8.6 价格口径复核与敏感性**，决策前请以 8.6 的报价核实清单为准。

| 排名 | 芯片 / 方案 | 1k 方案成本 | 价格分 (30%) | WiFi 分 (10%) | 语音分 (25%) | 体积·模组 (20%) | 难度分 (5%) | 低功耗分 (10%) | **部署总得分** |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 | **中科蓝讯 AB6003G** | ¥1.50 | **10.00** | 6.80 | 5.00 | 9.47 | 6.00 | 8.00 | **7.92** |
| 2 | **博通集成 BK7258** | ¥9.80 | 1.53 | 9.00 | 9.50 | 9.47 | 7.50 | 9.00 | **6.90** |
| 3 | **乐鑫 ESP32-S3** | ¥16.00 | 0.94 | 7.20 | **10.00** | 9.47 | **10.00** | 9.50 | **6.85** |
| 4 | **瑞昱 RTL8726E** | ¥20.00（估值） | 0.75 | 9.00 | 9.50 | 7.37 | 4.50 | 7.00 | **5.90** |
| 5 | **乐鑫 ESP32-S31** | ¥18.00（估值） | 0.83 | 9.50 | 7.00 | 7.89 | 7.00 | 7.50 | **5.63** |
| 6 | **博通集成 BK7259** | ¥28.00（估值） | 0.54 | 9.00 | 7.00 | 7.37 | 6.00 | **10.00** | **5.59** |
| 7 | **海思 WS63 + 国芯微 GX8006** | ¥10.00（估值） | 1.50 | 9.20 | 8.00 | 6.32 | 5.00 | 6.50 | **5.53** |
| 8 | **博通集成 BK7236** | ¥12.80 | 1.17 | 8.80 | 4.00 | **10.00** | 7.00 | 8.50 | **5.43** |
| 9 | **泰芯 TXW81X** | ¥7.00 | 2.14 | 6.20 | 5.00 | 8.95 | 6.00 | 7.00 | **5.30** |
| 10 | **瑞昱 RTL8730E** | ¥40.00（估值） | 0.38 | **10.00** | 9.50 | 3.68 | 4.00 | 4.00 | **4.83** |
| 11 | **联盛德 W801** | ¥8.50 | 1.76 | 6.00 | 3.00 | 6.84 | 5.00 | 6.00 | **4.10** |

> **WiFi 分锚点**：RTL8730E 10（双频 Wi-Fi 6）、ESP32-S31 9.5（Wi-Fi 6 + BLE 5.4 + 802.15.4 + 千兆 MAC）、WS63 9.2（Wi-Fi 6 + BLE 5.4 + 星闪 SLE）、BK7258 / BK7259 / BK7236 / RTL8726E 9.0 上下（Wi-Fi 6 2.4G）、ESP32-S3 7.2 / AB6003G 6.8（Wi-Fi 4 2.4G）、TXW81X 6.2 / W801 6.0（入门 Wi-Fi 4）。
>
> **低功耗分锚点（公开 datasheet / 官方口径）**：BK7259 10.00（deep sleep0 2.5 µA、sleep 70 µA @ DTIM10、shutdown 1 µA、Active RX 17.5 mA、3×Buck + LDO、NPU 可低功耗常开 KWS）；ESP32-S3 9.50（deep-sleep 7 µA、light-sleep 380 µA、ULP RISC-V 唤醒，短板是 Wi-Fi RX 88 mA 峰值且无 TWT）；BK7258 9.00（deep sleep 16 µA、sleep 43 µA、shutdown 2.5 µA、Active RX 17.5 mA、Wi-Fi 6 TWT + 内置 Buck/LDO）；BK7236 8.50（deep sleep 5.0 µA、低压待机 50 µA、shutdown 1.0 µA、Active RX 15 mA、iTWT；BK7236N 更低至 0.8 µA，但无完整音频链路）；AB6003G 8.00（内置充电 + PMU + 官方「低功耗待机监听」唤醒，但**无公开深睡电流与 TWT 数据**，待实测）；ESP32-S31 7.50 / TXW81X 7.00（新品与入门料公开功耗数据不足，保守估值）；RTL8726E 7.00（deep sleep 57.4 µA、WoWLAN DTIM10 1.36 mA、Active 12.7 mA，三核启动底电流偏高）；WS63+GX8006 6.50（双芯双电源域，SLE 低功耗但协同唤醒复杂、无公开深睡电流）；W801 6.00；RTL8730E 4.00（A32 1.2 GHz + DDR3L 自刷新 + 双频 Wi-Fi，不适合电池玩具）。
>
> 价格估算均按 1k 量、含必需存储与音频外围；带「估值」的询价料待原厂/代理报价确认。排除项：**GD32VW553**（无 I2S/Codec，属连接 MCU）、**ESP32-C3/C5/C6**（不支持多麦 AEC）。

### 8.1 模型解读：价格回升到 30%、语音合并为 25%、新增低功耗 10%

相对上一版（价格 25% / WiFi 10% / 语音 35% / 体积 20% / 难度 10%）的变化：价格 **+5%**、语音 **−10%**、难度 **−5%**、新增低功耗 **+10%**。结果是 AB6003G 重新拉开差距，而全双工前三的内部顺序发生反转：

| 方案 | 上一版（价格 25%，语音 35%） | 本版（价格 30%，语音 25%，低功耗 10%） | 变化 |
|---|---:|---:|---:|
| AB6003G | 7.42 | **7.92** | +0.50（价格满分权重回升，低功耗 8.00 亦不弱） |
| BK7258 | 7.25 | **6.90** | −0.35（语音降权损失大于低功耗增益） |
| ESP32-S3 | 7.35 | **6.85** | −0.50（语音/难度降权，深睡 7 µA 未完全抵消） |

**前三名 7.92 / 6.90 / 6.85**：AB6003G 凭 ¥1.50 与 10.00 价格分领先约 1 分，语音短板（5.00）在权重下调后不再足以拉平；但它的全双工 AEC/打断仍未证实（详见 8.4），且低功耗 8.00 建立在「无公开深睡电流」的保守估计上，因此仍属于**成本赌注**而非可直接立项的全双工主力。

全双工方案内部，**BK7258 (6.90) 首次超过 ESP32-S3 (6.85)**：新增的低功耗维度（9.00 vs Wi-Fi 6 TWT + 17.5 mA Active RX + 内置 Buck）抵消了 ESP32-S3 在语音与生态上的优势，对数价格口径下差距进一步拉开到 0.33 分（见 8.2）。

### 8.2 敏感性对照：价格改用对数归一化

线性倍率把 ¥1.5–¥40 压成 10–0.38 分。若价格分改用对数归一化 `10 × ln(C_max/C_i) / ln(C_max/C_min)`（同样最低价 10 分，其余维度不变）：

| 方案 | 对数价格分 | 对数口径总得分 | 线性口径总得分 |
|---|---:|---:|---:|
| **AB6003G** | 10.00 | **7.92** | 7.92 |
| **BK7258** | 4.28 | **7.73** | 6.90 |
| **ESP32-S3** | 2.79 | **7.40** | 6.85 |
| WS63+GX8006 | 4.22 | 6.35 | 5.53 |
| RTL8726E | 2.11 | 6.31 | 5.90 |
| TXW81X | 5.31 | 6.25 | 5.30 |
| BK7236 | 3.47 | 6.12 | 5.43 |
| ESP32-S31 | 2.43 | 6.11 | 5.63 |
| BK7259 | 1.09 | 5.75 | 5.59 |
| W801 | 4.72 | 4.98 | 4.10 |
| RTL8730E | 0.00 | 4.71 | 4.83 |

**共同结论**：① 两种口径下前三名都是 AB6003G / BK7258 / ESP32-S3，AB6003G 始终第一；② 全双工主选在两种口径下均为 **BK7258 > ESP32-S3**，对数口径 BK7258 领先 0.33 分、线性口径微胜 0.05 分；③ 低功耗维度把 BK7259（10.00）推到第 6，但其 ¥28 估值与 QFN128 体积限制了对电池玩具的适配。

### 8.3 对应的部署与移植顺序

| 顺序 | 方案 | 部署总得分 | 动作 |
|---|---|---:|---|
| 1 | `ab-buddy`（AB6003G） | **7.92**（对数 7.92） | **最高优先级成本与低功耗验证**：真板测 AEC/打断 + 深睡电流；两项通过即凭 ¥1.50 成为量产主力（详见 8.4） |
| 2 | `bk-buddy`（BK7258） | 6.90（对数 **7.73**） | **全双工首发主选**：新权重下首次反超 ESP32-S3；Wi-Fi 6 TWT、16 µA deep sleep、SiP 与 Armino AIDK 现成 |
| 3 | `esp-buddy`（ESP32-S3） | 6.85（对数 7.40） | **算法与生态基准**：语音与难度双满分、7 µA deep sleep，用作 `sdk/` 契约与 CI 参照 |
| 4 | `rtl-buddy`（RTL8726E） | 5.90 | 先完成询价与 AIVoice 授权确认，再验证 HiFi 5 DSP 双/三麦 |
| 5 | `esp32-s31` / `ws-buddy` / `bk7259` | 5.63 / 5.53 / 5.59 | Wi-Fi 6 多协议新品 / 国产化双芯 / 极致低功耗 NPU，按需启用 |
| 6 | `bk7236` / `tx-buddy` / `wm-buddy` | 5.43 / 5.30 / 4.10 | 仅在成本压到入门档、且接受半双工上云或外挂语音 DSP 时启动 |

### 8.4 AB6003G 语音能力核实：确实是玩具级，够不够用取决于交互范式

**硬件底子（蓝讯官网产品页 + datasheet 摘录）**：32 位 RISC-V **200 MHz，带 DSP 指令扩展与 FPU**（注意是主核指令扩展，**不是独立 DSP 核**）；内置 **16 Mbit Flash + 320 KB RAM**；**1 路音频 ADC（单端/差分 MIC 放大，差分 SNR 99 dB）+ 2 路音频 DAC**，硬件解码 MP3/AAC/SBC；1×I2S 可外挂数字麦/Codec，QFN48 6×6，内置充电。

**官方 AI 玩具方案明确具备的语音能力**：预设唤醒词（如"小 X 小 X"）低功耗待机监听、语音识别（上云 ASR）、语音合成（童趣 TTS）、多轮对话与上下文管理，已对接豆包 / 百度智能云 / 通义千问；现场演示了"语音唤醒 + 多轮对话"。这说明它**不是哑芯片**，"玩具级语音"是成立且已量产的。

**但全双工关键能力均无官方证据**：

| 能力 | 核实结论 |
|---|---|
| 本地 AEC / 硬件降噪 | 蓝讯官方资料**未声明**；"支持本地 AEC + 云端打断"只出现在第三方代理商页面，属待核实口径 |
| 播放 TTS 时唤醒 / 随时打断 | 官方仅描述"低功耗待机监听"（非播放态），未提 barge-in、全双工、打断时延；代理商所谓"云端打断"通常意味着数百毫秒至秒级响应 |
| 端侧算力定位 | 无 TOPS/MACs 指标。中科蓝讯自家更高档是**讯龙四代 CPU 多核+DSP 多核+NPU**、BT895X（HiFi 4 DSP @270 MHz）；AB6003G 明显低于该档。单核 200 MHz / 320 KB RAM 同时跑 AEC+VAD+KWS+TTS 解码+Wi-Fi 协议栈，工程裕量存疑 |
| 麦克风配置 | 片内仅 1 路 MICIN_P/N，**无 DMIC 阵列接口**；双麦 AEC/波束成形需经 I2S 外挂，进一步吃 RAM 与算力 |

另需注意代理商规格页与官网数据冲突（代理商标 Wi-Fi TX +20.4 dBm，官网仅给蓝牙 +12.5 dBm；datasheet 多项 RF 指标仍为 TBD），选型以官网与正式 datasheet 为准。

**够用性判断**：

- **够用**：唤醒词触发 → 半双工问答 → TTS 播放的入门 AI 玩具/故事机/陪伴摆件。芯片级三合一 + 内置充电 + 2 MB Flash，BOM ¥1.3–1.5 的量产优势无可替代，这是它的真实甜点区。
- **不够 / 未证实**：voice-buddy 定义的"播放 TTS 时近端可唤醒并实时打断、双麦远处拾音、边听边说"。要立项必须先向原厂/方案商拿到 **AEC 算法库与 ERLE/双讲实测、播放期间 KWS 并发误唤醒率、端侧或云端打断的端到端时延**；拿不到就按 8.1 的处理退出全双工主选，回到 **BK7258 / ESP32-S3**（第三方对比口径分别有 340 ms 快速打断与 <300 ms 本地唤醒）。

**待原厂书面确认清单**：① datasheet 是否含 AEC/降噪/唤醒章节；② 神经网络加速器 MACs/GOPS 与内存占用；③ 本地唤醒词数量、误唤醒率（次/天）、唤醒时延、播放期间是否持续运行；④ AEC 是否提供本地算法库及 ERLE/双讲指标；⑤ 打断判定在端侧还是云侧、端到端时延。


### 8.5 AB6003G 官方 SDK 完整度核实：闭源方案包，非公开开发生态

**公开可得性结论**：截至 2026-12，**没有面向公众开放的 AB6003G SDK 代码仓库或完整 API 文档**。与 ESP-IDF（GitHub 全开源）、Armino（`bk_avdk_smp` / `bk_solution_ai` 公开）、Ameba（公开 SDK）不同，AB6003G 属于「联系原厂/代理获取方案包」的闭源 Turnkey 模式，这对 `sdk/` 跨平台抽象与自主移植影响很大。

| 维度 | 核实结果 | 证据来源 |
|---|---|---|
| SDK 分发 | 官网 Wiki《第一次使用指南》写「获取最新的 SDK 软件开发包」，**无公开下载链接**；开发板与 xlink 小板均需「联系我司业务或代理商获取」 | 蓝讯官网 Wiki `help:guide:first:第一次使用指南` |
| 公开仓库 | Gitee `bluetrum/bluetrum_sdk` 与 `bluetrum-sdk.readthedocs.io` 是 **AB32VG1 等蓝牙音频线的 RT-Thread BSP**（文档指向 `ab32vg1-example`），不是 AB6003G Wi-Fi 线；GitHub/Gitee 未检索到 AB6003G 开源 SDK 或示例 | Gitee 仓库与 ReadTheDocs 目录 |
| 文档访问 | 蓝讯 Wiki 首页 `doku.php?id=start` 返回「拒绝授权：您尚未登录」，仅工具页（IDE / Downloader / 第一次使用指南）可匿名访问；AB6003G 官网只有产品页与 datasheet PDF | `bluetrum.com/wiki` |
| 工具链 | Code::Blocks + 私有 `rv32-toolchain`（v1.5.7–1.5.9）或 `riscv64-unknown-elf-gcc`；xmaker 生成 `res.bin` / `xcfg.bin`，与用户 `app.bin`、原厂固定 `header.bin` / `updater.bin` 打包成 `.dcf`；Downloader v3.6.1 烧录；串口 0 默认单线、终端无回显，需在 Downloader 中看日志 | 蓝讯 Wiki `sw_tool:ide:start` / `sw_tool:downloader`；第三方 SDK 构建笔记 |
| 闭源边界 | 平台库与蓝牙/Wi-Fi 协议栈以静态库形式链接；Downloader 存在**加密狗授权**，`.xcfg.xm` 用 `keep` 字段保存产测参数与「算法授权码」；中断服务例程必须放 RAM 段（`IRQ in Flash` overflow） | Downloader 更新日志、Gitee `bluetrum_sdk` 注意事项、SDK 构建分析 |
| 方案与算法 | 原厂提供 AI 玩具 Turnkey 方案（预设唤醒词 + 上云 ASR/TTS + 豆包/百度/通义），代理商打「免费方案开发」；**AEC/打断是否随 SDK 开放、能否自定义唤醒词与端侧算法，均无公开 API 文档或授权说明** | 蓝讯官网新闻、代理商页面 |

**对 voice-buddy 的实际影响**：

1. **开发难度分 6.00 偏乐观**。当前 6.00 是按「公开资料 + RT-Thread 体系」给的，但未计入「SDK 需商务获取 + 闭源静态库 + 加密狗/算法授权 + 无公开 API 文档」。若把 SDK 可得性纳入难度维度，AB6003G 的实际难度分应低于 6.00（与 RTL8726E 4.50 的询价/授权门槛更接近）；不过按当前权重难度仅占 5%，总分变化有限（最多约 −0.1），**不改变 7.92 的名义第一**。
2. **不适合作为 `sdk/` 抽象的第一个打通平台**。voice-buddy 要求 OSAL/WiFi/voice 三层接口可自行实现并在 host/CI 回归；AB6003G 只能对接原厂封装 API、无法审计或修改协议栈与算法库，会形成对方案商的高度依赖。
3. **可作为量产降本的第二阶段选项**：走「原厂/代理 Turnkey 方案 + 端侧应用层定制」，而非自主移植。立项前必须向代理/原厂书面确认 5 件事：① SDK 包版本与获取条件（是否签 NDA、是否需采购量承诺）；② Wi-Fi/BT/音频驱动 API 文档与可改范围；③ AEC/KWS 算法库是否提供、授权费与 ERLE/打断指标；④ 加密狗与产测/量产烧录授权方式；⑤ 是否支持自定义云端网关地址（对接 voice-buddy VPS 而非锁定厂商云）。

### 8.6 价格口径复核：AB6003G 的「¥1.50」到底可不可信？

**结论先行：不是算错，而是「价格口径不统一 + 最低价本身没有公开报价」。** 重新核对 2026-12-26 的立创/华秋/官网公开价格后，表中 ¥1.50 属于**行业媒体口径的目标价**，无法在公开现货渠道验证；而其余方案的价格多数是**可查的实际 1k 报价或官方样品价**，且部分未把必需外挂存储/音频前端计入，造成归一化分母被不成比例地放大。

| 方案 | 表中价格 | 2026-12-26 公开核实结果 | 证据等级 |
|---|---:|---|---|
| **AB6003G** | ¥1.50 | 立创商城搜索 `AB6003G` **0 条商品**；华秋商城 `AB6003G` / `AB6003` 均 **0 条**；官网仅有产品页与 datasheet，无报价；¥1.3–1.5 仅见行业媒体口径 | **D：媒体/目标价，无公开报价** |
| **BK7258** | ¥9.80 | 华秋 `BK7258QN6855`（4M+4M，QFN68）**1000+ ¥10.024**；`QN6854` 1000+ ¥12.41；`QN8868` 1+ ¥19.65（1k ~¥14.65）；立创·BK7258 模组首发 ¥19.9 | **A：可查 1k 阶梯价** |
| **ESP32-S3** | ¥16.00 | 官网样品价 ¥16 为**裸芯片**（无 Flash/PSRAM）；华秋 1000+ 裸片 ¥11.54–12.46；立创 `ESP32-S3-WROOM-1-N16R8` 1300+ **¥21.81**、整盘 ¥20.45；加音频 ADC/Codec 后全方案约 ¥25–30 | **B：裸片可查，全方案需上修** |
| **BK7236** | ¥12.80 | JLCPCB `QH4150` 1000+ **$1.57 ≈ ¥11.3** + 外挂 Codec ≈ ¥1.5 | **A：渠道价** |
| **TXW81X** | ¥7.00 | 华秋 `TXW817` **0 条**；公开信息只有 CEO「<$1」口径，无 1k 挂牌价 | **D：媒体口径，无公开报价** |
| **W801** | ¥8.50 | 立创 `C2929888` 已标**商品已停售**；联盛德官方明确 W801 比 W800 贵；¥6.65–8.56 属旧渠道价 | **C：停产料历史价** |
| RTL8726E / BK7259 / ESP32-S31 / WS63+GX8006 / RTL8730E | ¥10–40 | 询价制或新品，无公开 1k 报价 | **D：保守估值** |

#### 为什么别的方案普遍要做到 ¥8 以上？

1. **存储是最大分水岭（2026 年涨价放大）**：端侧全双工 AEC / KWS / TTS 缓冲需要 8–16 MB Flash + 4–8 MB PSRAM；2026 上半年 NOR Flash 合约价涨约 100%–120%，DRAM/PSRAM 同步大涨，仅 Flash+PSRAM 就要 ¥5–10。AB6003G 内置 16 Mbit（2 MB）Flash + 320 KB RAM 省掉这笔钱——但 2 MB 只够「唤醒 + 上云对话」，装不下端侧神经网络 AEC。**这正是它价格 10.00、语音却只有 5.00 的物理原因**：省下的存储成本与缺失的端侧算力是一体两面。
2. **音频前端**：ESP32-S3 / BK7236 无内置 Audio Codec，双麦采集要外挂 ES7210 / ES8311 等，约 ¥2–5；AB6003G 内置 24-bit Audio Codec + 充电 + PMU。
3. **不是「集成度低所以贵」**：BK7258 以 4M+4M SiP + Wi-Fi 6 + 三核做到 ¥10.02，说明低价并非只有砍算力一途；差价更多来自 DSP/AEC 算力、Wi-Fi 代际、出货规模与原厂商务定价。
4. **认证与供货溢价**：ESP32-S3 含全球 RF 认证与长期供货承诺、渠道价透明；蓝讯 Wi-Fi 线刚起量（AB6003G 2026-12 才通过 WFA 认证），尚未形成公开 1k 报价，¥1.3–1.5 更像是冲击 AI 玩具市场的目标价而非现货价。

#### 敏感性：把价格换成可核实/更现实的区间后，排名会怎么变？

固定其余五项分不变，只改价格（仍按「最低价 = 10 分」线性归一化）：

| 情境 | AB6003G | BK7258 | ESP32-S3 全方案 | 前三名总得分 |
|---|---:|---:|---:|---|
| **A 当前表** | ¥1.50 → 10.00 | ¥9.80 → 1.53 | ¥16.00 → 0.94 | AB6003G **7.92** > BK7258 6.90 > ESP32-S3 6.85 |
| **B AB 取 ¥3、S3 全方案 ¥28** | ¥3.00 → 10.00 | ¥10.02 → 2.99 | ¥28.00 → 1.07 | AB6003G **7.92** > BK7258 **7.34** > ESP32-S3 6.89 |
| **C AB 取 ¥5、S3 全方案 ¥28** | ¥5.00 → 10.00 | ¥10.02 → 4.99 | ¥28.00 → 1.79 | **BK7258 7.94** > AB6003G 7.92 > ESP32-S3 7.10 |

**判读**：① 在最低价拿满 10 分的线性口径下，只要 AB6003G 的真实 1k 价 ≤ ¥4.7，它仍稳居第一；一旦落到 ¥5 左右就被 BK7258 反超；② 全双工线在任何情境下都是 **BK7258 > ESP32-S3**；③ 因此 **AB6003G 的「断档第一」建立在一条尚未经报价证实的 ¥1.50 假设上**，不能当作已定案的成本优势。

#### 立项前必须拿到的报价（替换表中的 D 级数据）

向蓝讯代理/原厂书面索取 AB6003G 的 **1k / 10k 阶梯含税报价 + 是否需外挂 SPI NOR**（第三方存储调研报告称 AB6xxx Wi-Fi 线需外挂 4–16 MB SPI NOR，与官网 datasheet「内置 16 Mbit Flash」口径冲突，必须核实）；同时按**同一口径**重报 ESP32-S3 全方案（芯片 + Flash/PSRAM + 音频 ADC/Codec）、TXW81X 与 WS63+GX8006。拿到报价后再把 `C_min` 与价格列整体替换，总分与移植顺序随之重算。当前保留原表作为基准，但在决策时以本节证据等级为准。

### 8.7 BK7258 开放资料与 SDK 索引

**结论**：BK7258 是本表中**公开度最高**的方案之一。芯片 datasheet、开发板硬件参考资料、Armino 基础 SDK、以及包含 AEC / NS / KWS / 火山 RTC / OTA A/B 的完整 AI 整机方案，均在 GitHub / Gitee 公开可下载；与 8.5 节 AB6003G「闭源 Turnkey + 无公开 API」形成决定性对比。注意：不存在 `BK7528` 料号，正确型号为 **BK7258**。

| 类别 | 资源 | 链接 / 获取方式 |
|---|---|---|
| 芯片 Datasheet | `BK7258 Datasheet` V2.2（2025/8/4，88 页；含 QFN88、QN6854、QN6855 引脚定义） | [官方 PDF](https://docs.bekencorp.com/spec/BK7258/BK7258%C2%A0Datasheet.pdf) · [立创镜像](https://atta.szlcsc.com/upload/public/pdf/source/20251127/3E2C5A125F7501CF8881A2782356EC17.pdf) |
| 硬件参考 | AI 玩具 AIDK 开发板硬件资料（原理图 / BOM 等） | [hw-reference](https://docs.bekencorp.com/arminodoc/bk_ai_smp/bk7258/en/v3.1.1/hw-reference/index.html) |
| 在线文档 | BK7258 AI 方案文档 / Armino SMP SDK 文档 | [AI 方案](https://docs.bekencorp.com/arminodoc/bk_ai_smp/bk7258/en/v3.1.1/index.html) · [Armino SMP SDK](https://docs.bekencorp.com/arminodoc/bk_avdk_smp/smp_doc/bk7258/en/v3.1.1/index.html) |
| 基础 SDK | `bekencorp/bk_avdk_smp`（Armino SMP，三核 AMP 架构） | [GitHub](https://github.com/bekencorp/bk_avdk_smp) · [Gitee](https://gitee.com/bekencorp/bk_avdk_smp) |
| 整机方案 | `bk_solution_ai`（AI 玩具）、`bk_solution_doorbell`（可视门铃/门锁）、`bk_solution_dashboard`（两轮车仪表） | [AI](https://github.com/bekencorp/bk_solution_ai) · [门铃](https://github.com/bekencorp/bk_solution_doorbell) · [两轮车](https://github.com/bekencorp/bk_solution_dashboard) |
| 旧版 AIDK | `bekencorp/bk_aidk`，分支 `ai_release/v2.0.1`（火山 RTC AIGC Demo 教程仍以此为准） | [GitHub](https://github.com/bekencorp/bk_aidk) |
| 编译与烧录 | BKFIL 串口烧录工具 / 网页烧录 / Docker 镜像 / Windows Armino Bash | [BKFIL](https://dl.bekencorp.com/tools/bkfil/v4) · [网页烧录](https://connect.aclsemi.com/) · `bekencorp/armino-idk:1.5+` · [Armino Bash](https://dl.bekencorp.com/tools/arminosdk/WindowsInstaller/Armino-Bash-Setup_0.3.0.exe) |
| 硬件获取 | AIDK 开发板 / BK7258 芯片（博通淘宝店） | [AIDK 板](https://item.taobao.com/item.htm?id=899826514287) · [芯片](https://item.taobao.com/item.htm?id=952954434009) |
| 社区支持 | Armino 开发者论坛 / 博通文档中心 | [论坛](https://armino.bekencorp.com/) · [文档中心](https://docs.bekencorp.com/) |

**与 voice-buddy 验收项直接对应的参考工程**（均在 `bk_solution_ai` 内）：

- `beken_genie`：双屏显示、语音唤醒与 AI 对话、图像识别、**AEC / NS / KWS 端侧音频处理**、声网 RTC、OpenAI / 豆包 / DeepSeek 接入。
- `volc_rtc`：功能同上，RTC 后端替换为火山引擎。
- `volc_rtc_ab`：在 `volc_rtc` 基础上增加 **OTA A/B 双分区升级**，对应 `sdk/` 的 OTA 门禁。
- 补充对照：`bk_solution_doorbell` 提供双向对讲 AEC + 一路摄像头 + AP 掉电低功耗保活，适合验证全双工打断路径。

**最小上手路径**：

```bash
git config --global core.autocrlf false   # Windows 必做，否则 CRLF 导致脚本/构建失败
mkdir -p ~/armino && cd ~/armino
git clone --branch release/v3.1.1.8 https://github.com/bekencorp/bk_avdk_smp.git
git clone --branch release/v3.1.1.8 https://github.com/bekencorp/bk_solution_ai.git
cd bk_avdk_smp && sudo bash tools/env_tools/setup/armino_env_setup.sh
cd ../bk_solution_ai/projects/beken_genie && make bk7258 SDK_DIR=~/armino/bk_avdk_smp
```
固件产物：`projects/beken_genie/build/bk7258/beken_genie/package/all-app.bin`，用 BKFIL 经 DL_UART0 烧录；日志与 CLI 同为 DL_UART0，115200 bps。也支持 `./dbuild.sh make bk7258`（Linux/macOS）或 `.\dbuild.ps1`（Windows PowerShell）走 Docker 编译。**SDK 与方案必须使用完全相同的 `release/v3.1.1.x` 标签**；量产选最高正式 tag，`release/v3.1.1` 仅为未完全发布测试的维护分支。

> **版本分界（本地 clone 实测确认，切勿混用）**：`release/v3.1.1.x` 对应 **BK7258**（含 `beken_genie` / `volc_rtc` / `volc_rtc_ab` 三个 AI 玩具工程）；`release/v4.0.1.x` 已切到 **BK7259**（README_CN 标题为「BK7259 机器人解决方案」，`make bk7259`，工程变为 `beken_robot` / `beken_robot_dog` / `beken_muse`）。因此 BK7258 移植必须锁定 `release/v3.1.1.x`，不要误 clone 最新 v4 标签。

**开放边界（仍需核实 / 不可假设）**：

1. GitHub 与 Gitee 公开；GitLab（`gitlab.bekencorp.com`）仅对企业客户开放，需联系 FAE 申请权限。
2. 工程源码、构建脚本与硬件参考公开，但 **KWS / AEC / NS 算法核心是完整源码还是预编译静态库，需 clone 后逐项核实**；不要把「SDK 公开」等同于「算法可修改」。
3. 硬件原理图/PCB 原件在在线文档的「硬件资料」页，不是独立公开仓库；AIDK 开发板需另购。
4. 对 8.5 与 8.6 的影响：BK7258 以可查的 ¥10 价位提供可审计、可自建 CI 的公开工程，而 AB6003G 的 ¥1.50 只是未经报价证实的媒体目标价且 SDK 闭源。**`bk-buddy` 作为全双工首发主选的证据链进一步加固**；本地 clone 与工程可行性实测记录见 8.8。

### 8.8 本地 clone 与工程可行性验证记录（2026-12-26）

**落盘位置与版本**（均在 `voice-buddy` 主仓库 `.gitignore` 中忽略，仅本地验证用，不入库）：

| 路径 | 源 / 标签 | 版本标识 | 浅克隆 pack |
|---|---|---|---:|
| `vendor/bekencorp/bk_avdk_smp` | Gitee `bekencorp/bk_avdk_smp` @ `release/v3.1.1.8`（本地分支 `bk7258-v3.1.1.8`） | `1cfd56af` | 311.44 MiB |
| `vendor/bekencorp/bk_solution_ai` | Gitee `bekencorp/bk_solution_ai` @ `release/v3.1.1.8`（本地分支 `bk7258-v3.1.1.8`） | `84de0f8` | 41.32 MiB |

> 获取过程中 GitHub 经本机代理超时（`Empty reply from server` / `schannel handshake failed`），改用官方等价公开源 Gitee 成功；Windows 首次 checkout 因 36,788 个文件中 3 条超长路径失败，设置仓库级 `core.longpaths true` 后 `reset --hard HEAD` 完整恢复。因此 **Windows + Git for Windows 克隆 Armino SDK 需先开 `core.longpaths true` 并关闭 `core.autocrlf`**，且不要将 `vendor/` 提交入库。

**源码级验证通过项**：

| 验证项 | 结果 | 实证位置 |
|---|---|---|
| `make bk7258` 目标存在 | 通过：Makefile 正确解析 `Project: beken_genie / TARGET: bk7258`，并层级调用 SDK `project_main.mk` | `projects/beken_genie/Makefile` |
| BK7258 芯片配置齐备 | 通过：AP/CP 双侧均有 `bk7258_ap.defconfig`、链接脚本 `bk7258_ap_bsp.ld`、`toolchain-bk7258_ap.cmake` 及 `cp/middleware/soc/bk7258` | `bk_avdk_smp/ap/middleware/soc/bk7258_ap/`、`cp/middleware/soc/bk7258/` |
| 语音完整工程 | 通过：`beken_genie`（声网 RTC + AEC / KWS / NS）、`volc_rtc`（火山 RTC）、`volc_rtc_ab`（OTA A/B）、`ai_camera` | `bk_solution_ai/projects/` |
| AEC / NS / VAD / AGC | **库与头文件均可见**：`libaec.a`、`libaec_v3.a`、`libaud_ns.a`、`libaud_vad.a`、`libagc.a`，对应 `aec_algorithm.h`、`aec_v3_algorithm.h`、`aec.h`、`aec_v3.h` | `bk_avdk_smp/ap/components/bk_libs/bk7258_ap/libs/`、`ap/include/modules/` |
| 环境脚本 | 通过：`tools/env_tools/setup/armino_env_setup.sh`、Windows Armino Bash、`dbuild.sh` / `dbuild.ps1`、Docker 镜像 `bekencorp/armino-idk:1.5+` | `bk_avdk_smp/` |

**开放边界实证（修正此前假设）**：AEC、NS、VAD、AGC、KWS 与第三方 SDK（声网、火山、CS2P2P、wanson ASR）均以**预编译静态库 `.a` + 公开头文件/调用示例**形式交付，**算法实现源码不开放**。因此「开放」指的是整机工程、构建链路、驱动与 API 层可审计、可自建 CI，而**无法自行改动 AEC 内核或 KWS 模型**；双讲 ERLE、播放期间并发唤醒与打断时延仍须通过实机测试或原厂书面指标确认。

**当前环境阻塞项（尚未完成固件编译）**：本机 PATH 中有 `make` 与 Python 3，但无 `gcc` 与 `docker`；使用 Git Bash 自带 Cygwin `make` 试跑 `make bk7258` 时触发 `STATUS_ACCESS_VIOLATION`（`make.exe` 崩溃，非 SDK 问题）。要完成真实固件编译，需先安装 **Armino Bash** 或 **Docker Desktop + `bekencorp/armino-idk:1.5+`**，另备 BKFIL 烧录工具与 AIDK 开发板做实机验证。

**结论**：BK7258 的源码级可行性与开放度已证实，`bk-buddy` 可作为全双工首发主选推进；下一阶段以「Armino Bash/Docker 编译 `beken_genie` + `volc_rtc_ab` → 实机测 AEC/打断/OTA A/B」为门禁，且需同步向博通索取 AEC/KWS 指标与 10k/100k 阶梯报价。

### 8.9 博通上一代芯片补充调研：BK7252N 与 BK7256（2026-12-27）

面向「玩具 / 生日·毕业·过年礼品级（重软件贴心与性价比、不卷极限指标）」定位，补充评估博通集成上一代音频 Wi-Fi 芯片 **BK7252N** 与 **BK7256**，结论如下：

| 维度 | **BK7252N**（上一代极致性价比） | **BK7256**（上一代过渡款） | **BK7258QN6855**（现役主力） |
|---|---|---|---|
| 内核 / 存储 | 32-bit MCU 160 MHz；544 KB SRAM + 4 MB SiP Flash（**无 PSRAM**） | 双核 RISC-V 320 MHz；512 KB SRAM + 4 MB Flash + **8 MB SiP PSRAM** | ARMv8-M STAR-MC1 480 MHz；640 KB SRAM + 4 MB Flash + **4 MB SiP PSRAM** |
| 无线 / 功耗 | Wi-Fi 4 + BLE 5.2；Active RX 42 mA，Deep Sleep 16 µA，Shutdown 1 µA | Wi-Fi 6 + BT 5.2；Active RX 63 mA，Deep Sleep 15 µA，Shutdown 2.0 µA | Wi-Fi 6 (TWT) + BLE 5.4；Active RX **17.5 mA**，Deep Sleep 16 µA，Shutdown 2.5 µA |
| 音频与外围集成 | 16-bit Audio ADC + Mono DAC + 4 段 EQ + **内置 200 mA 锂电充电器** + 双 Balun | 1×Audio ADC + 1×DAC + 1×I2S | 1×Audio ADC + 1×Mono DAC + 1×DMIC（无 I2S，内置 Buck/LDO） |
| 定位结论 | **万级低价走量入门备选**（按键/VAD 半双工，省外置 Codec 与充电 IC）；小批量不值得另养一套旧 SDK | **明确排除**：8 MB PSRAM 存储涨价期不便宜、RX 功耗高、官方 AI 方案已全面转向 BK7258 | **几十~几千台礼品/玩具首发最优解**：1k 约 ¥10，省心留足 RAM/算力做软件贴心体验、A/B OTA 与长续航 |
