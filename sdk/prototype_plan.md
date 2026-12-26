# sdk 原型方案（2026-12-26，供各平台对齐）

> 目标：把已冻结的契约头变成**一条在 host 上能跑通、能回归的闭环**，再让 `bk-buddy` / `xr-buddy` 只写 `port/`。
> 状态：契约骨架已落地（`sdk/common`，11 个接口头 + 注册表 + host 编译回归），公共运行时与参考平台**尚未开始**——这是下一步唯一焦点。

## 1. 已有资产（不要重做，也不要另起命名）

| 层 | 内容 | 状态 |
|---|---|---|
| 契约 | `sdk/common/include/*.h`（types/log/osal/wifi/net/audio/aec/pm/ota/cloud/platform），纯 C99、无平台宏 | ✅ 已冻结 v0.1.0 |
| 注册表 | `sdk/common/src/vb_platform.c`、`vb_log.c`（单实例、重复注册拒绝、未支持模块降级） | ✅ |
| 回归 | `sdk/common/tests/test_common.c` + `Makefile` + `.github/workflows/sdk-common.yml` | ✅ 编译校验通过（ARM GCC） |
| 平台契约 | `products/bk-buddy/AGENTS.md`（§4 AEC 参考通道强制约束）、`xr-buddy/AGENTS.md` | ✅ 文档就绪 |

**约束**：不要在 `sdk/` 下再新建 `osal/`、`net/`、`audio/` 平行目录。接口与实现统一收口在 `sdk/common/`，避免两套命名。

## 2. 原型分三层

```
L0 契约层   sdk/common/include/*.h               （已完成，冻结）
L1 公共运行时 sdk/common/src/vb_*.c              （下一步：状态机 + 缓冲 + 流水线，平台无关）
L2 参考平台 products/host-buddy/                 （mock 全部 ops，host 跑全链路回归）
L3 薄 port  products/{bk,xr}-buddy/port/*.c      （最后写，只做 API 翻译）
```

### L1 公共运行时——建议第一版只做这 6 个文件

| 文件 | 职责 | 依赖 |
|---|---|---|
| `src/vb_ringbuf.c` + `include/vb_ringbuf.h` | 定长环形缓冲（字节/帧两种视图），SPSC 语义注释清楚 | 无 |
| `src/vb_pool.c` + `include/vb_pool.h` | 静态帧池：16 kHz / 10 ms（160 点）帧对象复用，**零 malloc** | 无 |
| `src/vb_wifi_sm.c` | 配网/连接状态机：`IDLE→SCAN→CONNECT→DHCP→ONLINE→BACKOFF`，只调 `vb_wifi_ops` + osal 定时器 | vb_wifi |
| `src/vb_ota_sm.c` | `DOWNLOAD→VERIFY→WRITE→SWITCH→CONFIRM/ROLLBACK`，下载进度与确认超时可注入 | vb_ota |
| `src/vb_pm_sm.c` | `ACTIVE→SLEEP→DEEP→SLEEP→ACTIVE`，唤醒源位图 + 睡眠前外设挂起钩子 | vb_pm |
| `src/vb_session.c` | 语音会话状态机：`IDLE→WAKING→LISTEN→UPLINK→THINK→SPEAK`，`BARGE_IN` 从 SPEAK 直接回 LISTEN | vb_aec 事件 + vb_cloud |

可选第二批：`src/vb_pipe.c`（audio→aec→vad→session 回调串联）、`src/vb_cloud_proto.c`（网关 JSON 编解码，只走 `vb_net`）。
判据：**每个状态机只依赖 ops 与自己的 ctx**，可脱离硬件跑单测；回调上下文、重入约束在头文件写清。

### L2 参考平台 `products/host-buddy/`（新建，纯 host 运行）

| 文件 | mock 行为 |
|---|---|
| `port/platform_mock.c` | 组装 `vb_platform_ops_t` 并 `vb_platform_register()` |
| `port/osal_mock.c` | 单线程协作调度（或 pthread）+ 虚拟 tick，可手动推进时间 |
| `port/audio_mock.c` | 从 WAV 注入 16 kHz 单声道 mic 帧，把播放写入 WAV；`play_ref` 同时锁存参考 |
| `port/aec_mock.c` | 用固定 FIR `h` 把 ref 混进 mic，模拟回声；输出 ERLE 数值，可做 golden test |
| `port/net_mock.c` / `cloud_mock.c` | 脚本化网关：可注入 RTT、断线、超时、坏包 |
| `port/pm_mock.c` / `ota_mock.c` | 可注入「OTA 写到 37% 掉电」「睡眠被错误唤醒」 |
| `tests/` + `Makefile` | `make -C products/host-buddy test` 一条命令跑全链路 |

价值：**在拿板子之前暴露契约漏洞**（例如 `vb_aec` 的帧对齐、`vb_ota` 的回滚语义、`vb_pm` 的挂起顺序），改头文件只改一处。

### L3 薄 port（放最后）

`products/bk-buddy/port/{platform,osal,wifi,net,audio,aec,pm,ota}.c`——先照 `bk_solution_ai/projects/beken_genie` 的调用顺序写，只做三件事：类型翻译（`bk_err_t`→`VB_ERR_*`）、事件桥接（平台回调→ops 回调）、资源归位（ctx 分配与释放）。
**每步验证完只动 `port/` 和 `config/`；若被迫改 `sdk/` 头文件，说明 L1/L2 漏了契约，回补契约再继续。**

## 3. 里程碑与验收

| 里程碑 | 内容 | 验收 |
|---|---|---|
| M0 | 契约 + 注册表（已完成） | `make -C sdk/common test` 编译通过；ARM GCC `-Werror` 干净 |
| M1 | `host-buddy` + `osal/audio` mock | 16 kHz/10 ms 帧经 ringbuf 进 AEC mock 再出 WAV，端到端时延可断言 |
| M2 | wifi / ota / pm 三个状态机 | 每个状态至少一条正向 + 一条错误转移单测；故障注入后无死锁 |
| M3 | `vb_session` + `vb_pipe` | host 上跑通「唤醒→录音→上行→TTS 回放→AEC 参考 tee→打断→再听」全链路，输出会话日志 |
| M4 | `bk-buddy` 薄 port | 真板最小闭环：OSAL 调度→Wi-Fi→音频 loopback/AEC→云端 ping→OTA A/B 回滚→深睡唤醒恢复 |

## 4. 两条容易踩错的工程决定（与 review 的差异）

1. **AEC 不需要第二路 ADC**：`ref` 走混音后/DAC 前的数字旁路（见 `products/bk-buddy/AGENTS.md` §4 与 `sdk/common/include/vb_aec.h` 契约）。`QN6855` 只有 1 路 Audio ADC，现有契约已按此写死；第二路 ADC 仅留给模拟 AUX 直通等「参考只在模拟域」的场景。
2. **`bk-buddy` 不引入 CMake**：Armino v3.1.1.8 用 `make bk7258 SDK_DIR=...`（入口 `tools/build_tools/build_files/project_main.mk`）。`bk-buddy/` 提供 `bk_buddy.mk`（列出 `sdk/common` 源文件与 include 路径）并被 Armino 工程 include，不另造构建体系，也不拷 SDK。

## 5. 明确不做

- 不引入 C++、异常、RTTI；不用动态分配做热路径缓冲。
- 不把 AEC/NS/KWS 算法搬进 `sdk/`（预编译库只在 `port/` 内适配）。
- 不在 host 原型里模拟 RF/功耗数值；涉及实机的指标统一标「待样机验证」。
