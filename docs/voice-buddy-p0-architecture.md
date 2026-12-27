# voice-buddy P0 架构与成本设计

版本 0.3，目标是冻结第一条可回归的公网音频端云链路。

![P0 架构图](voice-buddy-p0-architecture.svg)

二级分解图

- [设备端分解图](voice-buddy-p0-device-detail.svg)
- [VPS 网关分解图](voice-buddy-p0-vps-detail.svg)
- [公网请求时序图](voice-buddy-p0-public-sequence.svg)
- [音频上传链路图](voice-buddy-p0-audio-pipeline.svg)
- [音频协议设计](voice-buddy-p0-audio-protocol.md)
- [VPS ASR 功能需求与交接约定](vps-audio-asr-requirements.md)
- [云端网关整体设计（P0 对齐 · P1–P3 演进）](voice-buddy-cloud-gateway-design.md)

## 1. P0 目标

```text
本地唤醒词 + VAD
  → IMA ADPCM 语音片段
  → VPS 公网 URL /voice-buddy/v1/audio
  → 远端 ASR
  → VPS 模型适配器
  → voice_result(session_id, seq, transcript, answer)
  → 本地打印答案
```

设备端不运行完整 ASR 模型。它只保留固定唤醒词、能量 VAD、端点检测和 IMA
ADPCM 编码。完整语音识别在 VPS 完成，识别文本再交给模型生成短回答。
`/v1/chat` 文本接口继续保留，作为 QEMU 回归、调试和音频服务不可用时的降级通道。

## 2. 当前完成度与 P0 缺口

| 项目 | 当前状态 | 下一步 |
|---|---|---|
| XR872 QEMU / WIFIC / lwIP | 便携 AXF 已通过完整 qtest，公网文本网关已通过 | 增加音频缓冲、ADPCM 编码和公网音频请求回归 |
| 公共 JSON 协议 | 已有有界 C 编解码 | 增加 `voice_result` 和音频会话元数据 |
| `vb_session` | 已有 IDLE→CONNECTING→LISTEN→UPLINK→THINK→SPEAK | 扩展 CAPTURE_AUDIO→UPLOAD_AUDIO，加入超时、重试和错误日志 |
| 本地语音处理 | 原计划使用完整 ASR | 改为唤醒词、能量 VAD、端点检测和 IMA ADPCM |
| VPS 公网入口 | Caddy 公网路径 `/voice-buddy/*` 反向代理到本机 gateway | 生产切换 HTTPS，配置域名与证书 |
| voice gateway | 已有 `/healthz` 和 `/v1/chat`，仅监听 VPS loopback | 增加 `/v1/audio`，接远端 ASR 后再调用模型 |
| 端侧鉴权 | 协议字段已有限长 | P0 使用 Bearer 设备 token，生产升级一机一密或证书 |
| TTS 和长期记忆 | 未接入 | P1/P2，不能阻塞音频文本闭环 |

## 3. 从 xiaozhi 借鉴的设计

本项目只借鉴架构做法，不复制其 C++ 或 ESP-IDF 代码。

- 采用事件驱动主循环，把唤醒、VAD、网络、回答和播放事件分开，避免音频回调
  直接阻塞网络。
- 建立连接时发送 hello，协商协议版本、音频格式、采样率和帧时长。
- 控制帧使用 JSON，音频使用独立二进制帧，帧中保留版本、类型、长度和时间戳。
- WebSocket 和 MQTT 只是 transport，业务会话不依赖具体传输。P0 先使用一次性
  HTTP 音频上传，P1 再升级为 WebSocket 或 HTTP chunked 流。
- 设备侧维护 listening、capturing、uploading、thinking 和 speaking 等明确状态，
  使用队列和回调跨任务传递事件。

## 4. 音频优先方案

### 4.1 设备侧保留的能力

- 固定唤醒词检测。建议使用定点 MFCC 加小型关键词模型，或现有 SDK 的低功耗
  wake-word 模块。它不承担开放词汇识别。
- 能量 VAD 和 hangover。检测开始、持续和结束，避免把静音上传到 VPS。
- IMA ADPCM 4 bit、8 kHz 或 16 kHz、单声道。编码器只需要少量状态，适合精简 C。
- 有界环形缓冲。第一版限制单次语音片段 8 秒，8 kHz 约 32 KiB，16 kHz 约
  64 KiB，避免在
  XR872 上保存完整长录音。

### 4.2 编码选择

| 产品档位 | 编码与采样率 | 8 秒音频大小 | 适用场景 |
|---|---:|---|---|
| 低成本档 | IMA ADPCM 4 bit，8 kHz 单声道 | 约 32 KiB | 语音命令、成本敏感产品 |
| 标准档 | IMA ADPCM 4 bit，16 kHz 单声道 | 约 64 KiB | 儿童语音、识别质量优先 |
| 调试基线 | PCM16，8 kHz 或 16 kHz | 约 128 或 256 KiB | 音质和 ASR 对比 |
| 后续增强 | Opus，16–24 kbps | 约 16–24 KiB | P1 再评估 |

8 kHz IMA ADPCM 的带宽约 32 kbps，16 kHz 约 64 kbps。8 kHz 更省流量和缓冲，
高频信息会减少。16 kHz 对儿童语音和中文识别更稳妥。两档使用相同协议，设备只
改变 profile 和 `sample_rate`。

如果远端 ASR 只接受 16 kHz，VPS 可以将 8 kHz 音频统一重采样到 16 kHz。重采样
只能解决接口格式兼容，不能恢复 8 kHz 采集时已经丢失的高频信息。产品定档前应
使用儿童语音样本分别评估两档识别率。

