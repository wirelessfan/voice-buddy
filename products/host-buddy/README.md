# host-buddy — host/CI 参考平台（M1 音频/AEC + M2 WiFi/OTA）

> 不是产品固件，也不对应任何芯片：把 `sdk/common` 的 ops 用 mock 实现，在 PC 上跑回归，
> 在拿板子之前暴露契约漏洞（M1 已暴露并修正：`vb_osal` 对象缺少显式句柄，见 `vb_osal.h` v0.2；
> M2 已暴露并修正：`vb_wifi` 缺扫描结果读取与 SoftAP 入口，见 `vb_wifi.h` v0.3；`vb_ota` 混用引导持久态与 SM 过程态且缺 `abort`，见 `vb_ota.h` v0.4.0 与 `sdk/common/docs/ota_port_mapping.md`）。

## 目录

| 路径 | 内容 |
|---|---|
| `config/host_defaults.h` | 16 kHz / 10 ms（160 点）/ AEC 64 taps / 房间 32 taps |
| `port/host_buddy.h` | mock 上下文 `vb_host_ctx_t`（osal/audio/aec/wifi/ota）与内部接口 |
| `port/platform_mock.c` | 聚合 `vb_platform_ops_t`（osal/audio/aec/wifi/ota 已接入；net/pm/cloud 为 NULL） |
| `port/osal_mock.c` | 虚拟时钟 + 周期定时器（句柄式）；任务/mutex/sem/queue 返回 `VB_ERR_NOT_SUPPORTED` |
| `port/audio_mock.c` | 16 kHz/10 ms 单声道 int16；`play_ref` 锁存「送 DAC 的最终 PCM」；`vb_host_audio_emit` 模拟 DMA 回调；WAV 写出 |
| `port/aec_mock.c` | 房间回声模型（`vb_host_room_*`）+ demo 级 NLMS AEC + ERLE 统计 |
| `port/wifi_mock.c` | v0.3.0 `vb_wifi_ops` mock：记录调用/参数、注入返回码；平台事件由测试显式 `vb_host_wifi_emit_*` 注入（不模拟重连/超时策略） |
| `port/ota_mock.c` | v0.4.0 `vb_ota_ops` mock：模拟两种平台语义（XR 永久切换无回滚 / BK A/B 待确认可回滚）、非易失引导元数据、注入写失败字节位与 `get_info` 失败；`vb_host_ota_simulate_reboot` 模拟掉电重启（不模拟确认超时/自动 abort 策略） |
| `tests/test_m1.c` | 300 帧（3 s）端到端：逐帧断言、零积压、ERLE、负例、WAV 产物 |
| `tests/test_wifi_sm.c` | `vb_wifi_sm` 回归：扫描/截断读取/错误与超时、连接/幂等/换目标、掉线退避与封顶、连接超时、同步失败、手动断开、SoftAP、抖动范围 |
| `tests/test_ota_sm.c` | `vb_ota_sm` 回归：初始化校验/恢复、XR 永久切换、BK A/B 确认、确认超时自动回滚与回滚失败、无回滚能力、begin/write/verify 失败自动 abort、37% 写入失败掉电重试、`get_info` 失败降级、手动 abort/rollback、空指针边界 |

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
PASS: vb_ota_sm (xr/bk ab modes, abort stats 1, verify_fail 0)
```

M1 会在 `build/` 生成 `m1_mic.wav`（仅回声的麦克风信号）与 `m1_out.wav`（AEC 输出）。

本机（Windows Git Bash）环境备注：PATH 需前置 MSYS2 工具链，`export PATH="/c/msys64/usr/bin:/c/msys64/mingw64/bin:$PATH"`，否则 `make` 会落到旧版 GNU Make 3.81 并静默失败。

## 已断言的契约点

**M1（音频/AEC）**

- 注册后能力位 = `OSAL | WIFI | OTA | AUDIO | AEC`（M2 起），重复注册被拒，`vb_platform_ctx()` 返回平台上下文。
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

**M2（OTA 状态机，`vb_ota_sm`）**

- 初始化：校验必需 ops（begin/write/verify_and_switch/confirm/abort/get_info）与 osal 定时器函数，`rollback=NULL` 合法但 `rollback_supported=false`；`confirm_timeout_ms=0` 归一 60000 ms；`get_info` 失败原样返回并清零（`timer_id=-1`）；`get_info().state==PENDING_CONFIRM` 时恢复 `PENDING_CONFIRM` 并启动 100 ms 周期计时（截止时间比较）。
- XR872 型（`ota_mock` MODE_XR）：`verify_and_switch` 成功直接永久切换、`confirm_required=false`；`get_info` 恒 `IDLE`、`rollback_supported=false`；`confirm()` 在 ARMED 返回 `VB_ERR_STATE`（无待确认态）、`rollback()` 返回 `VB_ERR_NOT_SUPPORTED` 且不调 ops；重启后 init 恢复到新镜像 `IDLE` 且不启动计时。
- BK7258 A/B 型（MODE_AB）：`finish` 成功进入 ARMED 且 `get_info` 读到 `PENDING_CONFIRM` → `DONE(confirm_required=1)`；模拟重启后 init 恢复 `PENDING_CONFIRM` 并启动计时；`confirm` 失败保持待确认与计时，成功清 pending、停表、回 IDLE 且不重复发事件。
- 确认超时：默认/配置超时前不动作，到期自动 `rollback()`，成功后回 IDLE 并上报 `FAILED(VB_ERR_TIMEOUT)`；回滚失败保持 `PENDING_CONFIRM`、上报 `FAILED(rc)`、计时解除不重试，之后可手动回滚；AB 平台但 `ops->rollback==NULL` 时上报 `FAILED(NOT_SUPPORTED)` 且不调 ops。
- 失败路径：`begin` 同步失败回 IDLE 可重试；写到 37% 注入失败时自动 `abort`、回 IDLE、上报 `FAILED(IO)`，累计成功字节统计不含失败块，引导目标保持旧槽；掉电重启后重新 begin/write/finish 全量重试成功；`verify_and_switch` 失败自动 `abort`、不改引导目标，重试成功；`abort` 自身失败仍返回原错误码并回 IDLE、不计成功 abort；finish 后 `get_info` 失败降级为 `confirm_required=false` 仍进入 ARMED 且可回滚。
- 边界：`begin(0)`、`write(NULL/0/越界)` 返回 `INVALID_ARG` 且不调 ops；未收满 `finish`、重复 `finish`、ARMED 中 `begin` 均返回 `STATE`；下载中只允许 `write/abort`（`confirm/rollback` 返回 `STATE`）；手动 `abort` 仅 DOWNLOADING 允许且不发事件；空指针入口返回 `INVALID_ARG`；ops 绝不触发重启（mock `reboots` 仅来自测试显式调用）。

## 未覆盖（留给后续）

- `vb_pm_sm` 与 `pm_mock`、`vb_pool` 静态帧池；`net` / `cloud` mock 与 `vb_session` 闭环；
- 真实并发与中断环境：任务/互斥/信号量/队列当前返回 `VB_ERR_NOT_SUPPORTED`；
- 平台专有 OTA 细节在 `ota_mock` 中未建模：BK 位置无关 A/B 硬件寄存器位、`CONFIG_OTA_HASH_FUNCTION` RBL 校验、`CONFIG_TFM_FWU`/`psa_fwu_*`、XR872 压缩升级模式；
- 真实芯片验证（ERLE、RF、打卡时延、OTA 掉电回滚、实测功耗）一律「待样机验证」。
