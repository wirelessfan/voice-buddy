# VPS 语音 ASR 功能需求与交接约定

版本 0.1，面向负责 VPS 语音 ASR 部署的同事。

## 1. 背景和目标

XR872 设备不再运行开放词汇 ASR。设备只负责固定唤醒词、能量 VAD、端点检测、
IMA ADPCM 编码和公网 HTTP 上传。VPS 负责音频解码、远端 ASR、短回答模型和
统一错误处理。

目标链路如下

```text
XR872
  → wake-word / VAD / endpoint
  → IMA ADPCM audio
  → POST /voice-buddy/v1/audio
  → VPS gateway
  → ASR adapter
  → model adapter
  → voice_result(transcript, answer)
  → XR872 串口打印或 TTS
```

公网入口使用 VPS Caddy 的 `/voice-buddy/*` 路径，gateway 只监听
`127.0.0.1:18082`。P0 不依赖 WireGuard、NAT 穿透或设备私网地址。

## 2. 实现边界

### VPS 同事负责

- 在 `voice-buddy-gateway` 增加 `POST /v1/audio`。
- 接收并校验音频请求头和二进制 body。
- 支持 8 kHz 和 16 kHz 单声道 IMA ADPCM。
- 解码 ADPCM，必要时重采样到 ASR 服务要求的采样率。
- 对接远端 ASR 服务，封装为内部 adapter，禁止把供应商字段泄漏到设备协议。
- 将 ASR transcript 交给现有模型 adapter，生成不超过两句话的简短回答。
- 返回统一 `voice_result`，处理超时、配额和上游错误。
- 补充 systemd、Caddy、日志、限流、健康检查和部署说明。

### 设备侧另行负责

- 唤醒词模型或固定唤醒词模块。
- 能量 VAD、hangover 和端点检测。
- 8 kHz / 16 kHz 采样配置。
- IMA ADPCM 编码、环形缓冲和 HTTP client。
- `CAPTURE_AUDIO → UPLOAD_AUDIO → WAIT_RESULT → SPEAK` 状态机。

本需求不要求 VPS 同事修改 XR872 固件，也不要求在 VPS 部署设备端唤醒词模型。

## 3. 产品音频档位

| profile | sample_rate | 编码 | 8 秒 payload 目标 | 适用场景 |
|---|---:|---|---:|---|
| `low_cost` | `8000` | IMA ADPCM 4 bit，mono | 约 32 KiB | 语音命令、成本敏感产品 |
| `standard` | `16000` | IMA ADPCM 4 bit，mono | 约 64 KiB | 儿童语音、识别质量优先 |

网关必须同时接受两档。两档共用接口、鉴权、序列号和返回结构。
`low_cost` 只代表采集和上传采样率为 8 kHz。若 ASR 供应商只接受 16 kHz，
VPS 可以统一重采样，但重采样不能恢复 8 kHz 采集时已经丢失的高频信息。

P0 限制单段语音最长 8 秒。建议按 profile 设置硬上限

- `low_cost` `Content-Length <= 49152`
- `standard` `Content-Length <= 81920`

服务端应同时检查 `X-VB-Duration-Ms <= 8000`，不能只相信客户端给出的长度。

## 4. 公网接口

完整路径为

```text
POST /voice-buddy/v1/audio
```

请求体是裸 IMA ADPCM 二进制，不要把音频 base64 放进 JSON。

```http
POST /voice-buddy/v1/audio HTTP/1.1
Host: <public-host>
Authorization: Bearer <device-token>
Content-Type: audio/x-ima-adpcm
Content-Length: <payload-bytes>
X-VB-Version: 1
X-VB-Device-Id: xr872-0001
X-VB-Session-Id: session-001
X-VB-Seq: 7
X-VB-Codec: ima_adpcm
X-VB-Profile: standard
X-VB-Sample-Rate: 16000
X-VB-Channels: 1
X-VB-Duration-Ms: 4200
X-VB-Sample-Count: 67200

<binary ADPCM payload>
```

新设备应发送 `X-VB-Sample-Count`；存在时 payload 长度为 `ceil(sample_count / 2)`，时长
必须精确等于 `ceil(sample_count * 1000 / sample_rate)`。旧版已部署 P0 固件缺少此头时
保留原有校验；新旧请求均为高半字节优先。详细 nibble/状态/padding 约定见
`voice-buddy-p0-audio-protocol.md` §2.1。

- `Authorization`。未配置设备 token 时，生产服务不能默认为匿名访问。
- `X-VB-Version == 1`。
- `X-VB-Codec == ima_adpcm`。
- `X-VB-Profile` 与 `X-VB-Sample-Rate` 的对应关系。
- `X-VB-Channels == 1`。
- `X-VB-Device-Id`、`X-VB-Session-Id` 长度和字符范围。
- `X-VB-Seq` 是非负整数，并在返回时原样带回。
- `Content-Length`、声明时长和实际 ADPCM 数据长度。
- HTTP body 读取完成前不能调用 ASR，超时要主动中止。

建议使用有界读取，拒绝 `Transfer-Encoding: chunked` 作为 P0 设备上传方式，
避免无法提前限制内存。P1 流式上传再单独设计帧级限长和背压。

## 5. ASR adapter 内部约定

公网 handler 不要直接依赖具体 ASR 厂商 SDK。建议抽象为以下内部调用

```text
transcribe(audio_pcm16, sample_rate, channels, request_context)
  → transcript, provider_request_id, duration_ms
```

约定如下

