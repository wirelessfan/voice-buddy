# sdk 原型方案（2026-12-26，供各平台对齐）

> 目标：把已冻结的契约头变成**一条在 host 上能跑通、能回归的闭环**，再让 `bk-buddy` / `xr-buddy` 只写 `port/`。
> 状态：公共音频链路正在分阶段实现：协议/ADPCM、`vb_vad`/`vb_pipe` 与 VPS 本地 stub `/v1/audio` 已有本地回归；真实 ASR、HTTP transport、XR872 guest 源码接线与真板验证仍待完成。历史 M1/M2 状态请勿当成本轮验证证据。

## 1. 已有资产（不要重做，也不要另起命名）

| 层 | 内容 | 状态 |
|---|---|---|
| 契约 | `sdk/common/include/*.h`（types/log/osal/wifi/net/audio/aec/pm/ota/cloud/platform），纯 C99、无平台宏 | ✅ v0.5.0（osal 句柄 v0.2；wifi 扫描结果/SoftAP/事件信息 v0.3；ota 持久态/abort/chunk 契约 v0.4；pm 三层模式/`get_info`+`enter`/唤醒源 v0.5） |
| 注册表 | `sdk/common/src/vb_platform.c`、`vb_log.c`（单实例、重复注册拒绝、未支持模块降级） | ✅ |
| 回归 | `sdk/common/tests/test_common.c` + `Makefile` + `.github/workflows/sdk-common.yml` | ✅ 编译校验通过（ARM GCC） |
| 平台契约 | `products/bk-buddy/AGENTS.md`（§4 AEC 参考通道强制约束）、`xr-buddy/AGENTS.md` | ✅ 文档就绪 |

**约束**：不要在 `sdk/` 下再新建 `osal/`、`net/`、`audio/` 平行目录。接口与实现统一收口在 `sdk/common/`，避免两套命名。

## 2. 原型分三层

```
L0 契约层   sdk/common/include/*.h               （v0.5.0；wifi/ota/pm 取据 docs/*_port_mapping.md）
L1 公共运行时 sdk/common/src/vb_*.c              （已有 vb_ringbuf、vb_wifi_sm、vb_ota_sm、vb_pm_sm；session/pipe 待做）
L2 参考平台 products/host-buddy/                 （已有 osal/audio/aec/wifi/ota/pm mock + test_m1/test_wifi_sm/test_ota_sm/test_pm_sm；net/cloud 待 M3）
L3 薄 port  products/{bk,xr}-buddy/port/*.c      （最后写，只做 API 翻译）
```

### L1 公共运行时——建议第一版只做这 6 个文件

| 文件 | 职责 | 依赖 |
|---|---|---|
| `src/vb_ringbuf.c` + `include/vb_ringbuf.h` | 定长环形缓冲（字节/帧两种视图），SPSC 语义注释清楚 | 无 |
| `src/vb_pool.c` + `include/vb_pool.h` | 静态帧池：16 kHz / 10 ms（160 点）帧对象复用，**零 malloc** | 无 |
| `src/vb_wifi_sm.c` + `include/vb_wifi_sm.h` | 配网/连接状态机：`IDLE/SCANNING/CONNECTING/ONLINE/BACKOFF/AP`，扫描/连接超时、指数退避+抖动+上限、手动断开保护、事件去重；**已完成（M2 WiFi 部分）** | vb_wifi + vb_osal |
| `src/vb_ota_sm.c` + `include/vb_ota_sm.h` | 下载进度→finish 校验布防→启动恢复待确认→confirm/超时自动回滚/失败自动 abort；XR872（无确认/无回滚）与 BK7258 A/B 差异由 `get_info` 与 ops 返回值吸收；**已完成（M2 OTA 部分）** | vb_ota + vb_osal |
| `src/vb_pm_sm.c` + `include/vb_pm_sm.h` | `RUN→SLEEPING→RUN`（深睡被接受等待复位/冷启动 `boot_wake`）；参数/能力校验、休眠锁 `lock_mask`、`VB_EVENT_PM_WAKE`、唤醒源归一与统计；驱动挂起回调留在 port 内注册；**已完成（M2 PM 部分）** | vb_pm |
| `src/vb_session.c` | 文本和 ADPCM 音频会话入口：upload source/cancel、voice_result 校验、取消后迟到响应忽略 | vb_cloud + vb_cloud_proto |
| `src/vb_vad.c` + `src/vb_adpcm.c` + `src/vb_pipe.c` | 10ms 能量 VAD/端点裁尾与固定缓冲连续 ADPCM 编码 | audio PCM16 |

