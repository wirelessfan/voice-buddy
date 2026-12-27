# BK7258 接入架构与双平台边界设计（`PORTING_ARCH.md`）

> 本文档定义 `products/bk-buddy/` 接入 `voice-buddy` 的工程架构、SDK 裁剪边界、以及与 `products/xr-buddy/`（XR872）在 `sdk/common/` 及网络/安全库（lwIP / mbedTLS / FreeRTOS）层面的复用策略。
> 平台硬约束与型号锁定见 `products/bk-buddy/AGENTS.md`；公共层契约见 `sdk/AGENTS.md`。

## 1. 目标芯片与 SDK 基线

| 维度 | 基线约定 | 说明 |
| :--- | :--- | :--- |
| 目标型号 | `BK7258QN6855`（QFN68 8×8） | 4 MB SiP Flash + 4 MB SiP PSRAM；**1 路 Audio ADC + 1 路 Mono DAC + 1 路 DMIC，无 I2S** |
| 核心架构 | AP/CP 双核 AMP | AP 侧 ARMv8-M STAR-MC1（480 MHz，FreeRTOS SMP，跑应用与音频）；CP 侧负责 Wi-Fi/BT 协议栈与启动控制，经 IPC 通信 |
| 锁定 SDK | `bekencorp/bk_avdk_smp` + `bekencorp/bk_solution_ai` | 同锁 **`release/v3.1.1.x`**（已验证 `release/v3.1.1.8`）；严禁使用 `v4.0.1.x`（属 BK7259） |
| 本地存放 | `vendor/bekencorp/`（`.gitignore` 忽略） | 仅作编译与接口参考，不把原厂整仓源码拷入 `products/bk-buddy/` |
| 构建方式 | `make bk7258 SDK_DIR=<sdk>`（CMake + Kconfig） | 产物 `all-app.bin` 经 BKFIL 走 `DL_UART0`（115200 bps）烧录 |

## 2. lwIP 与 mbedTLS 跨平台统一策略

为了在 XR872 与 BK7258 之间获得最低的长期维护成本，对 **mbedTLS** 与 **lwIP** 按底层耦合度采取差异化统一策略：

### 2.1 mbedTLS：统一升级到同一版本（推荐）
- **版本锚点**：以 BK7258 `release/v3.1.1.8` 所用 mbedTLS 版本为准（确认精确版本号后写入本节），作为 XR872 与 BK7258 的共同基线。
- **可行性原因**：mbedTLS 是纯用户态密码库，对外仅依赖 `send/recv` 传输回调、熵源（`hardware_poll`）、时间函数与可选硬件加解密 ALT 钩子，不绑定 Wi-Fi MAC 驱动 ABI。
- **落地结构**：
  - 公共层维护统一裁剪配置 `vb_mbedtls_config.h`（仅开启 ECDHE-ECDSA/RSA + AES-128-GCM + SHA256，关闭冗余密码套件与不必要 X.509 扩展）与统一客户端封装 `sdk/common/src/vb_tls_mbedtls.c`。
  - **XR872 内存/硬件注意**：XR872 仅 412 KB SRAM + 2 MB Flash，切换统一 mbedTLS 时先关闭或重适配 XRadio 私有 CE ALT 宏，并收紧 `MBEDTLS_SSL_IN_CONTENT_LEN` / `OUT_CONTENT_LEN` 或将 TLS I/O 缓冲放入 PSRAM。

