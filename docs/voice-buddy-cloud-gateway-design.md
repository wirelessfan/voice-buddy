# voice-buddy 云端网关设计（P0 对齐 · P1–P3 演进）

> 版本 v1.3（2026-12-27）。本文是云端网关的整体设计：**P0 部分与已冻结的契约一致，只引用、不重定义**；P1–P3 是在它之上的演进设计。
> v1.3 变更：P0 `/v1/audio`、百炼 ASR adapter、指标、G3/G5/G9 修复已在分支 `sw/vps-gateway-v1-audio` 实现，并用按量付费 Key 端到端实测 16 kHz / 8 kHz 两档（§1.1、附录 C）；G6（ADPCM 码流，高半字节在前）已回写 P0 协议 §2.1。
> v1.2 变更：用按量付费通用 Key 实测打通 LLM、双工 TTS、流式 ASR、整段 ASR（§2）；端点统一为通用域名 `dashscope.aliyuncs.com`；模型 ID 换成带免费额度的 3.1 型号；`qwen-turbo` 已下架（G9）。
> 合并补充：新增公共 C VAD/pipe/session 与 XR872 HW/QEMU 网络后端；C ADPCM 已对齐本协议高半字节优先。`X-VB-Sample-Count` 为向后兼容的严格计数扩展，结果文本各限制 384 UTF-8 字节。原有真实 ASR 和部署链路保留，公共 pipe/session 在 guest 的语音闭环仍待集成。
> P0 规范来源（与本文冲突时以它们为准）：
> - [`vps-audio-asr-requirements.md`](vps-audio-asr-requirements.md) — VPS 语音 ASR 需求与交接约定
> - [`voice-buddy-p0-audio-protocol.md`](voice-buddy-p0-audio-protocol.md) — P0 音频协议
> - [`voice-buddy-p0-architecture.md`](voice-buddy-p0-architecture.md) — P0 架构与成本
>
> 其它依据：`products/目标.txt`、`products/AGENTS.md` §3、`products/skills/voice-buddy-cloud/SKILL.md`、`sdk/common/include/*.h`（v0.5.0）、`sdk/prototype_plan.md`。
> 标注：`[实测]` 真实服务或 API 验证；`[文档]` 取自官方文档；`[待验证]` 未执行，见 §13。

---

## 0. 结论先行

| 决策 | 选择 | 理由 |
|---|---|---|
| P0（当前） | 按已冻结契约实现 `POST /voice-buddy/v1/audio`：一次性 HTTP 上传 IMA ADPCM 短语音（≤ 8 s）→ `voice_result{transcript, answer}` | 复用现有 lwIP HTTP 客户端和公网入口，最快跑通「说话 → 文字回答」 |
| P1 语音链路 | `wss://<host>/voice-buddy/v1/device` 流式：流式 ASR → Agent（LLM + 工具）→ 双工流式 TTS | 三段各自可替换（满足「可接入不同大模型」）；说完到听到回复进入 2 s 量级 |
| P3 升级路径 | `qwen-audio-3.0-realtime-plus` 语音到语音单模型 | 同一 Provider 接口下按配置切换；延迟更低，但 LLM 不能单独替换 |
| 上游 | 阿里云百炼 Qwen / Qwen-Audio；LLM 统一走 OpenAI 兼容 `chat/completions` | 豆包、DeepSeek 等同为 OpenAI 兼容，后续只加配置 |
| 实现 | P0 保持「标准库单文件 + systemd」（现状）；P1 新增一个 asyncio 流式服务，不动已上线的 P0 进程 | P0 已在公网回归，流式需要 async，分开演进风险最小 |
| 密钥 | 只在 VPS 的 `/etc/voice-buddy/gateway.env`（权限 600）；设备只持有设备 token | 沿用 P0 约定，端侧永不接触模型 Key |
| 上游端点 | 统一走通用域名：LLM `https://dashscope.aliyuncs.com/compatible-mode/v1`，语音 `wss://dashscope.aliyuncs.com/api-ws/v1/inference`；评估期用 `qwen3.8-flash` + `qwen-audio-3.1-*` | `[实测]` 全链路可用且都在免费额度内；工作空间域名对本账号 403 |

**必须先处理的风险**：开发机上 ZCode provider 里的百炼 Key 是 Token Plan / Coding Plan 套餐 Key（`sk-sp-`），官方条款禁止用于「自定义应用程序后端」，越界可被封禁（§2.3）。现有网关默认端点 `dashscope.aliyuncs.com` 配按量付费 Key 是正确做法，保持不变。

---

## 1. 现状与需求

### 1.1 已落地的实现（分支 `sw/vps-gateway-v1-audio`，本机 `[实测]`）

| 项 | 现状 | 依据 |
|---|---|---|
| 公网入口 | Caddy 公网站点内 `handle_path /voice-buddy/*` → `127.0.0.1:18082`（转发前去掉 `/voice-buddy` 前缀） | `caddy-voice-buddy.caddy` |
| 网关进程 | `products/linux-buddy/vps-gateway/voice_gateway.py`（`SERVER_VERSION` 0.3），标准库 `ThreadingHTTPServer`，只监听 loopback；`VB_MODEL_MODE=echo\|openai_compatible`，`VB_ASR_MODE=stub\|bailian`，`VB_TTS_MODE=stub\|bailian`（WeCom 回调仅支持明文模式，端侧 `vb_cloud_ws` 暂未对接 `channel="mail"`） | 源码 |
| `GET /healthz` | 200 `{"ok":true,"service":"voice-buddy-gateway"}`，只表示进程存活 | `[实测]` |
| `GET /metrics` | Prometheus 文本；只在带 `Authorization: Bearer $VB_ADMIN_TOKEN` 时返回，否则 404（公网代理转发所有 `/voice-buddy/*`，不能靠路径隐藏） | `[实测]` |
| `POST /v1/chat` | 200 `chat_result{version,type,session_id,seq,answer}`；无 token → 401 `unauthorized`；信封非法（含负数或非整数 `seq`）→ 400 `bad_request`；上游失败 → 502 `model_unavailable` | `[实测]` |
| `POST /v1/audio` | 校验头 → 有界读 body → IMA ADPCM 解码 → ASR → 模型 → 200 `voice_result{version,type,session_id,seq,transcript,answer}`；400 `bad_audio_request` / 401 / 408 `audio_timeout` / 413 `audio_too_large` / 429 `quota_exceeded` / 502 `asr_unavailable`、`model_unavailable` | `[实测]` 单元测试 37 项（stub）+ 真实 Key 端到端两档 |
| 部署 | `voice-buddy-gateway.service`（专用用户 `voicebuddy`、`ProtectSystem=strict`）、`deploy_vps.sh`、`gateway.env.example` | 文件 |
| QEMU 文本回归 | `qtest_net.c` → `10.0.2.2:18080` 的 `mock_ai.py`，断言 `200 OK` + `pong` | 源码 |

### 1.2 现状与缺口

| # | 缺口 | 说明 | 本文对应 | v1.3 状态 |
|---|---|---|---|---|
| G1 | `/v1/audio` 未实现 | 交接约定 §2 的全部职责 | §5.1 | 已实现（`[实测]`） |
| G2 | ASR adapter 未实现 | `VB_ASR_*` 在 `gateway.env.example` 中只是占位 | §5.2 | 已实现：`stub` 与 `bailian`（`qwen-audio-3.1-asr-flash-message`，网关自带最小 RFC 6455 客户端） |
| G3 | `seq` 未校验非负 | `/v1/chat` 传 `seq:-1` 返回 200；P0 协议要求非负整数 | P0 修复项 | 已修复：负数、布尔、字符串一律 400 |
| G4 | 无指标端点 | 交接约定 §7 要求的请求数、成功率、延迟、4xx/5xx 均未暴露 | §10 | 已实现 `/metrics`（管理 token 保护） |
| G5 | 设备 token 可缺省匿名 | 代码在 `VB_DEVICE_TOKEN` 未配置时放行；交接约定 §4 要求生产不能默认匿名 | §8 | 已修复：`VB_REQUIRE_DEVICE_TOKEN=1`（`gateway.env.example` 已设）时无 token 一律 401；两者都未配置仍为匿名冒烟模式并在启动日志告警 |
| G6 | IMA ADPCM 帧格式未定义 | 协议只写「4 bit」，未写是否带 WAV/块头、初始状态 | §4.0 | 已定稿并回写 P0 协议 §2.1（高半字节在前，与 `audioop` 逐字节一致） |
| G7 | 文档引用的代码不在分支 | `vb_session`、有界 JSON 编解码、`test-vps-gateway.py`、`mock_ai.py` 的 `MOCK_AI_UPSTREAM`、qtest 改判 `chat_result.answer`，均未见提交 | §13 | 未处理 |
| G8 | 公网仍为 HTTP | 生产需域名、HTTPS、设备端证书校验 | §8、§11 | 未处理（P1） |
| G9 | 网关默认模型 `qwen-turbo` 已下架 | 通用域名返回 404 `model_not_found`，原 `VB_MODEL_NAME` 默认值不可用 | §2.1、附录 A | 已修复：默认 `qwen3.8-flash` + `enable_thinking:false` |

### 1.3 端侧约束（对云端的影响）

| 端侧事实 | 来源 | 对云端的影响 |
|---|---|---|
| 设备只做唤醒词、能量 VAD、端点检测、IMA ADPCM；开放词汇 ASR 在 VPS | P0 架构 §1 | P0 网关必须自己解码 ADPCM；百炼流式 ASR 不接受 ADPCM |
| 上下行消息为 UTF-8 JSON；长期记忆与模型切换端侧无感 | `vb_cloud.h` | 模型路由、记忆、摘要全部在网关 |
| `vb_net` 只有裸 TCP（DNS/connect/send/recv/close） | `vb_net.h` | TLS、SNTP、WebSocket 客户端是端侧 P1 前置项（§11） |
| 音频契约 16 kHz / 10 ms / 160 点单声道 int16；`play_ref` 数字旁路作 AEC 参考 | `vb_audio.h` | `standard` 档与契约一致；`low_cost` 8 kHz 需 port 支持换采样率；P1 下行播放必须经 `play_ref`，否则播放期间无法打断 |
| 事件已有 `VB_EVENT_AEC_VAD / KWS / BARGE_IN`；`vb_session` 在本仓库尚未实现 | `vb_types.h`、`prototype_plan.md` | P1 协议要能驱动会话状态机与 `BARGE_IN` |
| OTA 契约 `begin/write/verify_and_switch/confirm/abort`，策略在 `vb_ota_sm` | `vb_ota.h` | 云端只提供「签名清单 + 镜像下载」 |