### 4.3 VPS 侧处理

新增 `POST /voice-buddy/v1/audio`。网关校验设备 token、会话、序号、编码格式
和最大长度后，把音频交给可替换的远端 ASR 适配器。ASR 文本只在 VPS 内部流转，
再调用模型生成短回答，返回 `voice_result`，同时携带 `transcript` 和 `answer`。
原始音频默认只在请求生命周期内存在，不写入长期日志。

### 4.4 传输方式分阶段

P0 采用唤醒后录完一小段再上传一次的 HTTP 请求。它能复用现有 lwIP HTTP 客户端，
验证成本最低。P1 再改为 WebSocket 二进制帧或 HTTP chunked 流，降低首字节延迟。
设备公共会话状态机不绑定具体 transport。

## 5. VPS 部署边界

P0 只保留两个边界。

1. Caddy 监听 VPS 公网入口，并暴露 `/voice-buddy/` 路径。
2. `voice-buddy-gateway` 监听 `127.0.0.1:18082`，处理 `/healthz`、`/v1/chat`
   和 `/v1/audio`。

设备直接访问 `http(s)://<vps-public-host>/voice-buddy/v1/audio`。设备侧不保存
私有网络配置，不依赖 NAT 穿透服务，也不使用私有 `10.0.x.x` 地址。公网 HTTPS、
域名、限流和证书属于部署加固项，接口路径保持不变。当前 VPS 公网回归使用 HTTP，
正式设备必须切换 HTTPS。

模型 API Key 只放在 `/etc/voice-buddy/gateway.env`，权限 600。设备 token 通过
`Authorization: Bearer` 传递，后续升级为一机一密。模型超时、上游 5xx 和配额错误
统一返回 502 或明确 JSON 错误，端侧回到 LISTEN 并打印错误码。

## 6. 成本设计

以下是 1 个原型设备、1 个 VPS、低并发的预算口径。价格是工程估算，云厂商套餐
与硬件采购需要在下单前复核。

| 成本项 | 一次性估算 | 月度估算 | 说明 |
|---|---:|---:|---|
| XR872 模块、Flash、晶振、电源与 PCB | ¥25–60 | — | 不含批量模具和认证 |
| 麦克风、扬声器、功放、连接器 | ¥15–45 | — | 音腔和 AEC 指标待样机验证 |
| DBG 调试板与治具 | ¥80–200 | — | PROD 量产版会裁剪 USB-UART 和排针 |
| VPS | — | ¥30–100 | Caddy 与 gateway 共用 |
| 远端 ASR | — | 按分钟或请求计费 | 通过 VAD、短句上限和缓存控制成本 |
| 百炼 Token Plan / 模型调用 | — | ¥20–200+ | 按实际对话次数、模型和套餐校准 |
| 域名、证书、备份与日志 | ¥0–100 | ¥0–50 | 公网 URL，生产切换 HTTPS |
| **单台原型合计** | **¥120–405** | **基础设施 ¥30–150，ASR 和模型按用量** | 不含人工、认证、量产损耗 |

本方案把设备端的 RAM、Flash、CPU 和功耗压力降到很低。云端成本不会自动消失，
主要变为远端 ASR 和模型的按量费用。低成本档使用 8 kHz，标准档使用 16 kHz。
控制策略是固定唤醒词、VAD、8 秒片段上限、
ADPCM、每日音频分钟数配额和模型 token 配额。

## 7. P0 验收命令

本机公共层回归。

```bash
make -C sdk/common test
```

VPS 网关文本回归。

```bash
curl http://123.56.217.104/voice-buddy/healthz
curl -X POST http://123.56.217.104/voice-buddy/v1/chat \
  -H 'Content-Type: application/json' \
  -d '{"version":1,"type":"chat","device_id":"host","session_id":"s1","seq":1,"text":"你好"}'
```

音频接口接入后补充以下验收。

```bash
curl -X POST http://123.56.217.104/voice-buddy/v1/audio \
  -H 'Authorization: Bearer <device-token>' \
  -H 'Content-Type: audio/x-ima-adpcm' \
  -H 'X-VB-Version: 1' \
  -H 'X-VB-Device-Id: host' \
  -H 'X-VB-Session-Id: s1' \
  -H 'X-VB-Seq: 1' \
  -H 'X-VB-Sample-Rate: 16000' \
  --data-binary @utterance.adpcm
```

## 8. 已完成的链路回归

便携 QEMU 包的虚拟网卡、HTTP 和文本网关回归已经通过。公网文本 gateway 通过了
30 次顺序请求，`session_id` 保持一致，`seq` 递增，`answer` 非空。上游不可达时
返回 `HTTP 502 gateway_upstream_unreachable`。

这些结果证明了公网文本路径和设备网络基础，但不能代替远端 ASR 音频接口验收。

## 9. 风险与待样机验证

- QEMU 只能验证寄存器、lwIP、HTTP 和协议逻辑，不能替代 XR872 真板的 RF、音频、
  AEC、功耗和真实麦克风质量验证。
- 远端 ASR 音频接口和 IMA ADPCM 编码尚未接入现有固件，本版本冻结协议方向，不能
  把文本链路回归结果当成音频链路通过。
- 原始语音离开设备，必须取得用户授权，明确保留期限，并在网关日志中禁止记录音频内容。
- 当前公网验证使用 HTTP。正式设备需要域名、HTTPS、证书校验、设备级凭据和断网重连。
- 远端 ASR 供应商、价格、可用区域和最大音频长度需要在生产账户中复核。