当前还缺：真实 HTTP transport、transport 超时/有限重试状态机和 pipe→session 应用层编排。

### L2 参考平台 `products/host-buddy/`（纯 host 运行；M1/M2 已落地，net/cloud 待 M3）

| 文件 | mock 行为 | 状态 |
|---|---|---|
| `port/platform_mock.c` | 组装 `vb_platform_ops_t` 并 `vb_platform_register()`；wifi/pm/ota 已接入，net/cloud 为 NULL | M1/M2 已实现 |
| `port/osal_mock.c` | 单线程虚拟 tick（`vb_host_osal_advance`）+ 周期定时器（句柄式）；任务/mutex/sem/queue 返回 `VB_ERR_NOT_SUPPORTED` | M1 已实现（并发原语未模拟） |
| `port/audio_mock.c` | `vb_host_audio_emit` 模拟 DMA 注入 16 kHz/10 ms mic 帧；`play_ref` 锁存「送 DAC 的最终 PCM」；WAV 写出（`vb_host_wav_write`） | M1 已实现 |
| `port/aec_mock.c` | 房间回声模型（`vb_host_room_*`，4 抽头）把 ref 混进 mic；demo 级 NLMS 自适应滤波；ERLE 统计与复位 | M1 已实现 |
| `port/wifi_mock.c` | v0.3.0 `vb_wifi_ops` mock：记录调用/参数、注入返回码、测试显式 `emit_*` 模拟驱动事件（不模拟策略） | M2 已实现 |
| `port/net_mock.c` / `cloud_mock.c` | 脚本化网关：注入 RTT、断线、超时、坏包 | 待 M3 |
| `port/pm_mock.c` / `ota_mock.c` | `ota_mock.c`：XR 型/BK A/B 型持久语义、`vb_host_ota_simulate_reboot` 掉电重启、37% 写失败字节位注入、`get_info` 失败注入（已实现）；`pm_mock.c`：XR 型/BK 型/裁剪能力 profile、`enter` 原地返回/深睡接受（`out_wake=0`）与 `out_wake` 注入、`vb_host_pm_simulate_cold_boot` 冷启动 `boot_wake`（已实现） | M2 已实现 |
| `tests/test_m1.c` + `Makefile` | `make -C products/host-buddy test` 跑 300 帧端到端 + `test_wifi_sm` + `test_ota_sm` + `test_pm_sm`：逐帧断言、零积压、0 帧算法时延、ERLE > 15 dB、WAV 产物；双平台 profile 的 WiFi/OTA/PM 状态机回归 | M1/M2 已实现 |

价值：**在拿板子之前暴露契约漏洞**（例如 `vb_aec` 的帧对齐、`vb_ota` 的回滚语义、`vb_pm` 的挂起顺序），改头文件只改一处。
**M1 已暴露并修复的第一个契约缺陷**：`vb_osal` 的 mutex/sem/queue/timer 原来 create 返回 `int` 但后续操作不带句柄，实现端只能退化成单实例；现在统一为「create 返回 id，后续操作显式传入 id」，`VB_COMMON_VERSION` 升到 `0.2.0`。

### L3 薄 port（放最后）

`products/bk-buddy/port/{platform,osal,wifi,net,audio,aec,pm,ota}.c`——先照 `bk_solution_ai/projects/beken_genie` 的调用顺序写，只做三件事：类型翻译（`bk_err_t`→`VB_ERR_*`）、事件桥接（平台回调→ops 回调）、资源归位（ctx 分配与释放）。
**每步验证完只动 `port/` 和 `config/`；若被迫改 `sdk/` 头文件，说明 L1/L2 漏了契约，回补契约再继续。**

