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

> 补充：RiseLink **BK7239N**（22 nm、QFN40 3×3 mm、Wi-Fi 6 + BLE，DTIM10 约 45 µA）是极致低功耗连接 MCU，适合做独立从机/传感器节点，不作为语音主控。

## 4. 明确排除 / 仅观察

| 型号 | 结论 |
|---|---|
| **兆易 GD32VW553** | 160 MHz RISC-V、2/4 MB Flash + 320 KB SRAM、Wi-Fi 6 + BLE 5.2、宽温 −40~105 ℃；**I2S 数为 0，未列 Audio Codec / DMIC**，是连接 MCU 不是语音 SoC，排除 |
| **ESP32-C3 / C5 / C6** | 乐鑫选型表明确仅支持**单麦基础采集**，不支持多麦 AEC；C5/C6 的 5 GHz/双频优势适合纯连接，不适合本产品主芯片 |
| **ESP32-S31** | 2026-05 新品，双核 RISC-V 320 MHz、512 KB SRAM + 16/32 MB PSRAM、60 GPIO，官网样品 ¥30–34（研报称批量约 ¥10）；`ESP32-S31-Korvo-1` 双麦开发板 ¥399。生态尚新，列 P2 观察 |
| **BK7259**（RiseLink） | 2026 发布，双 Cortex-M55 + Ethos-U65 NPU 0.3 TOPS、Wi-Fi 6 + BT 6.0 + 802.15.4（Matter/Thread）、Audio ADC/DAC、维持电流 <60 µA；仍基于 Armino SDK。面向下一代端侧 AI/带屏机器人，价格未公开，列 P2 观察 |
| **ESP32-P4** | 400 MHz RISC-V、无 Wi-Fi/BT，需外挂连接芯片，不作为单芯片首选 |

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

## 8. 加权综合评分排序（权重：成本 50% / 体积与模组适配 20% / 语音能力 20% / 开发难度 10%）

**打分口径**：每项 1–10 分，**分数越高越优**（成本分越高 = 芯片+必需存储/音频外围的 1k 量级方案成本越低；语音能力分越高 = 端侧 AEC/降噪/自定义唤醒/打断越完整；开发难度分越高 = 工具链、文档、现成工程越省心）。总分 = `成本×0.5 + 体积适配×0.2 + 语音×0.2 + 难度×0.1`。价格未知的高阶料按公开开发板/同类料号做保守估值，并标注「待询价」。

