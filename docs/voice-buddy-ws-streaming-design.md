# Voice-Buddy WebSocket 双向流式语音通路与打断（Barge-in）架构设计

> 状态：Phase 1 + Phase 2 已合入（`vb_ws`/`vb_cloud_ws`/`vb_pipe_set_stream`/网关 `/v1/ws`），Phase 3 XR872 接入与 QEMU 联合镜像回归已验（见 `docs/xr872-rtos-hal-porting-validation.md`）
> 原则：**100% 保留现有 P0 HTTP 定长通路（`/v1/audio` + `/v1/chat`）作为默认基线**；新增 WebSocket 双向流式通路（`/v1/ws`），通过编译期宏与运行时命令无损切换，并在协议与状态机层从 Day 1 为全双工打断（Barge-in）预留完备机制。

---

## 1. 背景与目标

当前 P0 语音通路采用 `POST /v1/audio`（整句录完 → 一次性上传 IMA-ADPCM → 同步等待 ASR + LLM JSON 返回）：
- **优点**：实现极简、无长连接保活负担，适合早期板级联调与保底回退。
- **瓶颈**：
  1. 必须整句录完才能上传，首字延迟 = 说话时长 + VAD 尾静音 + 全量上传 + ASR + LLM；
  2. 本地需预留 64 KB 连续 ADPCM 缓冲且硬截断 8 秒；
  3. 无法接收流式下行 TTS 音频，也无法在播报期间实现低延迟打断（Barge-in）。

本设计引入 **WebSocket 双向流式通路（`/v1/ws`）**，目标：
1. **双模式共存与命令切换**：默认保持 `http` 模式不变；支持编译期 `VB_VOICE_TRANSPORT=http|ws` 与运行时命令 `vb mode http|ws|status`、`vb bargein` 动态切换与触发打断。
2. **上行流式分 Chunk**：`vb_pipe` 增加可选流式回调模式，每 200 ms（16 kHz IMA-ADPCM = 1600 B）吐出一个 chunk，本地编码缓冲降至 2–4 KB，取消 8 秒时长硬上限。
3. **统一二进制/文本帧协议**：Text 帧承载 JSON 控制信令，Binary 帧承载 8 字节小端头 + 音频负载（上行 `0x01` / 下行 TTS `0x02`）。
4. **打断（Barge-in）一代际隔离（Generation Fencing）**：单调递增 `uint16_t turn_id`；打断发生时立即本地停播（`play_flush`）+ `turn_id++` + 异步发送 `barge_in`，任何旧 `turn_id` 的在途包/事件被静默丢弃，零等待进入下一轮 `UPLINK`。
5. **严格遵守仓库宪法**：`sdk/common/` 纯 C99（`-std=c99 -Wall -Wextra -Werror`）、零堆分配、零平台 `#ifdef`，复用 `vb_http_transport_t` 回调表；`voice_gateway.py` 保持 Python 标准库零第三方依赖。

---

## 2. 模式切换与控制命令

| 维度 | 说明 |
|---|---|
| 编译期默认 | `VB_VOICE_TRANSPORT`：`VB_TRANSPORT_HTTP`（默认）或 `VB_TRANSPORT_WS` |
| 运行时命令 | `vb mode http` / `vb mode ws` / `vb mode status` |
| 调试/按键打断命令 | `vb bargein`（立即触发当前活跃轮次的打断流程） |
| 切换时机 | 仅在 `IDLE` 或主动 `cancel/bargein` 后生效；切换为 `http` 时优雅关闭 WS 长连接 |

公共层提供纯 C99 命令解析器 `vb_cloud_ws_parse_cmd()`，供串口 CLI、Linux-Buddy stdin、XR-Buddy 控制台及单元测试复用。

---

## 3. 上行分 Chunk 设计（`vb_pipe` 流式模式）

保留 `vb_pipe_init()` 原有整句批量行为 100% 不变；新增可选流式配置接口：

```c
#define VB_PIPE_CHUNK_FLAG_FIRST 0x01u
#define VB_PIPE_CHUNK_FLAG_LAST  0x02u

typedef int (*vb_pipe_chunk_cb)(void *ctx, const uint8_t *data, uint16_t len,
                                uint16_t samples, uint8_t flags);

int vb_pipe_set_stream(vb_pipe_t *pipe, vb_pipe_chunk_cb cb, void *ctx,
                       uint16_t chunk_frames); /* 默认 20 帧 = 200ms */
```

- 当 `stream_cb == NULL`：完全走原有 P0 批量模式（64 KB 缓冲、8 秒上限、`vb_pipe_result()` 取整包）。
- 当 `stream_cb != NULL`：
  - `onset` 预缓冲回放后，每累计 `chunk_frames`（如 20 帧 = 200 ms = 1600 B @ 16 kHz IMA-ADPCM）立即调用 `stream_cb` 并重置 `output_len = 0`；
  - 首个 chunk 携带 `VB_PIPE_CHUNK_FLAG_FIRST`；
  - VAD 检测到尾静音结束（或达到外部停止）时，`finish_pipe()` 冲刷剩余字节并携带 `VB_PIPE_CHUNK_FLAG_LAST`（即使剩余字节为 0 也会发末包以闭合流）；
  - 2 KB caller-owned 缓冲即可支撑任意时长语音（如 >10 s 连续说话），不再受 8 s 上限限制。

---

## 4. WebSocket 双向协议（`/v1/ws`）

