# voice-buddy P0 音频协议设计

## 1. 目标

设备只运行固定唤醒词、能量 VAD、端点检测和 IMA ADPCM 编码。开放词汇 ASR 在
VPS 完成。P0 采用一次性短语音上传，P1 再改成流式二进制帧。

## 2. 音频格式

| 字段 | P0 值 |
|---|---|
| codec | `ima_adpcm` |
| profile | `low_cost` 或 `standard` |
| sample_rate | `8000` 或 `16000` |
| channels | `1` |
| sample_width | 4 bit 编码样本，高半字节在前（见 2.1） |
| max_duration | 8 秒 |
| max_payload | 48 KiB（8 kHz）或 80 KiB（16 kHz） |
| transport | `POST /voice-buddy/v1/audio` |
| content_type | `audio/x-ima-adpcm` |

每个请求只包含一段已经完成端点检测的语音。设备不上传唤醒词之前的音频，也不
上传尾部静音。P0 允许在设备 RAM 环形缓冲中保存一段短语音，再一次性上传。
`low_cost` 代表 8 kHz，`standard` 代表 16 kHz。网关按 `sample_rate` 解码，
ASR 供应商需要更高采样率时在 VPS 统一重采样。

重采样只解决接口格式兼容，不会恢复 8 kHz 采集时已经丢失的高频信息。产品选择
`low_cost` 前，应使用儿童语音样本分别评估 8 kHz 和 16 kHz 的识别率。

### 2.1 ADPCM 码流格式（G6，2026-12-27 定稿）

`X-VB-Codec: ima_adpcm` 的请求体是**无 WAV 头、无块头、无填充**的连续 IMA ADPCM 码流。

| 项 | 规定 |
|---|---|
| 算法 | 经典 Intel/IMA ADPCM：先用当前 step index 取 step 计算 `diff`，再按 3 位幅值更新 step index（`index_table = {-1,-1,-1,-1,2,4,6,8}`，89 项 step 表） |
| 初始状态 | 每个请求从 `predictor = 0`、`step index = 0` 开始；一个请求就是一段独立语音，不跨请求延续状态 |
| 半字节顺序 | **高半字节在前**：每个字节的 bit 7..4 是第 1 个样本，bit 3..0 是第 2 个样本 |
| 长度 | `Content-Length = sample_rate × duration_ms ÷ 2000`（16 kHz 每秒 8000 字节，8 kHz 每秒 4000 字节）；样本数为奇数时末字节低半字节补 0 |
| 参考实现 | 与 Python 标准库 `audioop.lin2adpcm(pcm16, 2, None)` / `audioop.adpcm2lin(data, 2, None)` 逐字节一致（Python ≤ 3.12 自带） |

这样定义是为了给设备端编码器一个现成的对照物：主机回归里用 Python 标准库把同一段
PCM16 编码，与 C 编码器的输出逐字节比较即可，不需要另写参考模型。

参考向量（按 Intel 参考算法手工推算，已与 `audioop` 核对）：

| 码流（十六进制） | 解码得到的 PCM16 |
|---|---|
| `55` | `8, 22` |
| `15` | `1, 9` |
| `DD` | `-8, -22` |
| `55 55 55` | `8, 22, 44, 74, 120, 188` |
| `7F 77` | `11, -19, 44, 180` |

网关解码器与这组向量的测试在 `products/linux-buddy/vps-gateway/`（`voice_gateway.py`
的 `ima_adpcm_decode()`、`tests/test_gateway.py`）。半字节顺序写反时解码结果全是噪声
（实测平均样本误差 16324，满幅 32767），所以设备编码器接入时必须先过这组向量。

#### 精确样本数扩展（向后兼容）

新设备上传 `X-VB-Sample-Count`，固定初始 predictor/index 均为 0，跨 PCM 帧保持
状态、下一段重置。body 仍为上述**高半字节优先**码流，长度严格等于
`ceil(sample_count / 2)`，时长严格等于 `ceil(sample_count * 1000 / sample_rate)`。
样本数为 1..sample_rate*8；奇数样本的末字节低半字节补 0，不作为有效 PCM 输出。
旧版已部署固件没有此头时，保留下面原有的长度/时长校验，不能擅自按相反 nibble
顺序解码。共享 C/Python 的奇数向量为 `07 f7 f0` → `0, 11, -19, 44, -92`（5 样本）。

## 3. HTTP 请求

请求体是 IMA ADPCM 数据。元数据使用 HTTP header，避免把二进制音频包进 JSON。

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

<binary ADPCM payload>
```

网关必须校验以下项目

- `Authorization` 与设备身份
- `X-VB-Version`、编码、采样率和声道数
- `Content-Length` 和最大时长：`X-VB-Duration-Ms` 不超过 8000，超出返回 413 `audio_too_large`；
  `Content-Length` 与 `sample_rate × duration_ms ÷ 2000` 相符（容差 `max(256, 期望长度 ÷ 4)` 字节）
- `session_id` 长度与 `seq` 是否为非负整数：`X-VB-Device-Id`、`X-VB-Session-Id` 为 1–64 个 `[A-Za-z0-9._:-]`
- 请求结束后 ADPCM 数据是否完整

若存在 `X-VB-Sample-Count`，按 §2.1 扩展严格校验样本数、body 长度和时长，并在
解码后裁掉奇数样本 padding；未携带时保持已部署 P0 请求的兼容行为。

## 4. HTTP 响应

ASR 和模型都成功时返回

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

错误使用稳定的错误码，设备据此回到 LISTEN 或执行一次有限重试

| HTTP | error | 设备动作 |
|---:|---|---|
| 400 | `bad_audio_request` | 丢弃片段，回到 LISTEN |
| 401 | `unauthorized` | 停止重试，等待配置更新 |
| 408 | `audio_timeout` | 一次重试 |
| 413 | `audio_too_large` | 缩短片段或降低采样率 |
| 502 | `asr_unavailable` / `model_unavailable` | 指数退避后重试一次 |
| 429 | `quota_exceeded` | 延迟提示或回到 LISTEN |

`transcript` 与 `answer` 均限制为 384 UTF-8 字节；安全截断不能切开多字节字符。
设备完整 JSON 响应缓冲为 5000 字节，须计入字段、标识符和 JSON 转义开销。

## 5. 设备状态机

```text
SLEEP
  → WAKE_WORD
  → CAPTURE_AUDIO
  → ENDPOINT_DETECTED
  → UPLOAD_AUDIO
  → WAIT_RESULT
  → SPEAK
  → LISTEN
```

连接失败、超时、鉴权失败和上游错误都必须有上限，不能让设备长期阻塞在
`UPLOAD_AUDIO`。音频上传完成后，网络任务通过回调把 `voice_result` 交给会话层，
音频采集任务不直接调用模型接口。

## 6. 版本演进

P0 使用完整请求，便于复用现有 lwIP HTTP 客户端，也便于 QEMU 先验证协议。
P1 可以把相同的 header 和二进制帧放进 WebSocket。二进制帧增加 `frame_seq`、
`timestamp_ms`、`payload_len` 和 `crc16`，业务响应仍沿用 `voice_result`。

## 7. 安全和隐私

公网正式环境必须使用 HTTPS 和证书校验。模型 API Key 只在 VPS，设备只持有
设备 token。网关默认不落盘原始音频，日志只记录设备 ID、会话 ID、序号、耗时和
错误码。是否保存 transcript 或音频，必须由产品隐私策略明确授权。