### 1.4 功能需求

| 编号 | 需求 | 阶段 | 说明 |
|---|---|---|---|
| FR-1 | 设备接入与鉴权 | P0 共享 token → P1 WS 握手 → P2 一机一密 | 能力协商、心跳、会话续接 |
| FR-2 | 语音识别 | P0 整段 → P1 流式 | 支持热词与上下文偏置；空结果不调用模型 |
| FR-3 | 对话 Agent | P1 | 儿童向人设、Function Calling 工具、输出护栏、情绪标记；P0 只有固定系统提示 |
| FR-4 | 语音合成 | P1 | 增量文本边到边合成、按帧下发、可打断 |
| FR-5 | 打断与状态同步 | P1 | 端侧打断 → 云端 300 ms 内停止下发并取消上游 |
| FR-6 | 长期记忆 | P2 | 对话留存、滚动摘要、结构化画像、语义召回、来源可追溯、可删除 |
| FR-7 | 多模型路由 | P2 | Provider 可插拔；默认模型 + 降级链；按设备组灰度 |
| FR-8 | 配额与限流 | P0 基础（429）→ P2 完善 | 每设备轮次、上游并发、按档位的音频秒数 |
| FR-9 | OTA 分发 | P2 | 签名清单 + 镜像下载 |
| FR-10 | 管理与运维 | P0 指标与健康 → P2 管理 API | 设备注册/吊销、记忆删除、审计 |
| FR-11 | 错误与降级 | P0 | 统一错误码；设备据此回到 LISTEN 或有限重试 |

### 1.5 非功能需求

| 维度 | 目标 |
|---|---|
| 延迟 | P0：说完到拿到文字 ≤ 4 s；P1：说完到听到首个回复音频 p50 ≤ 2.0 s `[待验证]`；P3 ≤ 1.0 s `[待验证]`；打断到停止下发 ≤ 300 ms |
| 并发 | 单 VPS（2C4G）P0 ≥ 20 req/s、P1 ≥ 500 长连接 / 50 并发轮次 `[待验证]`；实际上限受上游限额约束（§5.5） |
| 可用性 | 上游单段故障不影响其它设备；单轮失败可重试一次；`/healthz` 只表示进程可用，第三方故障不触发 systemd 重启 |
| 安全 | 生产 TLS + 证书校验；模型 Key 只在 VPS；设备 token 不入库不入日志 |
| 隐私 | 不落盘原始音频；原始语音离开设备须取得用户授权；transcript 是否留存由隐私策略明确授权；普通日志不含对话内容 |
| 可维护 | 协议有版本号；C/Python 共用黄金向量在 CI 回归；模型切换只改环境变量或配置 |

---

## 2. 上游核实：阿里云百炼（2026-12-27）

### 2.1 端点与模型

下表 `[实测]` 均为 2026-12-27 用按量付费通用 Key（`sk-ws-`，账户余额 0）在通用域名上的结果，探测脚本见附录 B。

| 用途 | 端点 | 模型 | 计费口径 | 标注 |
|---|---|---|---|---|
| LLM（OpenAI 兼容） | `POST https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions` | `qwen3.8-flash`（默认，免费额度 100 万 token）/ `qwen3.7-plus` / `qwen-plus` | Token：0.8 / 2.7 元每百万（qwen3.8-flash） | `[实测]` 200；流式、工具、关思考均可用；`qwen-turbo` 404 `model_not_found` |
| 整段 ASR（P0） | `wss://dashscope.aliyuncs.com/api-ws/v1/inference` | `qwen-audio-3.1-asr-flash-message`（免费额度 100 万 token） | Token：输入 6 / 输出 4.5 元每百万 | `[实测]` 与流式版同一套 `run-task` 流程：发完整段音频 → `finish-task` → 最终句 |
| 流式 ASR（P1） | 同上 | `qwen-audio-3.1-asr-flash-streaming`（免费额度 100 万 token）；备选 `qwen-audio-3.0-asr-flash-streaming`（0.00033 元/秒，无免费额度） | 同上 | `[实测]` 中间结果逐字增长，最终文本正确 |
| 双工流式 TTS（P1） | 同上 | `qwen-audio-3.1-tts-flash`（免费额度 100 万 token） | Token + 字符（`usage.characters`）；单价 `[待验证]` | `[实测]` 文本发出后 0.23–0.60 s 出首帧 |
| 实时语音对话（P3） | `wss://…/api-ws/v1/realtime?model=…` | `qwen-audio-3.0-realtime-plus` | 文本+音频输出 150 元/百万 token | `[文档]`；不在免费额度内，未调用 |
| 工作空间域名 | `https://ws-{WorkspaceId}.cn-beijing.maas.aliyuncs.com/…` 及对应 `wss://` | — | — | `[实测]` 除 `/models` 外全部 403 `Endpoint.AccessDenied`，原因未查明；**本账号不要使用** |
| Token Plan 端点 | `https://token-plan.cn-beijing.maas.aliyuncs.com/compatible-mode/v1` | 25 个模型 | Credits | `[实测]` `GET /models` 200；**条款禁止后端使用，见 §2.3** |

鉴权统一为 `Authorization: Bearer <API_KEY>`。同一把按量付费 Key 对通用域名上的 LLM 与语音模型全部有效；0 余额不影响免费额度内的调用（`[实测]`）。可选头 `X-DashScope-DataInspection` 非必要不启用。

### 2.2 协议要点

**整段 ASR（P0 用）**：对应交接约定 §5 的 `transcribe(audio_pcm16, sample_rate, channels, request_context) → transcript, provider_request_id, duration_ms`。`[实测]` `qwen-audio-3.1-asr-flash-message` 走与流式版相同的 WebSocket 任务流程（`run-task` → 发完整段音频 → `finish-task`），`task-finished` 前收到最终句，实测 4 s 音频约 60 token。百炼 ASR 接受的格式是 pcm / wav / mp3 / opus / speex / aac / amr，**不含 IMA ADPCM**，所以 P0 网关先解码为 PCM16 是必要步骤；8 kHz 档若供应商只收 16 kHz，再在网关重采样。

**流式 ASR** `[文档]`
- `run-task`：`header{action:"run-task", task_id:<uuid>, streaming:"duplex"}`，`payload{task_group:"audio", task:"asr", function:"recognition", model, parameters{format:"pcm", sample_rate:16000, max_sentence_silence, language_hints, vocabulary...}, input{context:[...]}}`；收到 `task-started` 后才能发二进制音频；`input.context` 可放最近 5 轮 user/assistant 文本（每轮 ≤ 400 字）做偏置。
- `result-generated`（`[实测]`）：`payload.output.sentence{sentence_id, begin_time, end_time, text, sentence_begin, sentence_end(true=该句最终), words[{begin_time, end_time, text, punctuation, fixed}]}`，同级还有 `payload.output.text` 与 `payload.output.request_id`；`sentence_end` 只表示一句结束，任务结束以 `task-finished` 为准（`usage{duration, input_tokens, output_tokens}`，实测 4 s 音频 60 token）；`task-failed` 后连接被关闭。
- `max_sentence_silence` 默认 800 ms，可设 200–6000 ms → 服务端自带断句。

**双工流式 TTS** `[文档]`
- `run-task`：`payload{task_group:"audio", task:"tts", function:"SpeechSynthesizer", model, parameters{text_type:"PlainText", voice, format:"pcm", sample_rate, volume, rate, pitch, enable_ssml:false}, input{}}`；收到 `task-started` 后可多次 `continue-task` 发送文本片段（同一 `task_id`）；服务端自动分句并立即合成；文本发完必须 `finish-task`，否则末尾音频不完整。
- `result-generated`（`[实测]`）：`payload.output.type` 为 `sentence-begin` / `sentence-synthesis` / `sentence-end`（**`type` 在 `output` 下，不在 `sentence` 内**），`payload.output.sentence{index, words[]}`、`original_text`、`normalized_text`；每个 `sentence-synthesis` 事件后紧跟一帧二进制音频；`task-finished` 的 `usage{input_tokens, output_tokens, total_tokens, characters}` 为最终用量（实测 37 字符 → 65 token，16 kHz PCM 3.65 s）。

**LLM** `[实测]`（通用域名，`qwen3.8-flash`，流式）：`enable_thinking:false` 时没有 `reasoning_content`，首字 0.96–1.37 s（开发机，含建连）；带 `tools` 的流式调用正常返回 `tool_calls`（`get_weather`），总 1.2–1.6 s。不关思考时波动很大：一次首字 1.06 s，另一次 6.27 s（385 个思考 token），所以语音路径必须关闭。P0 现有实现是非流式 `qwen-turbo`，无工具，且该模型已下架（G9）。

**实时语音对话** `[文档]`：OpenAI-Realtime 风格事件——`session.update{session{modalities:["audio","text"], voice, instructions, input_audio_format:"pcm", output_audio_format:"pcm", turn_detection{type:"server_vad", threshold, silence_duration_ms}}}`、`input_audio_buffer.append{audio:<base64 pcm>}`（16 kHz 单声道 int16）；下行 `conversation.item.input_audio_transcription.completed`、`response.audio_transcript.delta|done`、`response.audio.delta`（24 kHz 单声道 int16）。模型页标注支持 Function Calling、联网搜索、语音打断；限流 RPM 60 / TPM 100,000。

### 2.3 套餐范围风险（已核实）

官方《Token Plan 权限与使用规范》原文：
- 「Token Plan 仅限在编程工具和智能体工具（如 Claude Code、Grok Build、Qwen Code、Qoder、OpenClaw 等）中交互式使用」
- 「不可用于自动化脚本、自定义应用程序后端或任何非交互式批量调用场景」
- 「将 Token Plan 套餐 API Key 用于允许范围之外的调用可能被视为违规或滥用，可能会导致订阅被暂停或 API Key 被封禁」

**处置**：开发机上的套餐 Key 只用于本次可行性核实（共 3 次 `chat/completions`），不写入仓库、不接入网关。网关一律使用按量付费 Key（现有 `VB_MODEL_API_KEY`），这与 P0 现状一致，无需改动。

---

## 3. 总体架构

### 3.1 沿用的 P0 设计原则

以下做法来自 P0 文档与现有网关，本文全部沿用：