### 4.1 握手与鉴权
- 路径：`GET /v1/ws HTTP/1.1`（若配置网关路径前缀则拼接为 `<prefix>/v1/ws`）。
- 鉴权：复用现有 `Authorization: Bearer <token>`（与 `/v1/audio` 保持一致的 `device_auth_problem()` 校验）。
- 握手验证：RFC 6455 `Sec-WebSocket-Key` / `Sec-WebSocket-Accept`（内置纯 C99 SHA-1 + Base64，零外部库依赖）。

### 4.2 Binary 帧头（8 字节小端序）

| 偏移 | 长度 | 字段 | 说明 |
|---|---|---|---|
| 0 | 1 B | `frame_type` | `0x01` = 上行音频（Device→GW），`0x02` = 下行 TTS 音频（GW→Device） |
| 1 | 1 B | `flags` | bit0 = `FIRST`，bit1 = `LAST`（结束标志） |
| 2 | 2 B | `turn_id` | 小端 `uint16_t`，单调递增轮次号，用于代际隔离 |
| 4 | 2 B | `seq` | 小端 `uint16_t`，本轮内从 0 递增的分片序号 |
| 6 | 2 B | `payload_len` | 小端 `uint16_t`，紧随其后的音频负载字节数 |

### 4.3 Text JSON 控制信令

- **Device → Gateway**：
  - `{"type":"hello","version":1,"device_id":"...","session_id":"...","codec":"ima_adpcm","sample_rate":16000,"profile":"standard"}`
  - `{"type":"utterance_start","turn_id":1,"codec":"ima_adpcm","sample_rate":16000}`
  - `{"type":"utterance_end","turn_id":1,"sample_count":32000,"duration_ms":2000}`
  - `{"type":"barge_in","turn_id":1,"reason":"vad|kws|button|cmd"}`
- **Gateway → Device**：
  - `{"type":"hello_ack","version":1,"session_id":"..."}`
  - `{"type":"asr_partial","turn_id":1,"text":"..."}`
  - `{"type":"asr_final","turn_id":1,"text":"..."}`
  - `{"type":"llm_delta","turn_id":1,"text":"..."}`
  - `{"type":"llm_final","turn_id":1,"text":"..."}`
  - `{"type":"tts_start","turn_id":1,"codec":"ima_adpcm","sample_rate":16000}`
  - `{"type":"tts_end","turn_id":1}`
  - `{"type":"turn_aborted","turn_id":1}`
  - `{"type":"error","turn_id":1,"error":"...","detail":"..."}`

---

## 5. 打断（Barge-in）三层架构

1. **L1 本地即时止血（< 10 ms，零网络等待）**：
   - 触发源（按键 / `vb bargein` / 未来 `VB_EVENT_AEC_BARGE_IN`）调用 `vb_cloud_ws_barge_in()`；
   - 立即调用 `play_flush()`（若平台音频驱动已注册）清空 DAC/播放队列；
   - `active_turn_id` 递增（跳过 0），旧 `turn_id` 立即失效；
   - 客户端在 `vb_cloud_ws_poll()` 中对所有 `turn_id != active_turn_id` 的下行 Binary TTS 帧和 Text 控制事件做 **Generation Fencing（静默丢弃）**，保证旧轮次残包不会污染新轮次播放或 UI。
2. **L2 网关异步取消**：
   - 异步发送 `{"type":"barge_in","turn_id":<old_turn_id>,"reason":"..."}`；
   - 网关收到后立即标记该 `turn_id` 取消，停止继续下发 TTS 分片并回复 `turn_aborted`，不阻塞新 `turn_id` 的 `utterance_start`。
3. **L3 前端触发对接（后续板级）**：
   - `vb_audio_ops_t` 增加可选 `play_flush` 回调；后续接入 AEC + KWS/VAD 时直接把 `VB_EVENT_AEC_BARGE_IN` 路由到 `vb_cloud_ws_barge_in()`。

---

## 6. 模块划分与分阶段交付

- **Phase 1（`sdk/common/` 基础协议与流式编码）**：
  - `vb_ws.h/.c` + `test_ws.c`：RFC 6455 握手、SHA-1/Base64、帧编解码（掩码、分片长度 7/16/64-bit）、8 字节二进制音频头编解码；
  - `vb_pipe.h/.c` + `test_pipe.c`：新增 `vb_pipe_set_stream()` 200 ms 流式回调模式，保留原批量模式全量回归。
- **Phase 2（`sdk/common/` WS 客户端 + `vps-gateway` `/v1/ws` 服务端）**：
  - `vb_cloud_ws.h/.c` + `test_cloud_ws.c`：基于 `vb_http_transport_t` 的流式客户端、单调 `turn_id` 代际隔离、L1 打断丢弃旧包、`vb mode`/`vb bargein` 命令解析；
  - `vb_audio.h`：新增可选 `play_flush` 钩子；
  - `voice_gateway.py` + `test_gateway.py`：同进程新增 `/v1/ws` 服务端路由（复用 `device_auth_problem` / `ima_adpcm_decode` / `transcribe` / `model_answer`），保留 `/v1/audio` 与 `/v1/chat` 零回归。
- **Phase 3（板级接入与实机压测，待 DeepSeek 本地合入后）**：
  - 在 `products/xr-buddy` 与 `products/linux-buddy` 接入 `vb mode` CLI 命令与 `play_flush`，执行真机延迟与打断实测。
