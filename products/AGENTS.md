# products/ — 平台产品目录规范

> 需求与产品目标以 `products/目标.txt` 为准；公共抽象契约见 `sdk/AGENTS.md`。本目录放各硬件平台的移植层与产品应用。

## 1. 平台矩阵与推进顺序

| 目录 | 平台 | 角色 |
|---|---|---|
| `xr-buddy/` | XR872 / XR872AT（xradio-skylark-sdk） | **首选打通平台**：先完成 OSAL、WiFi/lwIP、voice/AEC 与云端对话的最小闭环；硬件分 **DBG 调试版 / PROD 量产版** 两版，见 `xr-buddy/AGENTS.md` |
| `esp-buddy/` | **ESP32-S3**（ESP-IDF + ESP-SR V3.0） | **P0-3**：部署总得分 6.85（对数 7.40）；生态与端侧语音算法参照，1–4 麦 AFE/AECNET1/WakeNet10、7 µA deep sleep；复用 `sdk/` 接口 |
| `bk-buddy/` | **BK7258**（Armino AIDK / `bk_solution_ai`）；小封装备选 BK7236 | **P0-2 全双工首发**：部署总得分 6.90（对数口径 **7.73**，全双工第一）；Wi-Fi 6 TWT + 16 µA deep sleep + 音频 Codec/DMIC + 16 MB PSRAM SiP，端侧 AEC/NS/KWS + 火山 RTC；平台契约与 `sdk/common` 映射见 `bk-buddy/AGENTS.md` |
| `ab-buddy/` | 中科蓝讯 **AB6003G** | **P0-1 成本与低功耗验证**：部署总得分 **7.92**（两种口径均第一，¥1.3–1.5）；玩具级语音、端侧 AEC/打断与深睡电流未证实，立项前须先做真板样机验证 |
| `rtl-buddy/` | RTL8726E / RTL8730E（Ameba AIVoice） | **P1（待询价）**：HiFi 5 DSP 2–3 麦 AEC/BF/自定义唤醒、双频 Wi-Fi 6 |
| `ws-buddy/` | 海思 WS63 + 国芯微 GX8006（双芯） | **P2 观察**：国产化 Wi-Fi 6 + 星闪 + 离线语音，需评估双芯工具链成本 |
| `linux-buddy/` | Linux | 开发/仿真/VPS 网关侧验证平台，便于 CI 回归 |
| `win-buddy/` | Windows | 工具链、模拟器与调试辅助 |
| `host-buddy/` | host（PC/CI 模拟）+ `sdk/common` | **M1 参考平台**：mock osal/audio/aec 跑到 16 kHz/10 ms 帧通路与 ERLE 回归，`make -C products/host-buddy test`；只做回归，不入产品固件 |

**候选芯片池、价格/能力对比与加权评分排序**：见 `hw_design/workflow/08_wifi_audio_soc_candidates.md`（第 8 节按价格 30% / WiFi 基础能力 10% / 语音 25% / 体积·模组 20% / 开发容易度 5% / 低功耗 10% 打分；含泰芯 TXW81X、联盛德 W801 等低成本方案及 GD32VW553 等排除项）。

**推进原则**：`xr-buddy` 先跑通关键技术 → 抽象沉淀到 `sdk/` → 按 `ab-buddy`（先真板验证 AEC/打断 + 深睡电流）→ `bk-buddy`（全双工首发）→ `esp-buddy`（算法与生态基准）→ `ws-buddy` / `rtl-buddy` 顺序以同一注册契约移植 → `linux-buddy` 作为 CI 可运行的回归载体。硬件初期可用 XR872，后期切换平台不应改写产品应用逻辑。

## 2. 每个 `<platform>-buddy/` 的推荐结构

```
<platform>-buddy/
├── README.md          # 芯片/板卡、工具链、烧录与调试命令、已知限制
├── port/              # 平台实现：osal、wifi、audio/aec、pm、ota 的 register 实现
├── app/               # 产品应用：对话流程、本地唤醒/播报、状态机、记忆同步
├── config/            # 板级配置、引脚映射、Wi-Fi/云端端点默认配置（不含密钥）
├── tests/             # 平台相关测试与硬件在环脚本
└── Makefile / CMakeLists.txt
```

- 板级引脚/外设配置必须与 `hw_design/` 的定稿引脚表一致；硬件变更时同步更新 `config/`，不要在各处复制引脚常量。
- 平台差异集中在 `port/`；`app/` 只调用 `sdk/` 抽象。
- 密钥、Token、VPS 地址等敏感或环境相关配置通过构建参数/环境变量注入，**禁止提交密钥**。

## 3. 端云一体的产品要求

- 端侧：低成本 WiFi + Audio SoC，负责唤醒、音频前端/AEC、本地状态与低功耗；联网与云端交互经统一 `sdk/cloud/` 接口。
- 云侧：VPS 网关对接阿里云百炼 Token Plan（参考 `E:\code\bw_sdk_0908\mifi-nat` 的设计思想，不硬编码该本机路径）；协议与鉴权抽象在 `sdk/cloud/`，VPS 侧实现可放在 `linux-buddy/` 或独立服务目录。
- 记忆：对话需可持久化并跨会话复用，形成「陪伴孩子成长」的长期记忆；模型后端可切换（百炼 → 豆包 / WorkBuddy），切换不应改动端侧协议。
- 安全：设备鉴权、传输加密、最小权限；不回传不必要的家庭环境音频。
- 语音前端（全平台强制）：AEC 采用「1 路 mic ADC + 数字参考」——参考信号从播放侧 PCM 混音/音量/EQ 之后的送 DAC 样本旁路取得，**不得**用第二路 ADC 回采扬声器输出充当参考（例外仅限参考只存在于模拟域）；整机须给功放留约 6 dB headroom 避免削波非线性。契约见 `sdk/common/include/vb_aec.h` 与 `sdk/common/include/vb_audio.h`。

## 4. 外部参考库使用边界

- `https://gitee.com/wukongyishuihan/xradio-skylark-sdk`：初期用于打通 XR872 硬件关键技术；抽取可复用模式进 `sdk/`，不把整仓拷入 `xr-buddy/`。
- `https://gitee.com/henry121/xiao-zhi`：学习优秀的端云对话框架与交互设计；遵守其开源许可，注明借鉴来源。
- 借鉴时记录来源与许可，避免把第三方许可不明的整块源码直接合入。

## 5. 提交前检查

- [ ] `app/`、`port/` 职责清晰，公共逻辑已下沉 `sdk/`？
- [ ] 平台切换是否只影响 `port/` 与 `config/`？
- [ ] OTA 与低功耗路径是否完整（升级失败可回滚、睡眠唤醒后音频/WiFi 可恢复）？
- [ ] 是否提供可在本机或 CI 中运行的构建/测试命令？
- [ ] 无密钥、无硬编码外部绝对路径、无未注明来源的外部代码？

配套 skill：`voice-buddy-c-style`、`voice-buddy-osal-port`、`voice-buddy-cloud`、`voice-buddy-ota-lowpower`、`voice-buddy-ci`。
