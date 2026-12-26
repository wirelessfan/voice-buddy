# bk-buddy — BK7258 平台移植契约

> 本文件定义 BK7258 接入 voice-buddy 的**约束与映射**，不含平台实现代码。通用契约见根 `AGENTS.md` 与 `sdk/AGENTS.md`；硬件资料见 `hw_design/platform_docs/bk7258/README.md`；评分依据见 `hw_design/workflow/08_wifi_audio_soc_candidates.md`。

## 1. 平台定位与版本锁定

| 项目 | 约定 |
|---|---|
| 芯片 | 博通集成 BK7258，首选 `BK7258QN6855`（4M Flash + 4M PSRAM SiP，QFN68 8×8，1000+ ¥10.024） |
| 平台角色 | **全双工首发**：Wi-Fi 6 TWT + 16 µA deep sleep + 端侧 AEC/NS/KWS（预编译库）+ 火山 RTC / OTA A/B 参考工程 |
| SDK 标签 | `bekencorp/bk_avdk_smp` 与 `bekencorp/bk_solution_ai` **必须同锁 `release/v3.1.1.x`**（本地已验证 `release/v3.1.1.8`）；严禁使用 `v4.0.1.x`（属 BK7259） |
| 本地源码 | `vendor/bekencorp/`，`.gitignore` 已忽略；仅作 API 与工程结构验证，不入库、不整仓拷入 `bk-buddy/` |
| 参考工程 | `beken_genie`（AEC/NS/KWS + 声网 RTC）、`volc_rtc`（火山 RTC）、`volc_rtc_ab`（OTA A/B） |

## 2. 架构要点（影响 OSAL 抽象）

- **AP/CP 双核 AMP**：AP 侧 Arm v8-M STAR-MC1 480 MHz 跑 FreeRTOS SMP 与应用；CP 侧负责 Wi-Fi/BT 协议栈，通过 IPC 通信。`bk_avdk_smp/ap/` 与 `cp/` 的 API 不能混用。
- **系统头**：`ap/components/bk_rtos/include/sys_rtos.h` → `common/bk_include.h`；`ap/components/bk_rtos/freertos/v10/rtos_impl.h` 提供 FreeRTOS 对接。
- **编译**：`make bk7258 SDK_DIR=<sdk>`；Windows 需 `core.autocrlf false` 与 Armino Bash / Docker `bekencorp/armino-idk:1.5+`，产物 `all-app.bin` 经 BKFIL 走 DL_UART0 烧录（115200 bps）。

## 3. 与 `sdk/common` 的能力映射（调研实证）

所有平台差异**只在 `products/bk-buddy/port/` 内实现**，通过 `vb_platform_register()` 注入；头文件名称仅作为移植映射参考，不得进入 `sdk/`。