- **transport 不绑定状态机**（P0 架构 §3）：P0 HTTP 一次性上传、P1 WebSocket 流式，设备公共会话状态机不变。
- **JSON 做控制、独立二进制帧承载音频，帧内保留版本、类型、长度、时间戳**（P0 架构 §3、P0 协议 §6）：P1 二进制帧头据此定义（§4.2）。
- **公网只暴露 Caddy，gateway 只监听 loopback**（P0 架构 §5）。
- **adapter 隔离供应商字段**（交接约定 §5）：设备协议里不出现任何供应商名词。
- **echo / stub 模式零配额验证**（`vps-gateway/README.md`）：先用假模型打通网络，再切付费端点。
- **`/healthz` 只表示进程可用**，第三方故障不触发 systemd 重启（交接约定 §7）。
- **默认不落盘原始音频**，日志只记元数据（交接约定 §7）。

### 3.2 分层

```
设备                                      VPS                                              阿里云百炼
┌──────────────────────┐                ┌───────────────────────────────────────────┐
│ P0: 唤醒词 / 能量VAD   │  HTTPS / WSS   │ Caddy  :80（现状）  :443（生产，自动证书）   │
│     端点检测 / ADPCM  │ ─────────────▶ │ handle_path /voice-buddy/*  去前缀后转发    │
│     HTTP 上传         │                │   ├─ /v1/device ────▶ :18083 流式服务 (P1)  │
│ P1: vb_ws / vb_cloud  │                │   └─ 其余 ─────────▶ :18082 P0 网关         │
│     流式帧 + 播放      │                │                      /healthz /v1/chat     │
└──────────────────────┘                │                      /v1/audio (已实现)     │
                                         │   :18084 管理面 / 指标（仅 loopback，不路由）│
                                         │   vbgw 共享包：adapters / protocol / pipeline│
                                         └───────────────────────────────────────────┘
```

依赖方向：`transport → session → pipeline → {providers, agent, memory}`；`auth / ota / admin` 只依赖存储，不进入对话热路径。**端侧协议只与 `transport / session` 耦合**，模型替换只改 `providers` 与环境变量。

### 3.3 模块职责

| 模块 | 阶段 | 职责 | 不做 |
|---|---|---|---|
| P0 HTTP 服务（`voice_gateway.py`） | P0 | `/healthz`、`/v1/chat`、`/v1/audio`：校验、有界读取、ADPCM 解码、调 adapter、统一响应 | 流式、TTS |
| 流式服务（`stream_gateway.py`） | P1 | WS 升级与子协议协商、帧大小限制、发送队列与背压、应用层心跳 | 业务逻辑 |
| `session` | P1 | 握手鉴权、`hello/hello_ack` 协商、会话状态机、重连续接同一 conversation | 直接调上游 |
| `pipeline` | P1 | 一轮对话的编排：端点判定 → ASR 收尾 → Agent → 分句 → TTS；打断取消；延迟打点 | 模型细节 |
| `providers` | P0 起 | 每种上游一个 adapter + stub/fake；P0 的 `transcribe()`、P1 的流式接口 | 端侧协议 |
| `agent` | P1 | 人设与提示装配、工具注册与执行、`[e:xxx]` 情绪标记、输出护栏 | 持久化 |
| `memory` | P2 | 会话缓冲 → 对话留存 → 滚动摘要 → 画像 → 向量召回；删除/重置 | 原始音频存储 |
| `auth` / `ota` / `admin` | P2 | 设备注册与吊销、升级清单、管理 API、审计 | |

### 3.4 目录落点

并入分支已有的 `products/linux-buddy/vps-gateway/`，不另起平行目录：

```
products/linux-buddy/
└── vps-gateway/
    ├── README.md
    ├── voice_gateway.py            # P0 公网 HTTP 服务（现有）；补 /v1/audio
    ├── stream_gateway.py           # P1 流式服务入口（/v1/device）
    ├── vbgw/                       # P1 起抽取的共享包：adapters/ protocol/ pipeline/ agent/ memory/
    ├── caddy-voice-buddy.caddy     # 现有：/voice-buddy/* → 18082；P1 追加 /v1/device → 18083
    ├── voice-buddy-gateway.service # 现有
    ├── voice-buddy-stream.service  # P1
    ├── gateway.env.example         # 现有；新键位见附录 A
    ├── deploy_vps.sh               # 现有；P1 追加 venv 安装
    ├── probes/bailian_probe.py     # 上游探测（附录 B）：Key 从仓库外文件读取，不打印
    └── tests/
        ├── test_gateway.py         # P0：/v1/chat、/v1/audio 契约与错误映射（stub 模式，不联网）
        ├── test_stream.py          # P1：轮次、打断、上游 429/5xx/超时、配额、重连、坏包、背压
        └── golden/protocol_v1/     # P1：端云消息黄金向量，供 sdk/common 的 C 编解码测试共用
docs/
├── vps-audio-asr-requirements.md       # P0 交接约定（规范）
├── voice-buddy-p0-audio-protocol.md    # P0 协议（规范）
├── voice-buddy-p0-architecture.md      # P0 架构与成本
└── voice-buddy-cloud-gateway-design.md # 本文
```

`products/linux-buddy/AGENTS.md` 仍不存在，建议下一步补齐（密钥只进 `gateway.env`、标准库优先、测试不联网、供应商字段不出 adapter）。

### 3.5 技术选型

| 项 | P0（现状，保持） | P1 及以后 |
|---|---|---|
| 运行时 | Python 3 标准库 `ThreadingHTTPServer` | asyncio + `websockets`（设备 WS 服务端与上游 WS 客户端）；LLM SSE 用 `aiohttp` 或标准库 + 手工解析 |
| 依赖 | 零第三方依赖 | 最小依赖，`pip` 进 venv；不引入框架级库 |
| 存储 | 无 | SQLite（WAL）→ Postgres + pgvector，经 `MemoryStore` / `DeviceStore` 接口隔离 |
| 部署 | systemd 单文件，`deploy_vps.sh` | 追加一个 unit；容器化只在 CI/开发环境可选 |
| 测试 | 手工 curl | `pytest`，stub/fake provider 覆盖全部异常分支 |

若未来需要在 VPS 本地跑 ASR/TTS 推理，再评估把流式服务拆成 Go/Rust；协议契约与分层不变。

---

## 4. 端云协议

### 4.0 P0 契约要点（引用）

| 项 | P0 值 | 来源 |
|---|---|---|
| 上传 | `POST /voice-buddy/v1/audio`，body 为裸 IMA ADPCM，元数据走 `X-VB-*` 头 | 交接约定 §4 |
| 头字段 | `Authorization`、`X-VB-Version: 1`、`X-VB-Device-Id`、`X-VB-Session-Id`、`X-VB-Seq`、`X-VB-Codec: ima_adpcm`、`X-VB-Profile: low_cost\|standard`、`X-VB-Sample-Rate: 8000\|16000`、`X-VB-Channels: 1`、`X-VB-Duration-Ms` | 同上 |
| 上限 | `low_cost` ≤ 49152 B，`standard` ≤ 81920 B；`X-VB-Duration-Ms ≤ 8000`；要求 `Content-Length`，拒绝 chunked | 交接约定 §3–4 |
| 成功响应 | 200 `voice_result{version:1, session_id, seq, transcript, answer}`，`answer` ≤ 两句 | 交接约定 §6 |
| 错误响应 | `{"error": "...", "detail": "..."}` + HTTP 状态码 | 交接约定 §6 |
| 文本回归 | `POST /voice-buddy/v1/chat`，body `{"version":1,"type":"chat","device_id","session_id","seq","text"}` → `chat_result`；保留作 QEMU 回归与降级通道 | 现有代码、P0 架构 §5 |

**G6 已回写 P0 协议 §2.1**：IMA ADPCM 定为「无 WAV 头、无块头的连续流，经典 Intel/IMA 算法，初始状态为预测值 0、step index 0，**高半字节在前**」，与 Python `audioop.lin2adpcm(pcm, 2, None)` / `adpcm2lin(data, 2, None)` 逐字节一致；设备编码器与网关解码器共同遵守，并以协议文档里的参考向量做回归。选 `audioop` 兼容是为了让设备端 C 编码器在主机回归里有现成的逐字节对照物。

### 4.1 P1 传输扩展：WebSocket

- 端点：`wss://<host>/voice-buddy/v1/device`，子协议 `vb.v1`（`Sec-WebSocket-Protocol: vb.v1`）。
- 鉴权：`Authorization: Bearer <device-token>`，与 P0 同一个 token；握手失败直接 HTTP 401。
- 信封：JSON 文本帧带 `version: 1`、`type`、`session_id`；**上行消息带 `seq`，应答原样回显**（与 P0 `voice_result.seq` 语义一致）；服务端主动推送的消息不带 `seq`，顺序由 WebSocket 保证。
- 会话与对话：session = 一条 WS 连接（内存态，可丢）；conversation = 设备维度的长期对话（P2 持久化）。重连产生新 session，`hello.last_session_id` 续接同一 conversation；上下文不丢，音频不续传。
- 心跳：应用层 `ping/pong`，间隔取 `hello_ack.heartbeat_ms`（默认 20 s）；连续 2 次无 `pong` 判为半开，端侧重连。
- 关闭码：1000 正常（`bye` 之后）；4000 未授权；4001 版本不支持；4002 服务端关闭（可立即重连）；4003 配额耗尽；4004 连续非法消息。4000–4999 为应用自定义区间。

### 4.2 P1 二进制帧

采纳 P0 协议 §6 的设想（帧内带 `frame_seq`、`timestamp_ms`、`payload_len`、`crc16`），定为 16 字节帧头 + 载荷，上下行同格式：

| 偏移 | 长度 | 字段 | 说明 |
|---:|---:|---|---|
| 0 | 2 | `magic` | `0x5642`（小端 `B` `V`） |
| 2 | 1 | `version` | 1 |
| 3 | 1 | `flags` | bit0 = 载荷为 `ima_adpcm`（0 = `pcm16`）；bit1 = 本段最后一帧；其余置 0 |
| 4 | 2 | `frame_seq` | 流内递增、回绕；每个 `listen start` 从 0 开始 |
| 6 | 2 | `header_len` | 16 |
| 8 | 4 | `timestamp_ms` | 帧首样本的设备单调时间 |
| 12 | 2 | `payload_len` | 载荷字节数，≤ 4096 |
| 14 | 2 | `crc16` | CRC-16/CCITT-FALSE，覆盖帧头（`crc16` 字段按 0）与载荷 |

- 上行默认 `ima_adpcm`（设备沿用 P0 编码器，带宽是 PCM16 的 1/4），每段以 `listen start` 开始，网关据此复位解码状态；下行默认 `pcm16`。
- TLS 已保证完整性，`crc16` 的用途是开发态明文链路校验和快速定位丢帧；`timestamp_ms` 用于端到端延迟打点与 AEC 对齐。
- 40 ms 一帧时载荷：16 kHz ADPCM 320 B，PCM16 1280 B。