- adapter 接收服务端解码后的 PCM16 或供应商明确要求的格式。
- adapter 自己负责供应商鉴权、超时和重试，公网 handler 不重试无界次数。
- 供应商原始 JSON 只留在 VPS 日志调试范围，不返回设备。
- 没有有效 transcript 时返回 `asr_unavailable` 或 `asr_empty`，不要调用模型。
- transcript 进入模型前要做长度限制和 UTF-8 清理。
- API key 只放在 `/etc/voice-buddy/gateway.env`，不能写入仓库、设备响应或普通日志。

## 6. 统一响应

ASR 和模型都成功时返回 HTTP 200

```json
{
  "version": 1,
  "type": "voice_result",
  "session_id": "session-001",
  "seq": 7,
  "transcript": "今天的天气怎么样",
  "answer": "我可以帮你查询天气。"
}
```

`answer` 必须是短文本，P0 目标是不超过两句话。`transcript` 用于设备调试和
可选日志，不要求设备再次上传 transcript。

错误响应统一为 JSON

```json
{"error":"bad_audio_request","detail":"unsupported sample rate"}
```

| HTTP | error | 说明 | 设备动作 |
|---:|---|---|---|
| 400 | `bad_audio_request` | header、格式或长度声明错误 | 丢弃片段，回到 LISTEN |
| 401 | `unauthorized` | token 无效或缺失 | 停止重试，等待配置更新 |
| 408 | `audio_timeout` | body 或 ASR 超时 | 最多重试一次 |
| 413 | `audio_too_large` | 超过 profile 上限 | 缩短片段或降档 |
| 429 | `quota_exceeded` | 设备或服务配额耗尽 | 延迟提示，回到 LISTEN |
| 502 | `asr_unavailable` | ASR 服务不可用 | 退避后最多重试一次 |
| 502 | `model_unavailable` | 模型服务不可用 | 退避后最多重试一次 |

## 7. 日志、隐私和运维

- 默认不落盘原始音频。
- 普通日志只记录 `device_id`、`session_id`、`seq`、profile、时长、耗时、状态码和错误码。
- 不记录 `Authorization`、音频 body、完整供应商请求和 API key。
- transcript 是否记录需要产品隐私策略明确授权。默认只在请求内存中使用。
- 增加指标：请求数、ASR 成功率、ASR 延迟、模型延迟、HTTP 4xx/5xx、按 profile
  的音频秒数和失败数。
- `/healthz` 只表示 gateway 进程可用。ASR 供应商状态应作为独立指标，不能让
  第三方短时故障导致 systemd 反复重启。
- 请求超时、进程重启和供应商错误必须可从 journald 追踪到 `session_id`。

## 8. 部署约定

当前 gateway 服务

```text
127.0.0.1:18082
```

Caddy 路由

```text
/voice-buddy/* → 127.0.0.1:18082
```

生产设备必须使用 HTTPS 和证书校验。当前公网 HTTP 仅用于协议冒烟，不是量产
安全基线。Caddy 配置应保留 `/v1/chat`，因为它仍用于 QEMU 文本回归和故障降级。

## 9. 验收清单

VPS 同事完成后至少提供以下证据

1. echo ASR 或固定 transcript 的本地测试，不调用付费模型。
2. `low_cost` 8 kHz ADPCM 请求返回 `voice_result`。
3. `standard` 16 kHz ADPCM 请求返回 `voice_result`。
4. 错误的采样率、profile、编码、长度和 token 分别返回预期错误码。
5. ASR 超时、ASR 5xx、模型超时和模型 5xx 的错误映射稳定。
6. 连续 30 次请求的 `session_id` 和 `seq` 保持正确。
7. 检查日志，确认没有音频 body、Authorization 或 API key。
8. systemd 重启后服务恢复，Caddy 公网路径仍返回健康检查。
9. 提供一次真实 ASR 的识别率、P50/P95 延迟和每分钟成本记录。

证据状态（2026-12-27，`products/linux-buddy/vps-gateway`，分支 `sw/vps-gateway-v1-audio`）：

| # | 状态 | 证据 |
|---|---|---|
| 1 | 已提供 | `python -m unittest discover -s products/linux-buddy/vps-gateway/tests -v`：37 个用例全绿，`VB_ASR_MODE=stub`，不联网、不用 Key |
| 2、3 | 已提供 | 单元测试 `test_audio_standard_profile` / `test_audio_low_cost_profile`；真实上游 `probes/gateway_e2e.py` 两档均返回 `voice_result` |
| 4 | 已提供 | `test_audio_header_validation`、`test_audio_requires_token`、`test_audio_too_large`、`test_audio_rejects_chunked_and_missing_length` |
| 5 | 已提供 | `test_audio_asr_failures`（408 / 502）、`test_audio_model_unavailable`（502）、`test_audio_body_timeout`（408） |
| 6 | 已提供 | `test_sequential_requests_keep_session_and_seq`（30 次） |
| 7 | 已提供 | `test_logs_have_no_token_or_audio` |
| 8 | 已提供 | 2026-12-27 网关 0.2 部署到 VPS（`products/linux-buddy/vps-gateway/deploy/bootstrap.sh`）；每次部署都会重启服务并经公网 Caddy 路径跑 `deploy/selfcheck.py`，记录在 `journalctl -u voice-buddy-deploy` |
| 9 | 部分 | 开发机单次实测：16 kHz 2.0 s、8 kHz 1.9 s（ASR 0.4–1.0 s，模型 0.9–1.6 s）；P50/P95、识别率与成本需上线后统计 |

## 10. 不在本次交接范围

- 不要求本次完成 XR872 端的 ADPCM 编码器。
- 不要求本次引入 WebSocket、chunked upload 或 Opus。
- 不要求本次保存长期语音或长期 transcript。
- 不要求本次改变产品目标或硬件设计。

实现完成后，先提交 VPS 端代码和测试证据，再由设备侧接入同一份协议文档。
