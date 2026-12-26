# host-buddy — host/CI 参考平台（M1）

> 不是产品固件，也不对应任何芯片：把 `sdk/common` 的 ops 用 mock 全部实现，在 PC 上跑通
> 「虚拟时钟 → 播放/参考 tee → 房间回声 → 麦克风帧 → 环形缓冲 → AEC → WAV」闭环，
> 在拿板子之前暴露契约漏洞（M1 已暴露并修正：`vb_osal` 对象缺少显式句柄，见 `sdk/common/include/vb_osal.h` v0.2）。

## 目录

| 路径 | 内容 |
|---|---|
| `config/host_defaults.h` | 16 kHz / 10 ms（160 点）/ AEC 64 taps / 房间 32 taps |
| `port/host_buddy.h` | mock 上下文 `vb_host_ctx_t`（osal/audio/aec）与内部接口 |
| `port/platform_mock.c` | 聚合 `vb_platform_ops_t`（M1：osal/audio/aec；wifi/net/pm/ota/cloud 为 NULL） |
| `port/osal_mock.c` | 虚拟时钟 + 周期定时器（句柄式）；任务/mutex/sem/queue 返回 `VB_ERR_NOT_SUPPORTED` |
| `port/audio_mock.c` | 16 kHz/10 ms 单声道 int16；`play_ref` 锁存「送 DAC 的最终 PCM」；`vb_host_audio_emit` 模拟 DMA 回调；WAV 写出 |
| `port/aec_mock.c` | 房间回声模型（`vb_host_room_*`）+ demo 级 NLMS AEC + ERLE 统计 |
| `tests/test_m1.c` | 300 帧（3 s）端到端：逐帧断言、零积压、ERLE、负例、WAV 产物 |

## 运行

```bash
make -C products/host-buddy test
```

成功时会打印 `AEC mock: ERLE = xx dB ...` 与 `PASS: host-buddy M1 ...`，并在 `build/` 生成 `m1_mic.wav`（仅回声的麦克风信号）与 `m1_out.wav`（AEC 输出）。

本机（Windows Git Bash）环境备注：PATH 需前置 MSYS2 工具链，`export PATH="/c/msys64/usr/bin:/c/msys64/mingw64/bin:$PATH"`，否则 `make` 会落到旧版 GNU Make 3.81 并静默失败。

## M1 已断言的契约点

- 注册后能力位 = `OSAL | AUDIO | AEC`，重复注册被拒，`vb_platform_ctx()` 返回平台上下文。
- `vb_aec.process` 拒绝长度不一致、空指针、非 16 kHz/160 点，`out` 元数据与 `mic` 同帧（时间戳一致 → 0 帧算法时延）。
- `VB_AEC_PARAM_REF_DELAY` 非 0 在数字旁路 mock 中返回 `VB_ERR_NOT_SUPPORTED`；`EC_DEPTH` 越界拒绝。
- 音频未 `start` / 已 `stop` 时 `emit` 返回状态错误；`play_ref` 传入的样本与 AEC 实际用到的参考逐点相等。
- 每 10 ms tick 后 `frames_in == frames_out == ticks`，环形缓冲归零、无丢弃。
- NLMS 在噪声参考 + 4 抽头房间回声下，收敛后 ERLE > 15 dB（mock 数值，不代表产品指标）。

## M1 未覆盖（留给 M2/M3）

- 任务/互斥/信号量/队列、真实并发与 ISR 语义；wifi/net/pm/ota/cloud mock 与状态机；
  VAD/KWS 事件与 `vb_session` 闭环；真实 AEC 指标（双讲、播放并发唤醒、打断时延）一律「待样机验证」。