### 4.3 P1 控制消息

| 方向 | `type` | 关键字段 | 说明 |
|---|---|---|---|
| ↑ | `hello` | `device_id, fw_version, board, features[], audio.up{codec, profile, sample_rate, channels, frame_ms}, audio.down{codecs[], sample_rates[]}, vad.device, last_session_id` | 协商；字段名沿用 P0 的 `codec / profile / sample_rate / channels` |
| ↓ | `hello_ack` | `session_id, server_time_ms, heartbeat_ms, audio.down{codec, sample_rate, channels}, limits{max_listen_ms, max_reply_chars}, resume` | |
| ↑ | `listen` | `state: start\|stop, trigger: kws\|button\|vad` | `start` 对应 P0 的进入录音；`stop` 表示设备端点检测已结束 |
| ↑↓ | 二进制 | 帧头 + 载荷 | §4.2 |
| ↓ | `state` | `value: listening\|thinking\|speaking\|idle` | 灯效；驱动端侧状态机 |
| ↓ | `asr` | `state: partial\|final, text` | `partial` 受 `features` 控制 |
| ↓ | `tts` | `state: start\|end, msg_id` | 包裹下行音频；文本见 `voice_result` |
| ↓ | `voice_result` | `seq`（回显 `listen start` 的 `seq`）, `transcript, answer` | 与 P0 响应同形，端侧解析器可复用 |
| ↓ | `emotion` | `value` | `features: emotion` |
| ↓ | `action` | `name, args` | `features: action`，端侧本地执行（提示音、提醒） |
| ↑ | `abort` | `reason: barge_in\|button\|timeout` | 取消当前轮次 |
| ↑ | `vad` | `state: speech_start\|speech_end` | `vad.device=true` 时的提示 |
| ↑ | `play_report` | `msg_id, state: done\|interrupted\|dropped` | `features: play_report`，决定该轮是否进入记忆 |
| ↑↓ | `memory_sync` / `memory` | `op: pull` → `rev, items{}` | P2 |
| ↓ | `ota` | `available, version` | P2，下载走 HTTPS |
| ↑↓ | `ping` / `pong` | `ts`；`pong` 带 `server_time_ms` | |
| ↓ | `error` | `error, detail, recoverable, retry_after_ms?` | §4.5 |
| ↑ | `bye` | `reason: sleep\|ota\|user` | 睡前主动断开 |

### 4.4 消息示例（黄金向量以 `tests/golden/protocol_v1/` 为准）

```json
{"version":1,"type":"hello","seq":1,"device_id":"xr872-0001","fw_version":"0.1.0","board":"xr872-prod",
 "features":["emotion","play_report"],
 "audio":{"up":{"codec":"ima_adpcm","profile":"standard","sample_rate":16000,"channels":1,"frame_ms":40},
          "down":{"codecs":["pcm16"],"sample_rates":[16000,24000]}},
 "vad":{"device":true},"last_session_id":"session-001"}

{"version":1,"type":"hello_ack","seq":1,"session_id":"session-002","server_time_ms":1769800000000,
 "heartbeat_ms":20000,"audio":{"down":{"codec":"pcm16","sample_rate":16000,"channels":1}},
 "limits":{"max_listen_ms":20000,"max_reply_chars":96},"resume":true}

{"version":1,"type":"listen","seq":2,"session_id":"session-002","state":"start","trigger":"kws"}
{"version":1,"type":"state","session_id":"session-002","value":"listening"}
{"version":1,"type":"asr","session_id":"session-002","state":"partial","text":"今天天气"}
{"version":1,"type":"asr","session_id":"session-002","state":"final","text":"今天天气怎么样？"}
{"version":1,"type":"state","session_id":"session-002","value":"thinking"}
{"version":1,"type":"emotion","session_id":"session-002","value":"happy"}
{"version":1,"type":"tts","session_id":"session-002","state":"start","msg_id":"m-21"}
{"version":1,"type":"tts","session_id":"session-002","state":"end","msg_id":"m-21"}
{"version":1,"type":"voice_result","seq":2,"session_id":"session-002",
 "transcript":"今天天气怎么样？","answer":"今天北京是晴天，很适合出去晒太阳！"}
{"version":1,"type":"state","session_id":"session-002","value":"idle"}

{"version":1,"type":"abort","seq":12,"session_id":"session-002","reason":"barge_in"}
{"version":1,"type":"play_report","seq":14,"session_id":"session-002","msg_id":"m-21","state":"done"}
{"version":1,"type":"error","seq":2,"session_id":"session-002","error":"asr_unavailable",
 "detail":"upstream timeout","recoverable":true,"retry_after_ms":1500}
```

### 4.5 错误码（沿用 P0 的 `error` 名称与 `{error, detail}` 形状）

| `error` | P0 HTTP | P1 触发 | 设备动作 |
|---|---:|---|---|
| `bad_audio_request` | 400 | — | 丢弃片段，回到 LISTEN |
| `bad_request` | 400 | 控制消息非法 | 忽略该消息，按云端 `state` 重新对齐 |
| `unauthorized` | 401 | 握手 401；关闭码 4000 | 停止重试，等待配置更新 |
| `audio_timeout` | 408 | ASR 超时 | 最多重试一次 |
| `audio_too_large` | 413 | 超过 `max_listen_ms` 或帧过大 | 缩短片段或降档 |
| `quota_exceeded` | 429 | 设备或服务配额耗尽；上游 403 `AllocationQuota.FreeTierOnly`（免费额度用完即停）；关闭码 4003 | 延迟提示，回到 LISTEN |
| `asr_unavailable` | 502 | ASR 不可用、5xx、任务失败 | 退避后最多重试一次 |
| `model_unavailable` | 502 | LLM 不可用、超时、5xx | 退避后最多重试一次 |
| `rate_limited`（新增） | — | 上游 429 | 按 `retry_after_ms` 等待后重试一次 |
| `tts_unavailable`（新增） | — | TTS 失败；网关仍下发 `voice_result` | 显示/串口输出文本，播放本地提示音 |
| `unsupported_version`（新增） | — | `hello.version` 不支持；关闭码 4001 | 停止重连并上报 |
| `server_busy`（新增） | 503 | 网关过载 | 退避重连 |

P1 的 `error` 消息都带 `recoverable` 与可选 `retry_after_ms`；作为应答时 `seq` 回显对应请求。

### 4.6 时序

P0 一次性上传：

```
设备                                Caddy                  gateway :18082                        上游
│ POST /voice-buddy/v1/audio ─────▶ 去前缀 ─▶ /v1/audio
│   X-VB-* 头 + ADPCM body ≤ 80 KiB          │ 校验 token / 版本 / 编码 / 档位 / 长度（有界读取，拒绝 chunked）
│                                             │ ADPCM → PCM16（8 kHz 档按需重采样）
│                                             │ transcribe(pcm16, rate, ch, ctx) ─────▶ ASR（整段）
│                                             │ transcript 非空 → model_answer() ─────▶ LLM（非流式，≤ 两句）
│ ◀────────────── 200 voice_result ──────────│ {session_id, seq, transcript, answer}
│ 串口打印 / SPEAK（下行音频在 P1）              │ 任一步失败 → {error, detail}（§4.5）
```

P1 一轮对话（级联）：

```
设备                                流式服务 :18083                        上游
│ listen start ───────────────────▶ │ ASR 已预热（run-task → task-started）
│ [bin] ADPCM 40 ms × N ──────────▶ │ 解码 → bin ─────────────────────────▶ 流式 ASR
│ ◀──────────── asr partial ×k ─────│ ◀─ result-generated(sentence_end=false)
│           （静音 ≥ max_sentence_silence + commit_delay）
│ ◀──────────── asr final ──────────│ ◀─ sentence_end=true；finish-task → task-finished
│ ◀──────────── state thinking ─────│ 预热 TTS；chat/completions(stream, tools)
│ ◀──────────── emotion ────────────│ 工具调用 → 继续生成 → 解析 [e:happy]
│ ◀──────────── tts start ──────────│ continue-task(句 1) ◀─ sentence-synthesis + bin
│ ◀──────────── [bin] PCM16 ×k ─────│ 转发（按协商采样率，必要时 24k→16k）
│ ◀──────────── tts end ────────────│ finish-task → task-finished
│ ◀──────────── voice_result ───────│ 与 P0 同形
│ ◀──────────── state idle ─────────│ P2：写记忆 → 异步摘要
│ play_report done ───────────────▶ │
```

打断：设备在 SPEAK 期间检测到 KWS 或 `VB_EVENT_AEC_BARGE_IN` → 立即停止播放并清空抖动缓冲 → `abort(barge_in)` → 流式服务取消 LLM 请求、关闭 ASR、取消 TTS、清空发送队列 → `state listening` → 设备 `listen start`。
重连：退避重连成功 → `hello(last_session_id)` → `hello_ack(resume:true)` → 设备按自身状态决定是否 `listen start`；未播完的回复不续播。

---

## 5. 管线与 Provider 抽象

### 5.1 P0 管线（`/v1/audio`，已实现）

1. **路由与鉴权**：复用 `/v1/chat` 的 `VB_DEVICE_TOKEN` 校验。`VB_REQUIRE_DEVICE_TOKEN=1` 时 token 未配置也一律 401（交接约定 §4，对应 G5）；该开关与 token 都未配置时保持匿名，仅供本机冒烟，启动日志会告警。
2. **有界读取**：要求 `Content-Length`；缺失或 `Transfer-Encoding: chunked` → 400 `bad_audio_request`；超过档位上限或 `X-VB-Duration-Ms > 8000` → 413 `audio_too_large`（在读 body 之前应答）；读 body 超时（`VB_AUDIO_READ_TIMEOUT`，默认 10 s）→ 408 `audio_timeout`。
3. **头校验**（交接约定 §4 全部项）：失败 → 400 `bad_audio_request`，`detail` 只写原因，不回显原始值。另校验 `Content-Length` 与 `sample_rate × duration_ms ÷ 2000` 相符（容差 `max(256, 期望 ÷ 4)`）。
4. **解码**：IMA ADPCM → PCM16，纯 Python 实现（`ima_adpcm_decode()`），与 `audioop.adpcm2lin` 逐字节一致，不依赖 Python 版本；3.65 s 的 16 kHz 语音解码约 30–75 ms。百炼 ASR 直接接受 8 kHz，`low_cost` 档目前不需要重采样。
5. **ASR**：调用 `transcribe()`；超时 → 408 `audio_timeout`；不可用 → 502 `asr_unavailable`；没有有效 transcript 时不调用模型，返回 502 `asr_unavailable`、`detail` 以 `asr_empty:` 开头。
6. **模型**：复用 `model_answer()`（`VB_MODEL_MODE`、`VB_MODEL_NAME` 默认 `qwen3.8-flash`、非流式、`enable_thinking:false`、`max_tokens 96`、`VB_ANSWER_MAX_CHARS` 默认 96）。
7. **响应与日志**：200 `voice_result`；日志一行 `audio device=… session=… seq=… profile=… duration_ms=… decode_ms=… asr_ms=… model_ms=… status=… error=…`；指标见 §10。

