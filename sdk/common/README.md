# sdk/common — 双平台公共框架（XR872 × BK7258 共性调研）

> 本目录是 voice-buddy 的**设备无关公共框架**：纯 C99、轻量 OOP（实例 + 函数表）、`register + callback` 解耦。不 include 任何芯片 SDK 头文件、不出现 `#ifdef CONFIG_XR872` / `CONFIG_BK7258`、不定义板级引脚。平台实现一律在 `products/<platform>-buddy/port/`。

## 1. 两个平台的共性调研（2026-12-26 实证）

依据：XR872 官方软件文档（`hw_design/XR872_offical/Software软件类文档/`）与 `xradio-skylark-sdk`（FreeRTOS + lwIP + mbedTLS + OTA/PM/Audio 指南）；BK7258 本地 `bk_avdk_smp release/v3.1.1.8` 源码与 Datasheet V2.2（`hw_design/platform_docs/bk7258/README.md`）。

| 能力域 | XR872 | BK7258 | 公共边界决策 |
|---|---|---|---|
| **OSAL / RTOS** | FreeRTOS | FreeRTOS SMP（AP/CP 双核 AMP） | **统一 `vb_osal`**：任务/互斥/信号量/队列/软件定时器/tick/sleep/堆统计。核绑定、SMP 差异留在 `port/osal.c` |
| **WiFi** | WLAN 配网/扫描/连接 | `bk_wifi_*`、STA/SoftAP/scan/TWT | **统一 `vb_wifi`**：扫描、连接、断开、状态事件；配网方式与 TWT 等平台特性通过能力位与扩展命令透传 |
| **网络栈 / 传输** | lwIP + mbedTLS（HTTP/MQTT/SNTP） | lwIP + mbedTLS | **完全共通**：TCP/UDP/DNS 抽象 `vb_net`；HTTP/MQTT/WebSocket/TLS 与 VPS 网关协议可下沉到公共服务层 |
| **音频采集/播放** | Codec / DMIC + 1&2MIC AEC 参考设计 | DMIC / Audio ADC / Mono Audio DAC / I2S（按型号）、SBC/EQ | **统一 `vb_audio` 帧 I/O**：采样率/声道/位宽/帧长/单调时间戳；QN6855 无 I2S，路径差异由 `port/audio.c` 吸收 |
| **AEC / 语音前端** | 端侧 AEC 参考设计与打断唤醒 | `aec.h` / `aec_v3.h` + `libaec.a`、`libaud_ns.a`、`libaud_vad.a`、`libagc.a`（**预编译库**） | **统一 `vb_aec` 控制与事件**：开关、参考通道、VAD/KWS/打断事件；算法实现不进入 `sdk/`，不假设可修改内核 |
| **OTA** | `XRADIO_OTA_Developer_Guide` 分区升级 | `ota.h`：A/B 分区、`temp_partition_callback`、`confirm_update_partition`、`accept_image` | **统一状态机**：下载 → 校验 → 写入 → 切换 → 确认/回滚；平台回调桥接到公共事件，掉电不能变砖 |
| **低功耗** | `XRADIO_PM_User_Guide` | `pm.h`：43 µA sleep / 16 µA deep sleep / 2.5 µA shutdown、唤醒源、电源域投票 | **统一 `vb_pm`**：运行/浅睡/待机/深睡 + 唤醒源位图；驱动挂起/平台自动睡眠门控留在 `port/`；`vb_pm_sm` 负责睡眠决策、休眠锁与唤醒事件 |
| **日志 / 错误码** | 平台串口输出、私有 errno | `BK_LOG`、`bk_err_t` | **统一 `vb_log` + 负值分段错误码**：经 OSAL sink 输出，平台原始错误码在 `port/` 内转换，不穿透上层 |
| **云端 / 记忆** | 经 `sdk/cloud` 访问 VPS 网关 | 同左 | **平台无关**：会话、长期记忆、多模型后端（百炼/豆包/WorkBuddy）全部在 `sdk/` 与网关侧实现 |

**结论**：OSAL、网络栈、云端协议三处共性最高，是最先应固化在 `sdk/common` 的部分；Wi-Fi/Audio/AEC/OTA/PM 采取「公共状态机与事件契约 + 平台 ops 注入」，把芯片差异严格限制在 `port/`。

## 2. 目录与文件职责

