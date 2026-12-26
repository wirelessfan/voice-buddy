---
name: voice-buddy-osal-port
description: 设计或移植 voice-buddy 的设备抽象层时使用：先完成 FreeRTOS→OSAL 对接，再以 xradio 为基准抽象 WiFi/lwIP 与 voice/AEC，最后按 register+callback 把 xr/esp/bk/linux/win 平台接入 sdk。
---

# voice-buddy OSAL 与平台移植

用于 `sdk/` 抽象定义和 `products/<platform>-buddy/port/` 平台实现。契约依据 `sdk/readme.txt` 与 `sdk/AGENTS.md`。

## 1. 三步走顺序（不要跳步）

1. **OSAL 先行**：定义任务、互斥、信号量、队列、软件定时器、sleep/tick、内存统计接口；第一步完成 FreeRTOS → OSAL 对接。
2. **WiFi / lwIP 抽象**：按 xradio 的接口形态定基准：扫描、配网、连接、断开、状态事件；TCP/UDP/DNS/HTTP 基础能力。先满足 `xr-buddy`，再泛化。
3. **voice / AEC 抽象**：按 xradio 定基准：音频帧采集/播放、AEC 开关与参数、打断唤醒事件、ASR 结果事件、VAD/音量等通用控制。

## 2. 注册契约（平台 → sdk）

每个平台在 `products/<platform>-buddy/port/` 中实现一次 `vb_platform_register()`，集中注入所有能力：

```c
typedef struct {
    const vb_osal_ops_t  *osal;
    const vb_wifi_ops_t  *wifi;
    const vb_net_ops_t   *net;
    const vb_audio_ops_t *audio;
    const vb_aec_ops_t   *aec;
    const vb_pm_ops_t    *pm;
    const vb_ota_ops_t   *ota;
} vb_platform_ops_t;

int vb_platform_register(const vb_platform_ops_t *ops, void *ctx);
```

- 未支持的模块允许传 `NULL`，但 `sdk/` 必须优雅降级并明确报错，不得崩溃。
- 注册发生在系统初始化早期，注册后不允许替换 ops；重复注册返回明确错误码。
- 所有 ops 的第一个参数是该模块自己的 `ctx`，避免隐式全局单例。

## 3. 回调与线程上下文

| 回调类型 | 允许上下文 | 约束 |
|---|---|---|
| 网络收包 / 音频帧 | 平台任务或 DMA 完成回调 | 不做阻塞、不 malloc；投递到 OSAL 队列 |
| 连接状态 / 唤醒事件 | 平台事件任务 | 可发队列/置事件，不直接调用重量级业务逻辑 |
| 定时器 / 低功耗唤醒 | OSAL 定时器任务 | 幂等，允许被延迟触发 |

公共层不得假设回调运行在哪个 RTOS 任务上；所有跨模块交互经 OSAL 队列/事件完成。

## 4. 新平台移植检查清单

- [ ] `port/osal.c`：任务栈、优先级映射、互斥/信号量/队列、tick 与时基精度是否验证？
- [ ] `port/wifi.c` 与 `port/net.c`：配网失败、DHCP 超时、断线重连、DNS 失败是否有事件与退避策略？
- [ ] `port/audio.c` 与 `port/aec.c`：采样率/帧长/通道数、时间戳单调性、AEC 参考通道是否对齐？
- [ ] `config/`：引脚与外设映射是否与 `hw_design/` 定稿引脚表一致？
- [ ] 是否只改 `port/` 与 `config/`，没有修改 `sdk/` 头文件来迁就某个芯片？
- [ ] 编译宏是否集中在构建文件，而非散落在公共源码？
- [ ] 是否提供最小自检：OSAL 任务调度 → WiFi 连接 → 音频_loopback → 云端 ping？

## 5. 从外部 SDK 抽取代码时

参考 `xradio-skylark-sdk` 等外部库时，只抽取「接口形态与驱动封装」，把芯片类型、寄存器操作、配网私有结构留在 `port/` 内；在提交中注明借鉴来源与许可，不整仓拷入。