### 2.2 lwIP：底层保留各原厂 SDK 版本，上层统一 BSD Socket 适配层
- **不强行替换 XR872 底层 lwIP 的原因**：lwIP 的 `struct netif`、`struct pbuf` 扩展字段、零拷贝 RX 钩子与各家**闭源 Wi-Fi MAC 库**（XR872 `libwlan.a`、BK7258 CP 侧 IPC Wi-Fi 栈）存在强二进制 ABI 耦合。跨芯片强换 lwIP 源码会带来极高的隐性崩溃与维护成本。
- **低成本统一方案**：lwIP 2.0.x 与 2.1.x 的标准 BSD Socket API（`socket`、`connect`、`send`、`recv`、`select`、`setsockopt`、`getaddrinfo`、`close`）高度一致。将当前 `products/xr-buddy/port/xr872_net_lwip.c` 中的 `OS_ThreadSuspendScheduler()` 替换为 `vb_osal` 互斥锁后，直接沉淀为公共 `sdk/common/src/vb_net_bsd.c`，由 XR872 与 BK7258 共用。

## 3. 双平台分层架构与职责边界

严格遵守 `sdk/AGENTS.md` 依赖方向：`products/bk-buddy/` 依赖 `sdk/common/`，并通过 `vb_platform_register()`（或 `vb_common_init()`）一次性注入 `vb_platform_ops_t`；`sdk/common/` 严禁出现 `bk_*`、`rtos_impl.h`、`PM_*`、`AECContext` 或 `#ifdef CONFIG_BK7258`。

```text
products/bk-buddy/
├── AGENTS.md              # 平台契约与硬约束
├── PORTING_ARCH.md        # 本文档：接入架构与边界
├── config/                # 板级引脚、时钟、音频增益(留 6 dB headroom)、Kconfig 裁剪片段
├── port/
│   ├── bk7258_port.c/h    # 聚合初始化，组装 vb_platform_ops_t 并调用 vb_platform_register()
│   ├── bk7258_osal.c/h    # FreeRTOS SMP -> vb_osal_ops_t（映射错误码，屏蔽 bk_err_t）
│   ├── bk7258_wifi.c/h    # bk_wifi_* -> vb_wifi_ops_t（事件上报给 vb_wifi_sm）
│   ├── bk7258_net.c/h     # 网卡就绪/熵源钩子 + 复用 sdk/common 的 vb_net_bsd & vb_tls_mbedtls
│   ├── bk7258_audio.c/h   # Audio ADC / DMIC / Mono DAC（16 kHz / 10 ms，零 malloc，提供数字 ref）
│   ├── bk7258_aec.c/h     # 预编译 libaec_v3.a / libaud_ns.a -> vb_aec_ops_t（强制数字 ref 旁路）
│   ├── bk7258_ota.c/h     # bk_ota_* A/B 分区 confirm/accept -> vb_ota_ops_t
│   └── bk7258_pm.c/h      # ap/include/modules/pm.h（TWT/电源域投票/16 uA 深睡）-> vb_pm_ops_t
└── app/                   # 最小产品入口（启动自检链 + 驱动 sdk/common 会话管线）
```

### 3.1 模块复用与隔离矩阵

| 层级 / 模块 | XR872 (`xr-buddy`) | BK7258 (`bk-buddy`) | 复用边界结论 |
| :--- | :--- | :--- | :--- |
| 业务与协议（`vb_session` / `vb_cloud_proto` / `vb_pipe` / `vb_vad` / `vb_adpcm` / `vb_ringbuf`） | `sdk/common/` | `sdk/common/` | **100% 源码共用** |
| 状态机（`vb_wifi_sm` / `vb_ota_sm` / `vb_pm_sm`） | `sdk/common/` | `sdk/common/` | **100% 源码共用** |
| 网络与 TLS（`vb_net_ops_t` + TLS） | 原厂 lwIP + 统一 `vb_net_bsd.c` + 统一 mbedTLS | 原厂 lwIP + 统一 `vb_net_bsd.c` + 统一 mbedTLS | **Socket 适配与 mbedTLS 全共用**，底层 lwIP 保留原厂 |
| OSAL（`vb_osal_ops_t`） | FreeRTOS | FreeRTOS SMP（AP 侧） | 可抽公共 `vb_osal_freertos.c` 主干，PSRAM 堆与 SMP 核绑定留 `port/` |
| 音频与 AEC（`vb_audio_ops_t` / `vb_aec_ops_t`） | Codec/DMIC + 软件 AEC | 1×ADC + 1×Mono DAC + 预编译 `libaec_v3.a` | 接口共用，实现留 `port/`；BK7258 **强制数字 ref 旁路** |
| Wi-Fi / OTA / PM / Flash KV | XRadio 私有 HAL | Armino AP 侧模块 API | 各自独立实现 `port/`，错误码统一转 `VB_ERR_*` |