| 文件 | 职责 |
|---|---|
| `include/vb_types.h` | 统一错误码分段、事件类型、缓冲/音频帧描述、能力位 |
| `include/vb_log.h` | `VB_LOG` 宏与日志 sink 注册（经 OSAL 输出） |
| `include/vb_osal.h` | 任务、互斥、信号量、队列、定时器、tick/sleep、内存统计 ops |
| `include/vb_wifi.h` | WiFi 扫描/连接/断开/状态回调 ops |
| `include/vb_net.h` | TCP/UDP/DNS 基础网络 ops |
| `include/vb_audio.h` | 音频帧采集/播放与帧回调 ops |
| `include/vb_aec.h` | AEC 开关、参数控制与 VAD/KWS/打断事件 ops |
| `include/vb_pm.h` | 低功耗模式/唤醒源能力与进入 ops（v0.5.0：三层模式 `LIGHT_SLEEP/STANDBY/DEEP_SLEEP` + `wake_caps[3]` + `boot_wake`；ops 仅 `get_info` + `enter`） |
| `include/vb_ota.h` | OTA 写入/校验/布防/确认/回滚 ops（v0.4.0：仅暴露引导元数据持久态 `IDLE/PENDING_CONFIRM`，新增 `abort`） |
| `include/vb_cloud.h` | VPS 网关会话契约与异步有界音频上传 source/cancel 接口（总长度 `uint32_t`；source 生命周期到完成回调） |
| `include/vb_cloud_proto.h` + `src/vb_cloud_proto.c` | 有界文本/语音结果 JSON 解析，UTF-8 transcript/answer 固定字节上限 |
| `include/vb_adpcm.h` + `src/vb_adpcm.c` | 无头连续 IMA ADPCM 4-bit 编解码，状态跨帧保留、奇数样本末尾补零 |
| `include/vb_vad.h` + `src/vb_vad.c` | 10 ms 单声道 PCM16 能量 VAD、启动确认、尾静音端点及 8 秒帧数上限 |
| `include/vb_pipe.h` + `src/vb_pipe.c` | 调用方固定缓冲的 VAD→端点裁尾→ADPCM 管线；不做 malloc，默认实例含约 9.6 KiB 尾静音缓冲 |
| `include/vb_session.h` + `src/vb_session.c` | 文本及音频上传会话入口；音频结果检查 session/seq、取消后忽略迟到响应 |
| `include/vb_platform.h` | `vb_platform_ops_t` 聚合注册、能力查询与统一初始化入口 |
| `include/vb_ringbuf.h` | 定长字节环形缓冲（SPSC、无锁、无分配），帧队列基础原件 |
| `include/vb_wifi_sm.h` | WiFi 连接状态机：扫描/连接超时、指数退避+抖动、手动断开保护、SoftAP 互斥 |
| `include/vb_ota_sm.h` | OTA 升级状态机：分块写入进度、finish 校验布防、启动恢复 PENDING_CONFIRM、确认/超时自动回滚、失败自动 abort |
| `include/vb_pm_sm.h` | 低功耗睡眠决策状态机：参数/能力校验、休眠锁（`lock_mask`）、`enter` 调用、唤醒源归一与 `VB_EVENT_PM_WAKE`、深睡冷启动 `boot_wake`、统计 |
| `docs/wifi_port_mapping.md` | **先看两颗芯片真实 API 再抽象**：XR872 × BK7258 WLAN 逐函数映射、事件/原因/状态归一、v0.3.0 契约取据、port 检查清单 |
| `docs/ota_port_mapping.md` | **先看两颗芯片真实 API 再抽象**：XR872 分区升级 × BK7258 A/B（标志位/chunk 私有原语）逐函数映射、错误码翻译、v0.4.0 契约取据、待实机核实项、port 检查清单 |
| `docs/pm_port_mapping.md` | **先看两颗芯片真实 API 再抽象**：XR872 `pm_enter_mode`/`HAL_Wakeup_*` × BK7258 投票/深睡/`bk_pm_ap_sleep_mode_set` 逐函数映射、唤醒源归一、v0.5.0 契约取据、深睡冷启动语义、待实机核实项、port 检查清单 |
| `src/vb_platform.c` | 注册表实现（单实例、重复注册拒绝、未支持模块优雅降级） |
| `src/vb_log.c` | 轻量日志分发（通过注入 sink，不直接写串口） |
| `src/vb_ringbuf.c` | 环形缓冲实现（wrap 读写、容量边界、reset） |
| `src/vb_wifi_sm.c` | WiFi 状态机实现（只依赖 `vb_wifi_ops` + `vb_osal`，可在 host 单测） |
| `src/vb_ota_sm.c` | OTA 状态机实现（只依赖 `vb_ota_ops` + `vb_osal`，周期 tick + 截止时间；可在 host 单测） |
| `src/vb_pm_sm.c` | 低功耗睡眠决策状态机实现（只依赖 `vb_pm_ops`，无定时器/无分配；可在 host 单测） |
| `tests/test_adpcm.c` | IMA 字节向量、跨帧状态与末尾 padding 回归；与网关 Python 共读 `tests/fixtures/voice-p0/ima_vector.txt` |
| `tests/test_session.c` | host 侧文本与音频上传模拟：voice_result 解析、取消后迟到响应丢弃 |
| `tests/test_common.c` | host 侧最小回归：mock 平台注册、能力查询、日志回调 |
| `tests/test_ringbuf.c` | host 侧环形缓冲回归：回绕、溢出裁剪、边界 |