## 3. 里程碑与验收

| 里程碑 | 内容 | 验收 |
|---|---|---|
| M0 | 契约 + 注册表（已完成） | `make -C sdk/common test` 编译通过；ARM GCC `-Werror` 干净 |
| M1 ✅ | `host-buddy` + `osal/audio/aec` mock + `vb_ringbuf` | **已完成（2026-12-26）**：`make -C products/host-buddy test` 300 帧通过，零积压/0 帧算法时延断言、ERLE 91.5 dB（mock）、WAV 产物 |
| M2 ✅ | wifi / ota / pm 三个状态机 | **WiFi 已完成（2026-12-26）**：契约取据 `sdk/common/docs/wifi_port_mapping.md`（先核对 XR872/BK7258 真实 API 再修订 `vb_wifi.h` v0.3.0）；`vb_wifi_sm` + `wifi_mock` + `tests/test_wifi_sm.c` 跑通扫描/连接/超时/退避封顶/抖动/手动断开/AP/事件去重。**OTA 已完成（2026-12-26）**：契约取据 `sdk/common/docs/ota_port_mapping.md`（`vb_ota.h` v0.4.0：双芯片真实 OTA 接口 → 仅保留引导持久态 + `abort`）；`vb_ota_sm` + `ota_mock` + `tests/test_ota_sm.c` 跑通 XR 永久切换、BK A/B 确认、确认超时回滚/回滚失败、37% 写入失败掉电重试、失败自动 abort。**PM 已完成（2026-12-26）**：契约取据 `sdk/common/docs/pm_port_mapping.md`（`vb_pm.h` v0.5.0：三层模式对齐 + `get_info`/`enter` + 唤醒源归一）；`vb_pm_sm` + `pm_mock` + `tests/test_pm_sm.c` 跑通 XR/BK/裁剪 profile 能力校验、休眠锁阻塞、原地唤醒事件、深睡 SLEEPING/冷启动 `boot_wake`、DEEP 原地返回与进入失败 |
| M3（语音链路进行中） | 协议、连续 IMA ADPCM、VAD/pipe、音频上传契约、VPS stub handler | 本地 C/Python 单测及 SDK session 101 轮、HTTP 100 轮通过；真实 ASR、`vb_net` HTTP transport、XR872 QEMU 公共语音流程与源码编译仍待做，详见 `docs/voice-pipeline-validation.md` |
| M4 | `bk-buddy` 薄 port | 真板最小闭环：OSAL 调度→Wi-Fi→音频 loopback/AEC→云端 ping→OTA A/B 回滚→深睡唤醒恢复 |

## 4. 两条容易踩错的工程决定（与 review 的差异）

1. **AEC 不需要第二路 ADC**：`ref` 走混音后/DAC 前的数字旁路（见 `products/bk-buddy/AGENTS.md` §4 与 `sdk/common/include/vb_aec.h` 契约）。`QN6855` 只有 1 路 Audio ADC，现有契约已按此写死；第二路 ADC 仅留给模拟 AUX 直通等「参考只在模拟域」的场景。
2. **`bk-buddy` 不引入 CMake**：Armino v3.1.1.8 用 `make bk7258 SDK_DIR=...`（入口 `tools/build_tools/build_files/project_main.mk`）。`bk-buddy/` 提供 `bk_buddy.mk`（列出 `sdk/common` 源文件与 include 路径）并被 Armino 工程 include，不另造构建体系，也不拷 SDK。

## 5. 明确不做

- 不引入 C++、异常、RTTI；不用动态分配做热路径缓冲。
- 不把 AEC/NS/KWS 算法搬进 `sdk/`（预编译库只在 `port/` 内适配）。
- 不在 host 原型里模拟 RF/功耗数值；涉及实机的指标统一标「待样机验证」。