### 5.2 Provider 接口

P0（交接约定 §5 的内部约定，原样采用）：

```text
transcribe(audio_pcm16, sample_rate, channels, request_context)
  → transcript, provider_request_id, duration_ms
```

ASR adapter 模式：`stub`（固定 transcript，验收第 1 条，不联网）、`bailian`（Qwen-Audio ASR-Message 系，`[待验证]`）、`openai_transcriptions`（通用整段转写，`[待验证]`）。adapter 自己负责鉴权、超时和有限重试；供应商原始 JSON 只进调试日志。

P1（按模态细分，每种接口各有百炼实现与 fake 实现）：

```python
class AsrStream(Protocol):
    async def start(self, cfg: AsrConfig) -> None: ...          # 建连 + run-task，返回即 task-started
    async def send_audio(self, pcm: bytes) -> None: ...
    async def finish(self) -> None: ...
    def events(self) -> AsyncIterator[AsrEvent]: ...            # Partial | SentenceEnd | Usage | Failed
    async def close(self) -> None: ...

class LlmStream(Protocol):
    async def start(self, req: ChatRequest) -> None: ...        # messages + tools
    def events(self) -> AsyncIterator[LlmEvent]: ...            # TextDelta | ToolCall | Usage | Done | Failed
    async def cancel(self) -> None: ...

class TtsStream(Protocol):
    async def start(self, cfg: TtsConfig) -> None: ...          # 可先于文本到达
    async def send_text(self, text: str) -> None: ...           # continue-task
    async def finish(self) -> None: ...
    def events(self) -> AsyncIterator[TtsEvent]: ...            # Audio(pcm) | SentenceBegin | SentenceEnd | Usage | Failed
    async def cancel(self) -> None: ...

class RealtimeSession(Protocol):                                # P3
    async def configure(self, instructions: str, tools: list, vad: VadConfig) -> None: ...
    async def send_audio(self, pcm: bytes) -> None: ...
    def events(self) -> AsyncIterator[RTEvent]: ...             # UserTranscript | ReplyText | ReplyAudio | ToolCall | Failed
    async def cancel(self) -> None: ...
```

新增模型 = 新 adapter 文件 + 环境变量改值；端侧协议不变。

### 5.3 P1 级联管线（默认）

1. **预热**：`hello_ack` 后即建立 ASR 上游连接并完成 `run-task`，把建连与 `task-started` 延迟藏到孩子说话之前；每轮 `thinking` 开始时预热 TTS 连接。
2. **上行**：解码 ADPCM 后透传 ASR；`sentence_end=false` 的结果转 `asr partial`；网关同时做能量 VAD（RMS）作为端点判定的次级信号。
3. **端点判定**：满足任一即结束本轮——ASR `sentence_end=true` 且其后 `commit_delay_ms`（默认 300 ms）无新语音；设备 `vad speech_end` 或 `listen stop`；达到 `max_listen_ms`。最终文本为空 → 不回复，按配置偶发提示「我没听清」。
4. **Agent**：装配提示（人设 + 记忆 + 近 N 轮）→ 流式 `chat/completions`（`stream:true`、`enable_thinking:false`、`tools`）→ 工具循环（≤ 3 次）→ 文本增量进入分句器。
5. **分句与 TTS**：按 `。！？；…` 或缓冲 ≥ 40 字在逗号处切分；每句 `continue-task`；`[e:xxx]` 剥离并转为 `emotion`；结束 `finish-task`；超过 `max_reply_chars` 截断并保证句子完整。
6. **收尾**：`tts end` → `voice_result`（与 P0 同形）→ `state idle`；P2 起写记忆。
7. **打断**：§4.6。

### 5.4 P3 实时管线

同一 `session` 下，把设备音频转 `input_audio_buffer.append`（base64 PCM 16 kHz），下行：用户转写 → `asr final`；回复文本累积供记忆；`response.audio.delta` → 24 kHz PCM 重采样到协商采样率后下发。人设与记忆通过 `session.update.instructions` 与 `conversation.item.create` 注入；Function Calling 的事件名以百炼 `voice-conversation-api-references` 为准 `[待验证]`。选择条件：追求更低延迟且接受 LLM 固定为实时模型时启用。

### 5.5 模型路由与降级（P2）

- P0/P1 用环境变量选模型（附录 A）；P2 引入非敏感的 `routing.yaml`：默认模型 + 降级链 + 按设备组规则，密钥仍只在 `gateway.env`。
- 降级链按 `429 / 5xx / 超时` 逐级切换；同一 adapter 连续失败 N 次熔断 60 s；切换事件写审计。
- 上游并发上限按 adapter 配置；实时模型 RPM 60 / TPM 100,000 → 并发会话数需压测确定 `[待验证]`；超限直接回 `rate_limited`，不排队堆积。
- 每设备每日轮次、每分钟轮次在 `auth` 层计数，超限回 `quota_exceeded`。

### 5.6 延迟预算（目标值，`[待验证]`）

| 阶段 | 段 | 目标 |
|---|---|---|
| P0 | 上传 ≤ 80 KiB + 解码 | 0.2–1.0 s + < 50 ms |
| P0 | 整段 ASR | 0.5–1.5 s |
| P0 | LLM 非流式（`qwen-turbo`） | 0.5–1.5 s |
| P0 | **说完 → 拿到文字** | **1.2–4.0 s**（无下行音频） |
| P1 | 端点判定 | 500–1000 ms（`max_sentence_silence` 500–700 + `commit_delay` 300） |
| P1 | ASR 收尾 / LLM 首字 | ≤ 150 ms / 300–800 ms（关闭思考后） |
| P1 | 首句切分 + TTS 首包 | 250–500 ms |
| P1 | 网络 + 端侧抖动缓冲 | 150–300 ms |
| P1 | **说完 → 听到首个回复音频** | **1.4–2.7 s** |
| P3 | 同上 | ≤ 1.0 s |

实测（开发机 → 百炼北京，每次新建 TLS 连接）：LLM 首字 0.96–1.37 s；TTS 文本发出到首帧 0.23–0.60 s；ASR 音频开始发送到首个中间结果 0.99 s。VPS 在北京机房并复用连接后预计更低，`[待验证]`。

实测用量（一轮：上行 4.65 s 音频、回复 37 字符）：流式 ASR 60 token、TTS 65 token、LLM 46–310 token。三个模型的免费额度各 100 万 token，控制台显示约 2027-03-12 到期（2026-12-27 查看时剩余 75 天），评估期够用。

---

## 6. Agent

- **P0**：只有固定系统提示（「用中文简短回答，最多两句话」），无工具，`temperature 0.3`。
- **P1 人设**（按设备组/年龄段配置）：名字、语气（温暖、好奇、鼓励探索）、句长（≤ 2 句、默认 ≤ 96 字与 `VB_ANSWER_MAX_CHARS` 一致）、儿童安全规则（不涉及暴力/恐怖/成人内容；不给医疗法律结论；不索取真实姓名、住址、学校；孩子提到危险时引导告诉大人）。
- **提示装配顺序**：人设与规则 → 当前时间/星期 → 画像摘要 → 召回记忆 → 近 N 轮原文 → 更早的滚动摘要。
- **工具（Function Calling 白名单）**：

| 工具 | 参数 | 依赖 |
|---|---|---|
| `get_time` | — | 无 |
| `get_weather` | city | 天气数据源（可插拔） |
| `tell_story` | topic, length | 提示模板 |
| `remember` | fact, category | `memory` 写画像（带来源） |
| `recall` | query | `memory` 召回 |
| `set_reminder` | time, text | 下发 `action`，端侧本地执行 |
| `play_sound` | name | 下发 `action`，端侧本地资源 |
| `search_web` | query | Provider 能力（百炼联网搜索） |

工具执行：超时 2 s、参数校验、失败回「暂时查不到」话术而不中断对话；工具结果不进入长期记忆。

- **输出契约**：纯口语文本 + 可选行内标记 `[e:happy]`（网关剥离 → `emotion`）。选行内标记而非 JSON 输出，是为了流式分句时零解析成本，且对所有 OpenAI 兼容模型通用。
- **护栏**：输出主题黑名单 + 可选审核接口；回复长度上限；工具循环上限；每轮总时长上限（默认 8 s，超时截断并保证 `tts end`）；失败话术按 `error` 选择。
- **思考模式**：默认关闭；仅 `homework_help` 等显式场景开启，并允许端侧播放本地「想一想」提示音。

---

## 7. 长期记忆（P2）

| 层 | 内容 | 存储 | 生命周期 |
|---|---|---|---|
| T0 会话缓冲 | 当前 session 的轮次 | 内存 | 随连接 |
| T1 对话留存 | `{ts, conversation_id, session_id, turn_id, role, text, played}` | SQLite / Postgres | 默认 90 天，可配 |
| T2 滚动摘要 | 每 K 轮或超 Token 预算时由 LLM 生成，分层（日 → 周 → 月） | 表 | 长期 |
| T3 画像 / 事实 | `{category, key, value, confidence, source{session_id, turn_id, ts}, last_used}` | 表 | 长期，可删除 |
| T4 向量召回 | T1/T3 的 embedding + 向量索引 | sqlite-vec → pgvector | 随源 |

- **写入**：T3 只经 `remember` 工具或后台抽取任务写入；置信度低于阈值不落库；同 key 冲突时新值覆盖并保留历史，满足「可追溯、避免幻觉污染画像」。
- **读取**：每轮检索 T4 top-k（默认 5，按时间衰减）+ T3 核心字段注入提示；`recall` 按需查更多。
- **端侧同步**：`memory_sync pull` 下发精简快照（昵称、几条喜好、最近提醒）与 `rev`，端侧只缓存。
- **隐私**：与 P0 一致，默认不存音频；transcript 留存须隐私策略授权；`DELETE` 设备记忆与端侧恢复出厂触发的重置均删除 T1–T4 并写审计。
- **隔离**：一个设备一个孩子画像（`conversation_id = device_id`）；多孩切换留到以后。