> **v0.2.0 契约修正（M1 暴露）**：`vb_osal_ops_t` 的 mutex/sem/queue/timer 原先 `create` 返回 `int` 但后续操作不带句柄，多实例无法区分；现统一为「create 返回 id，后续操作显式传入 id」。期间无任何平台实现受影响。
>
> **v0.3.0 契约修订（M2，WiFi）**：先核对 XR872（xradio-skylark-sdk `wlan.h` / `wlan_defs.h` / `net_ctrl.h`）与 BK7258（`bk_avdk_smp` `wifi_api.h` / `wifi_types.h` / `event.h`）的实际接口，再修订 `vb_wifi.h`：`vb_wifi_ops_t` 新增 `get_scan_result` / `start_ap` / `stop_ap`，新增 `vb_wifi_scan_ap_t`、`vb_wifi_event_info_t`、`vb_wifi_reason_t`；**`VB_EVENT_WIFI_CONNECTED` 明确为 L3 就绪（已获 IP）**；重连/超时统一归 `vb_wifi_sm`，port 必须关闭驱动内建重连。完整映射见 `docs/wifi_port_mapping.md`。
>
> **v0.4.0 契约修订（M2，OTA）**：先核对 XR872（xradio-skylark-sdk `ota.h` / `image.h` / `ota.c` / `cmd_ota.c`）与 BK7258（`bk_avdk_smp` `ota.h` / `ota.c` / `ota_common.c` / `bk_ota_private.h` / `security_ota.c` 及 `volc_rtc_ab` 配置）的实际接口，再修订 `vb_ota.h`：`vb_ota_state_t` 仅保留引导元数据可读的 `VB_OTA_IDLE` / `VB_OTA_PENDING_CONFIRM`；`begin` 去掉 `signature`、`verify_and_switch` 去掉 `on_event`、新增 `abort`；`vb_ota_info_t` 用 `rollback_supported` 吸收 XR872（无确认/无回滚，校验即永久）与 BK7258 A/B（试运行确认/超时回滚）的差异；新增 `vb_ota_sm` 承担下载完成判定、失败自动 abort、启动恢复与确认超时回滚。映射、错误码翻译与待实机核实项见 `docs/ota_port_mapping.md`。
>
> **v0.5.0 契约修订（M2，PM）**：先核对 XR872（xradio-skylark-sdk `pm.h` / `hal_wakeup.h` / `pm.c` 与官方 PM 指南）与 BK7258（`bk_avdk_smp` `pm.h` / `pm.c` / `pm_ap_misc.c` / `cli_pwr.c` / `system.h` 及参考工程 `ap_main.c`）的实际接口，再重写 `vb_pm.h`：模式对齐为三层 `RUN/LIGHT_SLEEP/STANDBY/DEEP_SLEEP`（删除无平台 API 的 `SHUTDOWN`）；旧 `set_mode/get_mode/sleep_prepare/wake_restore` 替换为 `get_info`（`mode_caps` + `wake_caps[3]` + 深睡冷启动 `boot_wake`）与 `enter(mode, wake_mask, timeout_ms, out_wake)`；`VB_PM_WAKE_*` 位图新增 `USB/TOUCH/BT/UNKNOWN`、删除 `VOICE`（本地语音唤醒经板级 GPIO）；驱动挂起/恢复回调与平台自动睡眠门控留在 `port/`；新增 `vb_pm_sm` 承担参数/能力校验、休眠锁、唤醒事件 `VB_EVENT_PM_WAKE`、深睡冷启动 `boot_wake` 与统计。映射、唤醒源归一、错误码翻译与待实机核实项见 `docs/pm_port_mapping.md`。