| `sdk/common` 模块 | BK7258 侧对应实现 | 移植注意 |
|---|---|---|
| `vb_osal` | FreeRTOS SMP（`rtos_impl.h`、`sys_rtos.h`、`bk_rtos`） | 核对 SMP 下的任务核绑定、tick 精度、ISR 安全与堆统计；`port/osal.c` 禁止暴露 `bk_err_t` |
| `vb_wifi` | `ap/include/modules/wifi.h`、`wifi_types.h`、`bk_wifi_*`、SoftAP/STA/scan/power-save demo | 配网失败、DHCP 超时、断线重连与退避须转成 `VB_ERR_*` 与统一状态事件 |
| `vb_net` | lwIP + mbedTLS（`XRADIO` 侧同族） | TCP/UDP/DNS/HTTP/TLS 与 XR872 共性最高，可直接共用 `sdk/common` 协议层 |
| `vb_audio` | DMIC / Audio ADC / Mono Audio DAC / I2S（按型号）、SBC 加速器、数字 EQ | **QN6855 无 I2S**；采样率/帧长/时间戳单调性须与 `vb_audio_frame_t` 对齐，热路径零 malloc |
| `vb_aec` | `aec.h` / `aec_v3.h` / `aec_algorithm.h` + `libaec.a`、`libaec_v3.a`、`libaud_ns.a`、`libaud_vad.a`、`libagc.a` | **仅预编译库 + 公开头文件，算法源码不开放**；`port/aec.c` 只做 `vb_aec_ops_t` 适配与参数透传，禁止假设可改内核 |
| `vb_pm` | `ap/include/modules/pm.h`（`wakeup_source_t`、电源域与投票、TWT） | 睡眠前须挂起 Wi-Fi/音频/云连接；唤醒源统一映射为 `VB_PM_WAKE_*`，不泄漏 `PM_POWER_MODULE_NAME_*` |
| `vb_ota` | `ap/include/modules/ota.h`（`bk_ota_get_current_partition`、`bk_ota_register_temp_partition_callback`、`bk_ota_confirm_update_partition`、`bk_ota_accept_image`） | 天然支持 A/B 双分区与确认/回滚；`port/ota.c` 把回调桥接到 `vb_ota` 状态机，掉电不得变砖 |
| `vb_log` | `BK_LOG` 系列 | 通过 OSAL 注入 sink，公共代码不直接调用平台日志宏 |

## 4. 与 XR872 的共性（决定 `sdk/common` 边界）

| 层面 | XR872 / xradio-skylark-sdk | BK7258 / Armino v3.1.1.8 | 共性结论 |
|---|---|---|---|
| RTOS | FreeRTOS | FreeRTOS SMP（AP/CP） | **可统一 OSAL**，注意 SMP 与核绑定差异留在 `port/` |
| 网络栈 | lwIP + mbedTLS | lwIP + mbedTLS | **完全共通**，HTTP/MQTT/WebSocket/TLS 与云端协议可下沉 `sdk/common` |
| Wi-Fi | WLAN/配网/连接 | STA/SoftAP/scan/TWT | 抽象 `vb_wifi` 状态机与统一事件，命令集映射留 `port/` |
| 音频 | Codec/DMIC + 参考 AEC 打断唤醒设计 | DMIC/Audio ADC + 预编译 AEC/NS/VAD 库 | 抽象 `vb_audio` 帧 I/O 与 `vb_aec` 开关/参数/事件，算法实现不进 `sdk/` |
| OTA | `XRADIO_OTA_Developer_Guide` 分区升级 | A/B 分区 + confirm/accept | 抽象「下载→校验→切换→确认/回滚」状态机 |
| 低功耗 | `XRADIO_PM_User_Guide` | 43 µA sleep / 16 µA deep sleep / 2.5 µA shutdown + 电源域投票 | 抽象状态机 + 唤醒源 + 外设挂起钩子 |
| 云端 | 统一经 `sdk/cloud` | 同左 | **平台无关**，可直接共用网关协议与长期记忆逻辑 |

## 5. 硬约束与检查清单

- [ ] 不在 `sdk/` 中出现 `bk_*`、`rtos_impl.h`、`PM_*`、`AECContext` 等平台符号或 `#ifdef CONFIG_BK7258`。
- [ ] 不把 `vendor/bekencorp/` 或 `bk_solution_ai` 的整仓源码拷入本仓库；借鉴接口形态时注明来源与 Apache-2.0 许可。
- [ ] `port/audio.c` 与 `port/aec.c` 明确帧长/采样率/参考通道对齐策略，并列出「待实机验证」项（ERLE、播放并发唤醒率、打断时延）。
- [ ] `config/` 中的引脚与外设映射与 `hw_design/` 定稿逐脚表一致（特别注意 QN6855 无 I2S）。
- [ ] 最小自检链：OSAL 调度 → Wi-Fi 连接 → 音频 loopback / AEC → 云端 ping → OTA A/B 回滚 → 深睡唤醒恢复。