---

## 8. 安全与隐私

| 面 | P0（现状 → 目标） | P1 / P2 |
|---|---|---|
| 传输 | 公网当前为 HTTP，仅用于协议冒烟；生产切换域名 + HTTPS（G8） | 设备强制 TLS 1.2+ 与证书校验；CA 包对应 Caddy 签发机构的根证书（Let's Encrypt → ISRG Root X1，ZeroSSL → USERTrust RSA） |
| 设备身份 | 共享 Bearer token；**未配置时必须拒绝 `/v1/audio`**（G5） | P2 一机一密：服务端只存哈希，可吊销 |
| 模型凭据 | 只在 `/etc/voice-buddy/gateway.env`（600），不入库、不入日志、不进设备响应 | 不变 |
| 输入校验 | 有界读取、拒绝 chunked、头字段白名单与长度上限（交接约定 §4） | 文本帧 ≤ 4 KB、帧载荷 ≤ 4096 B、音频速率 ≤ 协商值 ×1.5 |
| 限流 | P0 基础：按设备的每日音频秒数与请求数（交接约定 §3、§7） | 每设备轮次/分钟与/天；每 IP 连接数；上游并发上限 |
| 数据 | 不落盘音频；原始语音离开设备须取得用户授权并明确保留期限；transcript 留存须授权 | 审计记忆读写与删除；儿童数据最小化 |
| 管理面 | 无 | 只监听 loopback `127.0.0.1:18084`，Caddy 不路由，经 SSH 隧道访问 |

---

## 9. OTA 与设备管理（P2）

- `GET https://<host>/voice-buddy/v1/ota/check?device_id=&fw=&board=&channel=stable|beta` → `204` 无更新；`200 {"update":{"version","url","size","sha256","signature","min_fw","rollout"}}`。清单用发布密钥签名（Ed25519），端侧按平台方式校验（见 `sdk/common/docs/ota_port_mapping.md`）。
- 镜像由 Caddy 以静态文件提供并支持 `Range`，端侧经 `vb_net` + TLS 分块交给 `vb_ota_sm`。
- 管理 API（loopback）：`POST /v1/admin/devices`（注册，令牌只返回一次）、`GET /v1/admin/devices/{id}`、`POST …/revoke`、`DELETE …/memory`、`GET /metrics`。

---

## 10. 部署、可观测、CI

### 10.1 部署

P0 部署（`[实测]` 2026-12-27 上线，VPS `123.56.217.104`，Ubuntu 24.04 / 2 vCPU / 1.6 GB）：`deploy_vps.sh` 安装到 `/opt/voice-buddy-gateway`，`voice-buddy-gateway.service` 以专用用户运行，密钥在 `/etc/voice-buddy/gateway.env`（已存在的 env 文件部署时不会改动）。

持续部署采用**拉取模型**（`products/linux-buddy/vps-gateway/deploy/`，已上线）：VPS 上的 `voice-buddy-deploy.timer` 每 2 分钟 `git fetch` `main`；只有头提交变化且改到运行时文件（`voice_gateway.py`、`deploy_vps.sh`、unit、`deploy/`）才动作；该提交的全部 GitHub check run 成功后才部署；先在 VPS 上跑单元测试，再安装、重启、等 `/healthz`、经公网 Caddy 路径跑 `selfcheck.py`；任一步失败即回滚到上一版，且不重试该提交。GitHub 侧不放任何密钥（仓库公开，VPS 只拉不推），因此不依赖 GitHub → VPS 的入站 SSH。文档、测试、探测脚本的改动只记录、不重启。状态在 `/var/lib/voice-buddy-deploy`，日志看 `journalctl -u voice-buddy-deploy`。

**QEMU 在 VPS 上自回归（已上线，`[实测]` 2026-12-27）**：同一台 VPS 上用 `qemu-system-arm -M xr872` 跑设备固件，经 QEMU 用户态网络直接访问 `127.0.0.1:18082`（客户机里是 `10.0.2.2`），由 `voice-buddy-deploy.timer` 在每次网关或固件变更后执行，形成「提交 → CI → 部署 → 设备固件回归」闭环：

1. **QEMU 套件**：套件由 `.github/workflows/xr-buddy-qemu.yml` 在 GitHub Actions 构建——Linux x86_64 的 `qemu-system-arm`（Gitee `matrix_python/qemu-riscv-ext` 固定提交 `b7dc4cef09`）+ `xr872_rom.bin` + 固件 `vb_qemu-gw.axf`（Gitee `matrix_python/xr872-vb` 固定提交 `6a3c5534e5` + xpack GCC 10.3.1 Linux 版）——`main` 上每次固件路径变更发布为 Release `qemu-<sha>`。VPS 不编译，只 `deploy/qemu-kit.sh --release qemu-<sha>` 下载并校验（SHA-256、共享库、`-M help` 含 xr872）后换入 `/opt/voice-buddy-qemu`，旧套件留作 `.prev` 供回滚。
2. **部署流水线**：`deploy.sh` 把变更分为两类：`gateway`（运行时文件 → 单元测试、安装、重启、selfcheck）与 `firmware`（`products/xr-buddy/qemu/` → 安装该提交的套件并跑固件回归）；固件回归在内核网关变更后也会执行，网关若拒绝固件则回滚。下载不到套件时记 `kit_pending_sha` 下一轮重试，不重启网关；回归失败则回滚套件并把提交记 `failed_sha` 不再重试。没有 CI 检查的提交（纯固件提交）不受 CI 门禁限制。
3. **固件自检**（`qtest_net.c`）直接说 P0 契约：`POST /v1/chat` 判 `chat_result`；携带内嵌 IMA ADPCM 样本（`qtest_net_fixture.h`，由 16 kHz 语音按契约 §2.1 生成，与 `audioop.lin2adpcm` 逐字节一致）的 `POST /v1/audio` 判 `voice_result`；`X-VB-Codec: pcm` 判 `400 bad_audio_request`。端口与可选令牌通过 `VB_NET_PORT` / `VB_NET_DEVICE_TOKEN` 编入 `qtest_net.o`（Makefile 以内容戳触发重编）。
4. **实测**（2026-12-27，VPS Ubuntu 24.04，`deploy.sh --force`）：`qemu-check` 输出 `[qtest] net passed: 10.0.2.2:18082, irqs=55`，网关日志 `audio device=qemu-0001 session=qemu-session-0001 seq=2 profile=standard duration_ms=1800 decode_ms=28 status=200`、并记录 `status=400 error=bad_audio_request`。VPS 安装的依赖库：`libpixman-1-0`、`libslirp0`。
5. **剩余缺口**：固件侧的语音是回放的预编码样本（设备端 ADPCM 编码器属后续里程碑）；真实 Flash XIP / 真板行为仍需样机验证。CI 构建与发布流程 `xr-buddy-qemu.yml` 已实测：`main` 的 `5ac9e51` 发布 Release `qemu-5ac9e51…`（4 个资产），VPS 用 `deploy/qemu-kit.sh --release` 分 3 次断点续传下载完成并安装（VPS 到 GitHub Release 约 15–25 KB/s，套件 6 MB），随后 `deploy.sh` 自动跑固件回归通过（`kit b7dc4ce/5ac9e51`，`[qtest] net passed … irqs=51`）。**自动闭环已实测**（`38e545b` 改到 `products/xr-buddy/qemu/README.md`）：`main` 提交 → `xr-buddy-qemu.yml` 构建并发布 Release `qemu-38e545b…` → 定时器识别 `change: gateway=0 firmware=1 kit=38e545b` → 两轮断点续传取回并安装 → `firmware regression passed … irqs=53` → `deployed_sha=38e545b`，无 pending/failed。

生产 HTTPS 的 Caddy 站点（替换现有 `:80` 站点；P1 路由一并给出）：

```caddyfile
buddy.example.com {
    # Caddy 自动申请并续期证书；WebSocket 升级自动透传
    handle_path /voice-buddy/v1/device {      # P1：更长的路径优先匹配
        reverse_proxy 127.0.0.1:18083
    }
    handle_path /voice-buddy/* {              # P0：/healthz /v1/chat /v1/audio
        reverse_proxy 127.0.0.1:18082
    }
    handle_path /ota/* {
        root * /srv/ota
        file_server
    }
}
```

两个部署注意点：VPS 的 80 / 443 须对外开放；若 VPS 在中国大陆，域名提供 80 / 443 服务需要 ICP 备案，否则只能用非标端口或换境外节点。

P1 新增 `voice-buddy-stream.service`：同一 `EnvironmentFile`，`ExecStart` 指向 venv 中的 python 运行 `stream_gateway.py`，其余加固项与现有 unit 相同。

### 10.2 可观测

日志（journald）：`/v1/audio` 每请求一行 `audio device=… session=… seq=… profile=… duration_ms=… decode_ms=… asr_ms=… model_ms=… status=… error=…`；不记录 `Authorization`、音频 body、供应商完整请求、API key；transcript 默认只在请求内存中使用（`tests/test_gateway.py::test_logs_have_no_token_or_audio` 守护）。

指标（`GET /metrics`，Prometheus 文本，需管理 token；进程内计数，重启清零）：

| 交接约定要求 | 指标 |
|---|---|
| 请求数 | `vb_requests_total{path,status}` |
| ASR 成功率 / 延迟 | `vb_asr_total{result}`、`vb_asr_latency_seconds_sum` / `_count`（summary，非直方图） |
| 模型延迟 | `vb_model_latency_seconds_sum` / `_count` |
| HTTP 4xx / 5xx | 含于 `vb_requests_total{status}` |
| 按 profile 的音频秒数与失败数 | `vb_audio_seconds_total{profile}`、`vb_failures_total{profile,error}` |
| P1 追加 | `vb_ws_connections`、`vb_turns_total{outcome}`、`vb_llm_ttft_ms`、`vb_tts_first_ms`、`vb_turn_e2e_ms`、`vb_upstream_errors_total{provider,error}`、`vb_usage_characters_total`、`vb_usage_duration_seconds_total` |

健康检查：`/healthz` 只表示进程可用；P1 流式服务另有 `/healthz`；上游状态作为独立指标，不触发重启。

### 10.3 CI（`.github/workflows/vps-gateway.yml` 与 `xr-buddy-qemu.yml`）