| 排名 | 芯片 / 方案 | 成本 (50%) | 体积·模组 (20%) | 语音能力 (20%) | 开发难度 (10%) | **加权总分** | 关键判断 |
|---:|---|---:|---:|---:|---:|---:|---|
| 1 | **中科蓝讯 AB6003G** | 10 (¥1.3–1.5) | 9 (QFN48，内置 Flash+Codec+充电) | 5 (有豆包 AI 玩具方案；端侧 AEC 未证实) | 6 | **8.40** | 成本碾压；能否做全双工取决于实测 |
| 2 | **博通集成 BK7258** | 7.5 (1k ¥9.8–14.7，SiP 全包) | 9 (QFN68/88 + 模组/开发板齐) | 9.5 (Armino AIDK 端侧 AEC/NS/KWS+RTC) | 7.5 | **8.20** | **综合最优的全双工主控** |
| 3 | **乐鑫 ESP32-S3** | 6.5 (芯片 ¥10 批，16+8 模组价上浮) | 9 (QFN7×7 + WROOM/PICO 最全) | 10 (ESP-SR V3.0 全链路 + AECNET1) | 10 | **8.05** | 算法与开发体验天花板，成本被 2026 存储涨价拖累 |
| 4 | **泰芯 TXW81X** | 9 (<$1，约 ¥7 内) | 8.5 (小封装 + 模组成熟) | 5 (云端大模型直连；端侧 AEC 待核) | 6 | **7.80** | 极低价云端对话首选 |
| 5 | **博通集成 BK7236** | 7 (1k $1.57，SiP 存储) | 9.5 (QFN40 5×5 最小) | 4 (音频接口随料号变，无完整 AEC 工程) | 7 | **6.90** | 小体积连接+采集，需逐料号核音频 |
| 6 | **海思 WS63 + 国芯微 GX8006** | 7 (双芯但均内置 Flash) | 6 (双芯占板面积) | 8 (官方案例全双工打断+自定义唤醒) | 5 | **6.80** | 国产化双芯方案 |
| 7 | **联盛德 W801** | 8 (¥6.65–8.56，内置 2MB Flash) | 6.5 (QFN56，需外挂 PSRAM/Codec) | 3 (按键录音上云，无端侧 AEC) | 5 | **6.40** | 入门联网采集，语音能力弱 |
| 8 | **瑞昱 RTL8726E** | 5 (询价制，估高于入门档) | 7 (QFN68，16MB PSRAM SiP) | 9.5 (HiFi 5 DSP + AIVoice 2–3 麦) | 4.5 | **6.25** | 语音强但成本与工具链门槛高 |
| 9 | **乐鑫 ESP32-S31** | 4.5 (样品 ¥30–34，新品) | 7.5 (QFN8×8 + 核心板已出) | 7 (ESP-SR 适配进度待确认) | 7 | **5.85** | 2026 新品，观察 |
| 10 | **博通集成 BK7259** | 3.5 (NPU+ISP，未公开价) | 7 (高集成) | 7 (Armino+NPU，AEC 工程待核) | 6 | **5.15** | 下一代带屏/视觉，观察 |
| 11 | **瑞昱 RTL8730E** | 2.5 (A32+DDR3L，高价) | 3.5 (大封装+DDR) | 9.5 (AIVoice 全功能) | 4 | **4.25** | 带屏中控/机器人，超出玩具成本带 |

> 排除项不参与排名：**GD32VW553**（无 I2S/Audio Codec，语音能力 1 分，属连接 MCU）；**ESP32-C3/C5/C6**（不支持多麦 AEC）。

### 8.1 一个必须叠加的门槛：语音能力是"及格线"，不是可用成本兑换的加权项

成本占 50% 后 **AB6003G（8.40）超过 BK7258（8.20）与 ESP32-S3（8.05）**，但这个名义第一有一个未验证前提：端侧 AEC 与打断唤醒能否成立。对 voice-buddy 而言，"播放 TTS 时近端可唤醒并可打断"是产品定义的一部分，因此建议加一条硬门禁：

- **主选全双工平台**：语音能力 ≥ 8 分 → 实际只有 **BK7258 (8.20) > ESP32-S3 (8.05) >> WS63+GX8006 (6.80) > RTL8726E (6.25)** 进入候选；按本权重，**BK7258 成为第一移植目标**（成本与 SiP 集成抵消了生态劣势）。
- **低成本入门/半双工平台**：语音能力 5 分左右但成本 9–10 分 → **AB6003G (8.40)、TXW81X (7.80)**，先做样机验证 AEC/打断；若成立，可凭成本优势反超成为量产主力。

### 8.2 对移植顺序的调整建议

| 顺序 | 调整前（08 第 5 节） | 调整后（按本权重 + 语音门禁） |
|---|---|---|
| P0-1 | `esp-buddy`（ESP32-S3） | **`bk-buddy`（BK7258）**：综合 8.20，全双工方案中成本最低、SiP 最省外围 |
| P0-2 | `bk-buddy`（BK7258） | **`esp-buddy`（ESP32-S3）**：综合 8.05，作为算法/生态基准与 CI 参照 |
| P0-3 | — | **`ab-buddy`（AB6003G）**：名义总分第一，立项前必须先做端侧 AEC/打断样机测试 |
| P1 | `rtl-buddy` | `tx-buddy`（TXW81X，7.80，低成本云端）→ `ws-buddy`（6.80）→ `rtl-buddy`（6.25，待询价） |