## 4. `bk_avdk_smp` 最小裁剪清单

`products/bk-buddy/` **只取 Armino 底盘，不引入 `bk_solution_ai` 的整套业务框架**；`beken_genie`、`volc_rtc`、`volc_rtc_ab` 仅作 Kconfig、音频管线初始化与 A/B OTA 分区表参考。

- **保留组件**：AP/CP 基础启动与 IPC、Wi-Fi 6 STA + TWT、lwIP、FreeRTOS SMP、Audio ADC/DAC + DMA、预编译 `libaec.a`/`libaec_v3.a`/`libaud_ns.a`/`libaud_vad.a`/`libagc.a`、A/B OTA、PM 电源域。
- **默认裁剪**：H.264/JPEG 编解码、LCD/RGB/8080/DMA2D/ROTT 显示、DVP 摄像头、BT Classic、第三方语音云上层 SDK（声网/火山 RTC 业务层），为 `voice-buddy` 公共栈、统一 mbedTLS、音频缓冲与后续 JerryScript 留足 Flash/PSRAM 空间。

## 5. 音频与 AEC 关键设计约束（对齐 `AGENTS.md` §4）

1. **单 ADC + 数字参考旁路**：`BK7258QN6855` 仅有 1 路 Audio ADC，AEC 参考信号 `ref` 必须取自**混音后、送入 DAC 之前**的数字 PCM 样本（包含数字音量、EQ、提示音与云端下行语音），严禁默认采用 ADC2 模拟回采。
2. **帧对齐契约**：`mic` 与 `ref` 严格对齐 16 kHz、16-bit、10 ms（160 samples/帧）及单调帧序号；`bk7258_audio.c` 与 `bk7258_aec.c` 共享同一套静态/预分配帧缓冲，热路径零 `malloc`。
3. **功放余量**：`config/` 音量表与硬件原理图预留约 6 dB headroom，防止功放削波引入超出线性 AEC 能力的非线性失真。

## 6. 分阶段演进与验收门禁

1. **阶段 1 — 抽离跨平台 BSD Socket 层（与当前 XR872 移植并行）**
   - 将 `products/xr-buddy/port/xr872_net_lwip.c` 中的调度器锁替换为 `vb_osal` 互斥锁，沉淀为 `sdk/common/src/vb_net_bsd.c`，并保持 `sdk/common` 与 `host-buddy` 全量单测通过。
2. **阶段 2 — 锁定并统一 mbedTLS 版本**
   - 确认 `vendor/bekencorp/`（`release/v3.1.1.8`）内 mbedTLS 精确版本号；在 `sdk/` 建立 `vb_mbedtls_config.h` 与 `vb_tls_mbedtls.c`，先在 Host 与 XR872 上完成 HTTPS/TLS 联调与 RAM/Flash 预算核算。
3. **阶段 3 — `products/bk-buddy/` 最小闭环上板**
   - 按 `OSAL → Wi-Fi → Net/TLS → Audio loopback + AEC → Cloud ping/语音回合 → OTA A/B 回滚 → 深睡唤醒恢复` 顺序完成最小自检链。
   - 实机验证前，以下指标统一标记为「**待样机验证**」：单讲 ERLE ≥ 20–25 dB、双讲语音清晰度、播放并发唤醒率、打断时延（目标 < 300 ms）、Deep Sleep 实测电流。