## 3. 平台接入步骤（xr-buddy / bk-buddy / esp-buddy / linux-buddy）

1. 在 `products/<platform>-buddy/port/` 实现各模块 `*_ops_t` 与自己的 `ctx`；把平台错误码转换为 `VB_ERR_*`。
2. 实现 `vb_platform_register(&g_platform_ops, platform_ctx)` 所需的一次性聚合注册（建议放在 `port/platform.c`）。
3. 在 `config/` 中维护与 `hw_design/` 定稿引脚表一致的引脚/外设映射。
4. 编译 `sdk/common` + `port/` + `app/`，先跑 `tests/test_common.c` 等价的 host 自检，再做实机最小链路：**OSAL 调度 → Wi-Fi 连接 → 音频 loopback/AEC → 云端 ping → OTA 确认/回滚 → 深睡唤醒恢复**。

## 4. 刚性约束

- 实例由调用方分配，`sdk/` 不隐式 `malloc` 全局对象；高频音频/网络路径禁止动态分配。
- 每个回调注明允许上下文（任务 / ISR）；ISR 只投递消息，不做阻塞或分配。
- 不支持的模块传 `NULL`，`sdk/` 返回明确错误码并优雅降级，不得崩溃。
- 注册发生在初始化早期，注册后不可替换 ops；重复注册返回明确错误。
- **AEC 参考是数字旁路，不是第二路 ADC**：`ref` 必须与 `mic` 同源时钟、同帧对齐，取自混音/音量/EQ 之后、送 DAC 的最终 PCM；仅当参考只存在于模拟域（模拟 AUX 直通、外部前级驱动发声单元、模拟电话线）时才接第二路 ADC。契约见 `include/vb_aec.h` 注释与 `products/bk-buddy/AGENTS.md` §4。
- **WiFi 策略只在 `vb_wifi_sm`**：`vb_wifi_ops` 只做能力翻译（逐项对照 `docs/wifi_port_mapping.md`），不实现重连/超时/事件去重；port 须关闭驱动内建自动重连；`CONNECTED` 事件必须等 L3（已获 IP）就绪后才上报。
- **OTA 策略只在 `vb_ota_sm`**：`vb_ota_ops` 只做「写非运行槽 → 全量校验 → 布防/切换 → 确认/回滚」的能力翻译（逐项对照 `docs/ota_port_mapping.md`）；`ops` 绝不重启系统、不整包 URL 下载（BK7258 用 chunk 级私有原语，不用会自动 `bk_reboot()` 的高层接口）；`verify_and_switch` 失败时引导元数据必须仍指向旧镜像；不支持回滚的平台（XR872）`get_info` 必须返回 `rollback_supported=false` 且 `state=IDLE`。
- **PM 策略只在 `vb_pm_sm`**：`vb_pm_ops` 只做能力上报与单次 `enter`（逐项对照 `docs/pm_port_mapping.md`），不实现休眠锁/参数校验/唤醒事件；port 须关闭或门控平台自动睡眠入口（XR872 tickless idle hook、BK7258 idle / `bk_pm_suppress_ticks_and_sleep`），Sleep 只由 `enter` 发起；`enter(LIGHT_SLEEP/STANDBY)` 原地返回 `VB_OK` + `out_wake != 0`，`enter(DEEP_SLEEP)` 真机成功后不返回（host mock 用 `VB_OK + out_wake==0` 表示已接受等待复位）；驱动 suspend/resume 回调在 port 内注册，不经公共 ops；`timeout_ms` 只随 `VB_PM_WAKE_RTC` 出现。
- 所有改动须能经 `make -C sdk/common test` 在 host 侧编译回归。

详细风格要求见根 `AGENTS.md`、`sdk/AGENTS.md` 与 `products/skills/voice-buddy-c-style/SKILL.md`。