已落地：Python 3.12 / 3.13 矩阵（3.12 自带 `audioop` 作逐比特对照；3.13 没有 `audioop`，走测试内的参考编码器夹具），运行 `python -m unittest discover -s products/linux-buddy/vps-gateway/tests -v`，stub/fake，不联网、不用真实 Key；路径过滤 `products/linux-buddy/vps-gateway/**`。`deploy-kit` 作业还解析全部部署脚本、对匿名和带令牌的 stub 网关跑 `selfcheck.py`、并以 root 运行 `tests/deploy_sim.sh`（模拟 GitHub / systemctl / QEMU 的部署状态机端到端回归）。P1 再加：`ruff`、P1 协议黄金向量与 `sdk/common` 的 C 编解码测试共用同一目录、扫描提交中的密钥与本机绝对路径。

`xr-buddy-qemu.yml`（路径过滤 `products/xr-buddy/qemu/**`、`tools/xr872-qemu-portable.zip`）：`qemu` 作业从 Gitee 拉固定提交的 `qemu-riscv-ext` 编 Linux `qemu-system-arm`（缓存按 QEMU 提交号）；`firmware` 作业拉 xpack GCC 10.3.1 Linux 版（SHA-256 校验）与 Gitee 的 `xr872-vb` 固定提交，编 `VB_NET_PORT=18082` 的固件，打包套件，并在 runner 上起 stub 网关用刚编的 QEMU 跑一遍 `run-qtest.sh`（与 VPS 上相同的自检）；`release` 作业仅在 `main` 上把套件发布为 Release `qemu-<sha>`（`voice-buddy-qemu-kit.tar.gz`、`qemu-system-arm-linux-x86_64`、`vb_qemu-gw.axf`、`SHA256SUMS`）。

---

## 11. 对设备端的需求（按阶段）

遵循 `sdk/AGENTS.md`：接口在 `sdk/common/include`，实现在 `products/<p>-buddy/port/`，register + callback，不铺平台宏。

### 11.1 P0（一次性 HTTP 上传）

前七项来自交接约定 §2「设备侧另行负责」，补充了实现细节：

| # | 需求 | 说明 |
|---|---|---|
| D1 | 固定唤醒词模块 | 定点 MFCC + 小型关键词模型，或 SDK 的低功耗唤醒模块；不承担开放词汇识别 |
| D2 | 能量 VAD、hangover、端点检测 | 只上传端点之间的语音；不上传唤醒词之前的音频和尾部静音 |
| D3 | IMA ADPCM 编码器 | 按 P0 协议 §2.1（G6）：无块头连续流、初始状态 (0, 0)、**高半字节在前**，输出与 `audioop.lin2adpcm(pcm16, 2, None)` 逐字节一致；8 kHz / 16 kHz 由 profile 决定。**尚未实现**，接入时先过协议文档的参考向量 |
| D4 | 有界环形缓冲 | 单段 ≤ 8 s：8 kHz ≈ 32 KiB，16 kHz ≈ 64 KiB |
| D5 | lwIP HTTP 客户端 | 带 `Content-Length` 的整段 body；禁止 chunked；连接 / 发送 / 响应各有超时；按 `X-VB-*` 组头；生产走 HTTPS + 证书校验 |
| D6 | 会话状态机 | `SLEEP → WAKE_WORD → CAPTURE_AUDIO → ENDPOINT_DETECTED → UPLOAD_AUDIO → WAIT_RESULT → SPEAK → LISTEN`；网络任务经回调把 `voice_result` 交给会话层，音频任务不直接调模型接口 |
| D7 | 错误动作 | 按 §4.5 的 P0 列：丢弃回 LISTEN / 停止重试 / 重试一次 / 缩短或降档 / 延迟提示；每一步都有超时上限，不能长期阻塞在 `UPLOAD_AUDIO` |
| D8 | `seq` 非负递增 | 与 P0 协议一致；按 `session_id` + `seq` 匹配响应 |

P0 状态与 `vb_session`（`prototype_plan.md` M3）命名对应：LISTEN ≈ WAKE_WORD + CAPTURE_AUDIO，UPLINK ≈ ENDPOINT_DETECTED + UPLOAD_AUDIO，THINK ≈ WAIT_RESULT，SPEAK 同名。状态机不绑定 transport，P1 换成流式后只是 UPLINK 段从「整段上传」变成「持续推流」。

### 11.2 P1（WebSocket 流式）

| # | 需求 | 落点 | 验收 |
|---|---|---|---|
| W1 | **TLS**：`vb_tls_ops_t`（或扩展 `vb_net_ops`）`tls_connect(host, port, sni, alpn, timeout, &conn)` / `send` / `recv` / `close`；强制证书校验，CA 包可配置 | `vb_net.h`（v0.6）、`port/net.c`（mbedTLS） | 错误 CA / 过期证书必须失败；握手堆峰值 ≤ 12 KB `[待样机验证]` |
| W2 | **时间**：`vb_net_sntp_sync(timeout)`，TLS 之前完成；时间无效时 TLS 失败并返回 `VB_ERR_NET_TIME`（新增） | `vb_net.h`、`port/net.c` | 无 SNTP 时行为可预期 |
| W3 | **WebSocket 客户端**（公共、平台无关、只走 `vb_net`）：升级握手、掩码、分片接收、ping/pong、close、子协议 `vb.v1`、`Authorization` 头；SHA-1 / base64 / 随机数经 `vb_crypto_ops_t` 由 port 提供，`sdk/` 不自实现密码学 | `include/vb_ws.h`、`src/vb_ws.c`、`include/vb_crypto.h` | host mock 下与流式服务 `--dev` 完成握手与收发；非法帧不越界 |
| W4 | **`vb_cloud.h` v0.6**：`connect(cfg, on_event)`、`send_json`、`send_audio`、`ping`、`disconnect`；新增事件 `VB_EVENT_CLOUD_AUDIO`（仅回调期内有效）、`VB_EVENT_CLOUD_STATE`；回调在网络任务、非阻塞、不 malloc | `vb_cloud.h`、`vb_types.h` | `VB_COMMON_VERSION` 升 0.6.0；ARM GCC `-Werror` 干净 |
| W5 | **协议编解码与帧头**：`vb_cloud_proto.c` 按 §4 实现上行编码与下行解析；`include/vb_frame.h` 按 §4.2 定义 16 字节帧头（小端、显式打包，不依赖结构体对齐）；编码缓冲 ≤ 512 B，解析栈 ≤ 256 B | `sdk/common/src` + `tests/test_cloud_proto.c` | 与 `vps-gateway/tests/golden/protocol_v1` 逐条一致 |
| W6 | **音频管线**：上行每帧 20–40 ms（16 kHz ADPCM 160–320 B）；唤醒后先发 ≥ 300 ms 预录环形缓冲，避免吞掉首字；下行按协商采样率播放，抖动缓冲 120–200 ms，积压时丢最旧；**播放必须经 `play_ref`** | `port/audio.c`、`src/vb_pipe.c` | 首字不丢；背压不 OOM；播放期间 KWS 可打断 |
| W7 | **打断**：`VB_EVENT_AEC_BARGE_IN` / KWS 发生在 SPEAK → ≤ 50 ms 停止播放并清缓冲 → `abort(barge_in)` → `listen start` | `vb_session.c` | host mock 计时断言 |
| W8 | **保活与重连**：应用层 `ping` 间隔取 `hello_ack.heartbeat_ms`；2 次无 `pong` 判半开；重连用指数退避 + 抖动（上限 5 min）；重连后 `hello.last_session_id` 续接；静默超时先发 `bye(sleep)` 再断开 | `vb_cloud` / `app` | 断网恢复后 2 次内重连成功并可对话 |

### 11.3 P2

一机一密 token 存安全存储（XR872 / BK7258 安全区 `[待样机验证]`），经构建参数或产测注入；OTA 客户端（HTTPS `GET /voice-buddy/v1/ota/check` + `Range` 分块下载，交 `vb_ota_sm`）；`memory_sync` 精简快照的本地缓存。

若实现中被迫改 `sdk/common` 头文件，按 `prototype_plan.md` 的规则先补契约再继续。

---

## 12. 里程碑与验收

| 阶段 | 内容 | 验收 |
|---|---|---|
| **P0（当前）** | 实现 `/v1/audio`（G1）、ASR adapter（G2，百炼实现用 `qwen-audio-3.1-asr-flash-message`）、指标（G4）；修复 G3、G5、G9；回写 G6 到 P0 协议；补 `tests/test_gateway.py`；部署到 VPS | 已完成（分支 `sw/vps-gateway-v1-audio`）：交接约定 §9 第 1–7 条证据齐备、`unittest` 37 项全绿且不联网、`seq:-1` 返回 400、默认模型调用返回 200。未执行：部署到 VPS 后取第 8、9 条证据 |
| **P1 流式闭环** | 流式服务 + WS 协议 + 黄金向量；百炼流式 ASR / LLM 流式 + 工具 / 双工 TTS adapter；`session`、级联管线、端点判定、打断、情绪标记；HTTPS 上线；CI 工作流 | 脚本客户端 20 轮：`vb_turn_e2e_ms` p50 ≤ 2.0 s（目标）；打断 ≤ 300 ms；注入 429 / 超时 / 5xx 得到正确 `error`；C/Python 黄金向量一致；日志无 Key |
| **P2 记忆与运维** | 记忆 T1–T3（T4 可选）、一机一密、OTA 清单、管理 API、`routing.yaml`、配额 | 跨 session 记忆生效且可删除；灰度设备拿到指定模型；VPS 上 `wss` 可达 |
| **P3 升级** | 实时管线配置化、Opus（端侧具备后）、WebRTC / AOQ 直连、Postgres + pgvector | 同一端侧固件在三种模型后端下对话正常 |

---

## 13. 风险与待验证项

