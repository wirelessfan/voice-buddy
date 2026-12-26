# host-buddy — host/CI 参考平台（M1 音频/AEC + M2 WiFi）

> 不是产品固件，也不对应任何芯片：把 `sdk/common` 的 ops 用 mock 实现，在 PC 上跑回归，
> 在拿板子之前暴露契约漏洞（M1 已暴露并修正：`vb_osal` 对象缺少显式句柄，见 `vb_osal.h` v0.2；
> M2 已暴露并修正：`vb_wifi` 缺扫描结果读取与 SoftAP 入口，见 `vb_wifi.h` v0.3 与 `sdk/common/docs/wifi_port_mapping.md`）。

## 目录

| 路径 | 内容 |
|---|---|
| `config/host_defaults.h` | 16 kHz / 10 ms（160 点）/ AEC 64 taps / 房间 32 taps |
| `port/host_buddy.h` | mock 上下文 `vb_host_ctx_t`（osal/audio/aec/wifi）与内部接口 |
| `port/platform_mock.c` | 聚合 `vb_platform_ops_t`（osal/audio/aec/wifi 已接入；net/pm/ota/cloud 为 NULL） |
| `port/osal_mock.c` | 虚拟时钟 + 周期定时器（句柄式）；任务/mutex/sem/queue 返回 `VB_ERR_NOT_SUPPORTED` |
| `port/audio_mock.c` | 16 kHz/10 ms 单声道 int16；`play_ref` 锁存「送 DAC 的最终 PCM」；`vb_host_audio_emit` 模拟 DMA 回调；WAV 写出 |
| `port/aec_mock.c` | 房间回声模型（`vb_host_room_*`）+ demo 级 NLMS AEC + ERLE 统计 |
| `port/wifi_mock.c` | v0.3.0 `vb_wifi_ops` mock：记录调用/参数、注入返回码；平台事件由测试显式 `vb_host_wifi_emit_*` 注入（不模拟重连/超时策略） |
| `tests/test_m1.c` | 300 帧（3 s）端到端：逐帧断言、零积压、ERLE、负例、WAV 产物 |
| `tests/test_wifi_sm.c` | `vb_wifi_sm` 回归：扫描/截断读取/错误与超时、连接/幂等/换目标、掉线退避与封顶、连接超时、同步失败、手动断开、SoftAP、抖动范围 |

## 运行

```bash
make -C products/host-buddy test
```

成功输出：

```text
AEC mock: ERLE = 91.53 dB (warmup 100 frames, measured 200 frames, mic frames 300)
PASS: host-buddy M1 (300 frames, 48000 samples, drops 0, wav out/mic in build/)
wifi_sm jitter delays(ms): 1100 1100 1000 1000 1100 1000
PASS: vb_wifi_sm (events 19, connect_calls 14, retries 8, timeouts 4, ignored 6)
```

M1 会在 `build/` 生成 `m1_mic.wav`（仅回声的麦克风信号）与 `m1_out.wav`（AEC 输出）。

本机（Windows Git Bash）环境备注：PATH 需前置 MSYS2 工具链，`export PATH="/c/msys64/usr/bin:/c/msys64/mingw64/bin:$PATH"`，否则 `make` 会落到旧版 GNU Make 3.81 并静默失败。

## 已断言的契约点

**M1（音频/AEC）**

- 注册后能力位 = `OSAL | WIFI | AUDIO | AEC`（M2 起），重复注册被拒，`vb_platform_ctx()` 返回平台上下文。
- `vb_aec.process` 拒绝长度不一致、空指针、非 16 kHz/160 点，`out` 元数据与 `mic` 同帧（0 帧算法时延）。
- `VB_AEC_PARAM_REF_DELAY` 非 0 在数字旁路 mock 中返回 `VB_ERR_NOT_SUPPORTED`；`EC_DEPTH` 越界拒绝。
- 音频未 `start` / 已 `stop` 时 `emit` 返回状态错误；`play_ref` 传入的样本与 AEC 实际用到的参考逐点相等。
- 每 10 ms tick 后 `frames_in == frames_out == ticks`，环形缓冲归零、无丢弃。
- NLMS 在噪声参考 + 4 抽头房间回声下，收敛后 ERLE > 15 dB（mock 数值，不代表产品指标）。

**M2（WiFi 状态机，`vb_wifi_sm`）**

- 初始化参数校验（空指针、jitter>50、min>max）与默认值（15 s / 10 s / 1 s / 60 s）。
- 扫描：SCANNING 中拒绝重复 scan/connect 与读结果；`SCAN_DONE` 带 `scan_count`；结果按 `cap` 截断、支持仅查总数（`out=NULL,cap=0`）；孤立/迟到事件被忽略并计数；`ops->scan` 同步错误回 IDLE；2000 ms 超时上报 `SCAN_DONE(reason=TIMEOUT)`。
- 连接：`VB_EVENT_WIFI_CONNECTED` 只接受 CONNECTING/BACKOFF；重复 CONNECTED 忽略；在线同凭据幂等；换目标先 `disconnect` 再 `connect`；`pass=NULL` 归一为空串；参数长度越界拒绝。
- 退避：在线掉线 → BACKOFF → 1000 ms 重连；成功后基数回落 min；连接超时（3000 ms）先发 `DISCONNECTED(TIMEOUT)` 再尽力 `disconnect` 取消驱动尝试；连续超时 2000→4000→8000→8000 封顶；`connect` 同步失败返回错误码并上报 `DISCONNECTED(OTHER)`，auto_reconnect 时进入退避。
- 手动断开：在线时补发 `DISCONNECTED(USER_DISCONNECT)` 且不再自动重连；连接中取消不发事件；空闲幂等不打扰驱动；平台迟到事件忽略。
- SoftAP：AP 状态下拒绝 scan/connect/disconnect，`disconnect` 返回 `VB_ERR_STATE`；`stop_ap` 成功才回 IDLE；`start_ap` 失败回 IDLE。
- 抖动：固定基数 1000 ms、20% 抖动下 6 次退避均在 [900,1100] ms 且不全相同。

## 未覆盖（留给后续）

- `vb_ota_sm` / `vb_pm_sm` 与对应 mock、`vb_pool` 静态帧池；`net` / `cloud` mock 与 `vb_session` 闭环；
- 任务/互斥/信号量/队列、真实并发与 ISR 语义；
- 真实芯片验证（ERLE、RF、打卡时延、OTA 掉电回滚、实测功耗）一律「待样机验证」。