| 风险 / 待验证 | 影响 | 处理 |
|---|---|---|
| Token Plan Key 条款禁止后端使用（§2.3） | 误用导致 Key 被封，连带影响开发环境 | 网关只用按量付费 Key（现状已如此） |
| 实时语音对话模型（P3）未实测：不在免费额度内 | P3 管线细节待核 | 评估期结束后再测 |
| 工作空间域名对本账号 403 `Endpoint.AccessDenied` | 文档里 MaaS 域名的写法不可用 | 统一走 `dashscope.aliyuncs.com`；需要工作空间域名时先在控制台排查授权 |
| 设备端 ADPCM 编码器尚未实现（G6 已定稿） | 编码器与网关解码器对不上（半字节顺序写反即全噪声） | 按 P0 协议 §2.1 实现，主机回归用 `audioop` 逐字节对照 |
| 8 kHz 档对儿童语音的识别率 | `low_cost` 档不可用 | 用儿童语音样本分别评估 8 kHz 与 16 kHz（P0 架构 §4.2 已提出） |
| 文档与代码不一致（G7） | 按 P0 架构「当前完成度」表推进会落空 | 确认这些代码所在的工作副本并推送，或修正文档 |
| 公网仍为 HTTP（G8） | 音频与 token 明文传输 | P1 前完成域名 + HTTPS；大陆 VPS 需 ICP 备案 |
| P1 级联延迟 1.4–2.7 s（目标） | 儿童体感偏慢 | 压低 `max_sentence_silence`、端侧 VAD 提示、预热；仍不满意则切 P3 |
| 实时模型 RPM 60 / TPM 100k | P3 并发上限 | 压测每会话 Token 消耗；必要时回到级联 |
| 端侧 TLS 内存 / CPU（XR872） | 握手失败或功耗上升 | W1 与 §11.2 预算，样机实测；CA 包裁剪到单根证书 |
| 儿童语音识别准确率与 TTS 音色 | 体验 | 热词表（昵称、家庭成员）、`language_hints`；音色试听后定稿 `[待验证]` |
| 上游协议版本漂移（3.0 → 3.1 模型命名变化） | adapter 失效 | 模型 ID 全部走环境变量 / 配置；stub 回归 + 上游探活 |
| `qwen-audio-3.1-tts-flash` 按 token 的单价未核；其余单价已核（§2.1） | 成本模型不完整（P0 架构 §6 为估算） | 控制台账单核对；`vb_usage_*` 指标已预留 |

借鉴声明：端云交互（JSON + 二进制帧复用、唤醒→录音→上行→TTS 回放→打断的状态机）参考 gitee `henry121/xiao-zhi` 的设计思路，不拷贝代码。

---

## 附录 A：配置键位（对齐 `gateway.env.example` 的命名）

```bash
# ---- 现有键位（网关 0.2 的实际读法）----
VB_GATEWAY_HOST=127.0.0.1
VB_GATEWAY_PORT=18082
VB_MODEL_MODE=echo                      # echo | openai_compatible
VB_MODEL_URL=https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions
VB_MODEL_NAME=qwen3.8-flash           # qwen-turbo 已下架（404），不可再用
VB_MODEL_API_KEY=                       # 只在 VPS，mode 600
VB_MODEL_TIMEOUT=12
VB_ANSWER_MAX_CHARS=96
VB_DEVICE_TOKEN=                        # 设备 token
VB_REQUIRE_DEVICE_TOKEN=1               # 置 1 时 token 未配置也一律 401（G5）；只有本机冒烟才留空
VB_ADMIN_TOKEN=                         # /metrics 的管理 token；未配置则 /metrics 永远 404
VB_LOG_LEVEL=INFO
VB_AUDIO_READ_TIMEOUT=10                # 读 /v1/audio body 的秒数，超时返回 408

# ---- ASR（/v1/audio）----
VB_ASR_MODE=stub                        # stub | bailian
VB_ASR_API_KEY=                         # 缺省时回落到 VB_MODEL_API_KEY
VB_ASR_WS_URL=wss://dashscope.aliyuncs.com/api-ws/v1/inference   # 通用域名；工作空间域名对本账号 403，勿用
VB_ASR_MESSAGE_MODEL=qwen-audio-3.1-asr-flash-message            # 整段识别；免费额度约 2027-03 到期
VB_ASR_TIMEOUT=12
VB_DEVICE_QUOTA_AUDIO_SECONDS_PER_DAY=0  # 0 = 不限；按设备、按 UTC 日计
# 档位上限（8000 ms / 49152 B / 81920 B）是 P0 契约常量，不走环境变量。
# VB_ASR_STUB_TEXT / _DELAY / _FAIL / _EMPTY 只影响 stub 模式，供单元测试使用。

# ---- P1 新增（流式服务）----
VB_STREAM_HOST=127.0.0.1
VB_STREAM_PORT=18083
VB_STREAM_HEARTBEAT_MS=20000
VB_LLM_STREAM_MODEL=qwen3.8-flash
VB_LLM_ENABLE_THINKING=false
VB_ASR_WS_MODEL=qwen-audio-3.1-asr-flash-streaming               # P1 流式；免费额度 100 万 token
VB_ASR_MAX_SILENCE_MS=600
VB_TTS_WS_URL=wss://dashscope.aliyuncs.com/api-ws/v1/inference
VB_TTS_WS_MODEL=qwen-audio-3.1-tts-flash                         # 免费额度 100 万 token
VB_TTS_VOICE=longanhuan_v3.1                                     # 实测可用；儿童音色试听后定稿
VB_TTS_SAMPLE_RATE=16000

# ---- P2 ----
VB_ADMIN_HOST=127.0.0.1
VB_ADMIN_PORT=18084                      # Caddy 不路由
VB_ROUTING_CONFIG=/etc/voice-buddy/routing.yaml
```

## 附录 B：验证命令

P0 本机冒烟（stub 模式，不联网）：

```bash
cd products/linux-buddy/vps-gateway
VB_GATEWAY_HOST=127.0.0.1 VB_GATEWAY_PORT=18099 VB_MODEL_MODE=echo \
  VB_DEVICE_TOKEN=t0ken VB_ASR_MODE=stub python3 voice_gateway.py &
curl -s http://127.0.0.1:18099/healthz
curl -s -X POST http://127.0.0.1:18099/v1/chat -H 'Content-Type: application/json' \
  -H 'Authorization: Bearer t0ken' \
  -d '{"version":1,"type":"chat","device_id":"host","session_id":"s1","seq":1,"text":"hello"}'
```

单元测试（标准库 `unittest`，stub/fake，不联网、不用 Key；2026-12-27 本机 37 项全绿，CI 跑 Python 3.12 / 3.13）：

```bash
python -m unittest discover -s products/linux-buddy/vps-gateway/tests -v
```

网关端到端（真实百炼模型；先跑上面的 `bailian_probe.py tts` 生成样本语音，或自备 16 kHz 单声道 PCM16）：

```bash
python -I products/linux-buddy/vps-gateway/probes/gateway_e2e.py /path/to/key.txt
#   自动拉起网关（VB_ASR_MODE=bailian，VB_MODEL_MODE=openai_compatible），
#   把同一段语音编码成 ADPCM，分别以 standard / low_cost 上传，打印 transcript、answer 与耗时行
```

2026-12-27 实测（开发机，3.65 s 语音「你好呀，我是你的小伙伴。今天想聊点什么？」）：两档 transcript 均与原文一致（仅标点差异）；整次请求 1.9–2.0 s = 解码 42–74 ms + ASR 0.9–1.0 s + 模型 0.9–1.1 s。

上游端点探测（`[实测]` 2026-12-27 全部通过；用按量付费通用 Key，不要用 `sk-sp-` 套餐 Key）：

```bash
pip install websocket-client
python -I products/linux-buddy/vps-gateway/probes/bailian_probe.py /path/to/key.txt all
#   llm : qwen3.8-flash 流式，关思考 / 带工具 / 开思考 三次对照
#   tts : qwen-audio-3.1-tts-flash 双工合成，PCM 存到临时目录
#   asr : 用上一步音频跑 qwen-audio-3.1-asr-flash-streaming 与 -message
```

Key 文件放在仓库外，一行 `sk-ws-…`；脚本只读取不打印。每项输出：HTTP 状态或事件计数、首帧延迟、`usage`；失败时原样打印上游错误体。

## 附录 C：验证状态清单（2026-12-27）

| 项 | 状态 |
|---|---|
| 网关 0.1 基线：`/healthz`、`/v1/chat`（成功、401、400、404） | `[实测]` 本机 echo 模式 |
| 网关 0.2：`/v1/audio` 全部分支（鉴权、头校验、413、chunked、时长不符、408、ASR 失败/空/超时、模型失败、429、30 连发、日志无敏感信息）、`/metrics`、ADPCM 与 WebSocket 编解码 | `[实测]` `unittest` 37 项全绿 |
| `/v1/chat` 的 `seq:-1`（G3） | `[实测]` 0.1 返回 200；0.2 起返回 400 |
| `/v1/audio` 真实上游（`qwen-audio-3.1-asr-flash-message` + `qwen3.8-flash`，按量付费 Key） | `[实测]` 16 kHz 与 8 kHz 均返回 `voice_result`，文本与原文一致，1.9–2.0 s |
| IMA ADPCM 半字节顺序 | `[实测]` `audioop` 为高半字节在前；错序解码平均样本误差 16324（满幅 32767），网关已按此定稿并回写协议 §2.1 |
| `.github/workflows/vps-gateway.yml` | `[实测]` push 触发，unit（3.12 / 3.13）与 deploy-kit 均 success |
| 部署到 VPS、重启后健康检查（交接约定 §9 第 8 条） | `[实测]` 2026-12-27 网关 0.2 上线 `123.56.217.104`（经 `deploy/bootstrap.sh`），`deploy_vps.sh` 重启服务后 `/healthz` 正常，从开发机经公网 IP 跑 `selfcheck.py` 6 过 1 跳过（匿名模式） |
| 持续部署（pull 模型，§10.1） | `[实测]` 2026-12-27 由 timer 自动完成三次更新（`a95dc28`、`b4babf3`、`fb80397`）：各自在 `main` 的 CI 变绿后两分钟内部署，每次只重启网关一次，公网自检通过；VPS → GitHub 链路不稳（TLS 中断、连接超时）时自动等下一拍 |
| Token Plan 端点 `GET /models` | `[实测]` 200，25 模型，含 3 个 `qwen-audio-3.0-*` |
| `chat/completions` + `tools`（`qwen3.8-flash` / `qwen3.7-plus`） | `[实测]` 200，正确 `tool_calls`；默认带 `reasoning_content` |
| 通用 DashScope 端点 + 套餐 Key | `[实测]` 401 `invalid_api_key` |
| Token Plan 使用范围 | `[文档]` 官方原文，禁止自定义应用后端 |
| 整段 ASR / 流式 ASR / 双工 TTS（通用域名，按量付费 Key） | `[实测]` 全部成功；TTS 音频回灌 ASR 文本一致 |
| `enable_thinking:false`（`qwen3.8-flash` 流式） | `[实测]` 无 reasoning；开思考时首字 1.06–6.27 s |
| 工作空间域名 `ws-….cn-beijing.maas.aliyuncs.com` | `[实测]` 模型调用全部 403 `Endpoint.AccessDenied` |
| `qwen-turbo` 是否在售 | `[实测]` 404 `model_not_found` |
| 账户余额 0 时的调用 | `[实测]` 免费额度内不受影响 |
| 延迟、并发、端侧资源预算 | `待样机验证` / `[待验证]` |
