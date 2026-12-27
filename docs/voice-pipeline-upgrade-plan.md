# 软件语音框架升级任务书

状态：待执行。本文依据 2026-12-27 当前工作区核对结果制定；任务清单不是功能完成声明。

执行对象：继续维护 `vb_cloud_proto`、`vb_session` 和 VPS 中文协议修复的 AI。用户自行转发本任务书；本文不代表已向其他会话发送任务。

## 1. 本轮目标与完成定义

优先打通下面这条 P0 链路：

```text
按键触发 / 测试触发
  → PCM16 音频帧
  → vb_pipe → AEC 适配或明确旁路 → VAD / 端点检测
  → IMA ADPCM
  → 公共音频上传契约 → XR872 lwIP / HTTP
  → VPS /v1/audio → ASR adapter → 现有 model adapter
  → voice_result → vb_cloud_proto → vb_session
  → 串口 / 应用回答回调 → 回到 LISTEN
```

公网路径为 `/voice-buddy/v1/audio`，反向代理去掉前缀后，Python 服务接收 `/v1/audio`。

S0–S3 完成代表“语音输入到文字回答”闭环。S4 再完成 TTS 播放、按键打断与真板适配；只有 S4 相应验收通过后才能声称能够语音播报或对话。固定唤醒词可以后接，第一版使用按键。

本轮继续使用纯 C、OSAL、实例上下文和 register + callback。公共模块收口到 `sdk/common/`，复用现有状态机，不另建平行框架，不修改产品目标或硬件工程。

## 2. 已有基础：先保留，再补齐

| 工作区已有能力 | 核对结果 | 执行要求 |
|---|---|---|
| `vb_cloud_proto` / `vb_session` | 已有文本请求、回答解析、最小会话状态机 | 在原实现上演进 |
| 中文协议修复 | 请求文本上限 192 UTF-8 字节；回答上限 384 UTF-8 字节；网关安全截断 | 保留边界和现有回归 |
| SDK / host 测试入口 | SDK 四个测试目标；host 有音频/AEC、WiFi、OTA、PM 测试 | 先建立执行时基线，不把历史报告当成本次结果 |
| VPS gateway | 实现 `/healthz`、`/v1/chat`；`/v1/audio` 尚无 handler | 保留文本回归与诊断通路 |
| `vb_cloud_ops_t.send` | JSON 接口，长度为 `uint16_t` | 不能直接承载最大 80 KiB 整段音频 |
| XR872 QEMU | 已有 SDK 外设/网络测试；`fw/qtest_net.c` 仍自行组织请求 | 将语音业务接到公共协议和会话层 |
| QEMU CI | 当前读取便携包中的预编译 AXF | 新增源码编译验证后再将新功能计入覆盖 |

工作区有其他任务的大量未提交修改。开始前保存 `git status` 和相关文件差异记录；不得清理、覆盖、全量暂存或把他人的改动混入本任务提交。发现同一文件仍有其他 AI 正在编辑时，先确定写入归属，再动该文件。

## 3. 实施顺序

| 阶段 | 核心交付 | 进入下一阶段的条件 |
|---|---|---|
| S0 | 音频字节协议、上传契约、共享测试向量、基线记录 | C / Python 对同一字节流和长度规则有唯一解释 |
| S1 | 公共 VAD、ADPCM、pipe、会话扩展及 host 集成 | host 上完成 PCM 输入到回答的确定性闭环 |
| S2 | VPS 音频入口、解码、stub ASR、真实 ASR adapter | 本地 HTTP 契约通过；真实服务另附联调证据 |
| S3 | XR872 QEMU 公共框架集成、源码构建、回归 CI | 新源码构建的 guest 完成音频上传和回答解析 |
| S4 | TTS 下行、播放、按键打断、真板音频/电源联动 | 软件验收与样机验收分别记录 |

默认按 S0 → S1 → S2 → S3 执行，每阶段形成可审查的提交。S0 冻结后，若由多位维护者协作，S1 与 S2 可以分别认领端侧和网关侧文件；跨端协议由同一维护者统一修改。无需为本任务自动创建其他 AI 会话。

## 4. S0：先冻结协议与资源契约

### S0.1 基线和权威文档

先读仓库 `AGENTS.md`、`products/目标.txt`、`sdk/readme.txt`、相关子目录约定，以及 `products/skills/` 的 C 风格、OSAL、端云、OTA/低功耗和 CI skills。

协议依据按以下现有文件推进：

- `docs/voice-buddy-p0-audio-protocol.md`：P0 设备与网关线缆协议。
- `docs/vps-audio-asr-requirements.md`：网关实现和部署验收。
- `docs/voice-buddy-cloud-gateway-design.md`：整体架构与后续阶段；其中建议须先回写 P0 协议再实现。

将执行时提交号、脏工作区情况、工具链版本、测试命令及实际结果写入 `docs/voice-pipeline-validation.md`。该文件由执行 AI 新建，未执行项写“未执行 / 阻塞原因”。

### S0.2 补齐 IMA ADPCM 字节定义

目前 P0 文档只指定了编码名称，没有完整定义字节表示。整体设计文档建议采用无 WAV 头、无块头的连续 IMA ADPCM 流，每段初始 predictor=0、step index=0。先确认并将这一选择完整回写到 P0 协议，不另造第二份规范。

同时明确：

1. 单字节内两个 4-bit code 的先后顺序，编码与解码的饱和、舍入规则。
2. 一段语音内跨 PCM 帧保持编码状态，新一段语音重置状态。
3. 奇数样本的处理、末尾填充、有效样本数，以及截断请求的判定方法；只有 `duration_ms` 不能唯一表达全部样本计数。
4. 8/16 kHz、mono、最多 8 秒；body 硬上限分别为 49152/81920 字节。依据编码后有效样本数复核时长，不只信任请求头。
5. 若新增有效样本数字段，须同步 HTTP header、设备构造、网关校验和共享向量；不能由两端各自猜测。

在 `tests/fixtures/voice-p0/` 保存无个人信息的 PCM、ADPCM 和预期 JSON/错误样例，附格式、生成方式、参考实现版本与许可证说明。可用合成信号验证编解码；真实 ASR 联调使用授权的语音样本。

至少一组非平凡 ADPCM 向量须由独立参考实现核对。仅用自己写的 encoder/decoder 互相 round-trip 不足以证明兼容。Python 3.13 已移除 `audioop`，须明确支持的 Python 版本或采用已核对许可的替代实现，并纳入 CI。

### S0.3 定义有界音频上传接口

先改 `sdk/common/include/vb_cloud.h` 及必要类型，再实现 transport。现有文本接口继续可用；新增接口的最终名称由代码风格统一。

- 以 `uint32_t` 或合适的 `size_t` 表达总长度、偏移；chunk 可保留较窄长度，但整段不得经过 `uint16_t` 截断。
- 推荐“音频元数据 + 可按偏移读取的 body source + 完成/失败事件 + cancel”。使用已知 `Content-Length` 的单次 HTTP 请求，分块从 source 读取并写 socket，不等于 HTTP chunked upload。
- 明确 source 在成功、失败、取消确认前的生命周期；重试时可从 offset=0 重读。回调输入借用到何时，必须写入头文件。
- 明确部分发送、发送失败、超时、取消、断线和同步回调的语义；禁止网络回调直接重入长耗时采集逻辑。
- 按需更新平台注册校验、XR872 cloud 桥接、mock 和版本标记。`sdk/` 不包含 lwIP、芯片头文件或平台宏。
- `voice_result` 的 transcript、answer、完整 JSON 各自有明确容量。384 字节回答不等于完整响应只需 384 或 512 字节；必须计入 JSON 转义、字段和标识符开销。

**S0 验收**：共享协议样例明确；80 KiB 总长度可完整表达；旧文本测试仍通过；接口所有权、调用上下文、取消和重试规则已写明。

## 5. S1：公共语音流水线与 host 闭环

建议文件落点：

```text
sdk/common/include/vb_vad.h       sdk/common/src/vb_vad.c
sdk/common/include/vb_adpcm.h     sdk/common/src/vb_adpcm.c
sdk/common/include/vb_pipe.h      sdk/common/src/vb_pipe.c
sdk/common/include/vb_session.h  sdk/common/src/vb_session.c
sdk/common/tests/test_vad.c      sdk/common/tests/test_adpcm.c
products/host-buddy/port/        products/host-buddy/tests/
```

### S1.1 VAD / 编码 / pipe

- 复用现有 audio/AEC 契约和 ring buffer；使用调用方持有的实例与固定容量缓冲，音频热路径不动态分配。
- VAD 支持 8/16 kHz，以毫秒配置启动判定、尾静音和最大时长；累加能量时避免 16-bit PCM 平方溢出。参数明确为初始工程默认值，儿童语音效果待样机验证。
- 10 ms 帧处理与当前 host 音频契约对齐；短帧、错误采样率、饱和波形、连续静音、无语音结束和达到 8 秒均有明确动作。
- 仅在用户触发后收集语音。检测端点需要的尾静音使用有界保留窗口，上传时裁掉；不得上传唤醒前音频。
- 编码边采集边进行，仅保留必要 PCM 帧/尾部窗口和有界 ADPCM 片段。16 kHz × 8 秒 PCM16 为 256000 字节，不能无预算地缓存完整 PCM 后再编码；其 4-bit 数据约 64000 字节，最终以冻结格式为准。
- 缓冲溢出必须可观测并结束/丢弃整段。不能丢掉连续 ADPCM 流中间的编码字节后继续上传，否则解码状态失配。
- AEC ref 使用送到 DAC 的最终 PCM，说明帧对齐。没有实际 AEC 时明确旁路，不把 mock 指标当作真实效果。

### S1.2 会话与 transport

在现有 `vb_session` 上增加录音、上传、等待结果、取消与超时所需能力。状态可增加或映射，但保留单一会话所有者，音频和网络回调经队列/事件交给它处理。

- 空片段不发请求；每轮唯一 `session_id + seq`，重试沿用本轮标识。
- 对上传、结果等待和连接分别设置有上限的超时；超时使用 OSAL 时基或注入时钟。
- 400/413 丢弃本轮，401 停止自动重试，408/502 最多重试一次，429 按协议延迟或结束；不叠加 adapter、transport、session 的无界重试。
- 重复、迟到、其他会话、取消前的旧响应不得覆盖新一轮状态。stop/cancel 必须归还 source、缓冲和相关 PM 锁。
- P0 收到文字回答后调用应用回调；由实际消费者明确通知结束，再回 LISTEN。打印文字不能被报告成 TTS 已播放。
- HTTP transport 复用 `vb_net`，正确处理分段收包、HTTP 状态、长度上限和部分发送。不得假设一次 `recv` 等于完整响应。

**S1 验收**：host 走真实公共 pipe、编码器、会话和协议；覆盖正常片段、静音、8 秒封顶、缓冲耗尽、超时、取消、错误响应和迟到响应；至少 100 轮确定性循环后资源归还，无死锁、无持续内存增长。内存结论应给出固定池计数/分配统计或检查工具证据。

## 6. S2：VPS `/v1/audio` 与 ASR

主要修改 `products/linux-buddy/vps-gateway/`，复用现有 `model_answer()` 或提取出的模型 adapter，保留 `/v1/chat`。

1. **入口**：校验 token、版本、设备/会话标识、非负整数 seq、codec/profile/采样率/声道、长度、有效样本数和时长。P0 拒绝 chunked；body 有界读取，读取不完整或超时有稳定错误响应。
2. **解码**：按 S0 格式解成 PCM16，检验样本数和时长。必要时在 VPS 重采样；不宣称 8→16 kHz 能恢复高频信息。
3. **ASR adapter**：至少提供 stub 与一个有官方接口依据的真实 provider。stub 只用于框架测试，真实 provider 凭证通过 VPS 环境配置注入。
4. **调用顺序**：请求有效 → 完整解码 → ASR → 非空 transcript → 模型 → `voice_result`。鉴权失败、格式错误或 ASR 空结果不得继续消耗模型调用。
5. **响应**：与 C 使用相同 UTF-8 字节上限；transcript 上限须冻结并与音频输入的语义区分，不直接套用 `/v1/chat` 请求文本 192 字节上限。
6. **异常**：按现有 P0 文档映射 400/401/408/413/429/502；补全 `asr_empty` 等原文未完整列出的条目，并同步设备动作。
7. **资源与隐私**：设置并发、请求体、读取与上游耗时上限；默认不保存原始音频和 transcript，日志不含 token、模型 key 或 body。生产模式缺少设备鉴权配置时拒绝启动或拒绝服务，不能默认匿名。
8. **重试成本**：定义相同设备/会话/seq 的有界去重与结果复用规则。至少保证在声明的重试窗口内不重复启动同一付费调用；容量、TTL、进程重启后的限制写清楚。

**S2 本地验收**：8/16 kHz 共享向量都经过实际 HTTP handler、解码和 stub adapter；断言 PCM 样本而非仅判断 body 非空；畸形/超限/截断/慢请求、上游超时/空结果/错误均有测试。C 编码产物可由 Python 解码，网关 `voice_result` 可由真实 C 解析器和会话消费。

**S2 真实服务验收**：另行执行有授权语音的真实 ASR + 模型调用，记录配置版本、样本、结果、耗时和成本依据。缺凭证/端点时标记“待真实云联调”，继续完成 stub 与本地回归，不伪称通过。

## 7. S3：XR872 QEMU 跑公共语音框架

- 集成到 `products/xr-buddy/qemu/fw/` 的 SDK guest 和实际构建清单，接入 `products/xr-buddy/port/` 的 OSAL/audio/net/cloud 桥接。
- `fw/qtest_net.c` 不再自行实现另一套语音 JSON/会话逻辑；新增语音场景复用 `vb_session`、`vb_pipe`、`vb_cloud_proto` 与上传契约。
- 首先核实虚拟 Codec 是否支持 PCM/WAV 输入。只有正弦源时，合成信号可用于 stub 链路；真实 ASR 场景须增加可复现语音注入入口。若先通过 guest audio port 注入 fixture，报告应明确它验证公共流水线，未覆盖虚拟 ADC/DMA 采集链。
- 音频编码和请求构造必须在 guest 中完成；不得在宿主机提前编码上传，再将结果注入 guest 冒充完整闭环。
- 提供本地可启动的 stub gateway，地址由参数/环境注入；默认 CI 不访问公网、不消耗模型额度。
- 保留现有外设 qtest，分别报告 Cortex-M4 通用测试、XR872 外设测试、公共语音端云测试，避免混用通过结论。

### 源码构建与 CI 门禁

1. 固定工具链、SDK 与 QEMU 版本，编译本次源码并把新 AXF 传给运行脚本。
2. QEMU CI 的 path filter 覆盖其依赖的 `sdk/common/**`、XR872 port 和相关协议 fixture。
3. 私有 ROM 链接资料缺失时，明确报告源码构建阻塞。旧 AXF 可继续作为外设基线，但不能证明本次会话/音频代码通过。
4. 输出源码提交号或工作树标记、固件哈希、构建日志、guest 串口日志、测试结果和 `.data/.bss`/固件大小。
5. 连续 100 轮 stub 回归，逐轮校验 session/seq；包含断线、上传/上游超时、取消、旧响应和再次成功请求，所有过程有总超时。

**S3 验收**：新源码构建的 XR872 guest 上传两档音频，实际 gateway 返回 `voice_result`，guest 公共解析器取得中文回答并回 LISTEN；断网等故障后可开始新一轮。真实 VPS 场景与本地 stub 场景分别标记；没有虚拟硬件覆盖的部分留待相应验证。

## 8. S4：TTS、按键打断和真板

本阶段在 S3 稳定后实施，协议扩展遵循已有整体设计：

- 先增加可插拔 TTS adapter、下行 PCM 格式与有界播放队列，再接真实 TTS。
- 按键取消后停止本地播放，清理队列并取消本轮上下游请求；旧的 TTS 包不能进入下一轮。host 用虚拟时间验证停止时限，实际时延另测。
- 复用数字播放参考接 AEC；唤醒词、双讲和自然打断在此基础上分别验收。
- 采集、上传、等待、播报期间持有相应 PM 锁，结束和异常路径都释放；OTA 避开活动会话，不改写既有 PM/OTA 的持久化语义。
- 真板依次验证 OSAL、Codec loopback、WiFi、HTTPS、语音上行、TTS 播放、取消与唤醒恢复。

麦克风底噪、AEC ERLE、双讲、儿童语音效果、RF、功耗、续航及 OTA 掉电恢复均标记“待样机验证”，直到有实测证据。

## 9. 验证命令与交付格式

现有基线命令（从仓库根目录，在有 C 编译器的 Linux/WSL 环境执行 make）：

```sh
make -C sdk/common test
make -C products/host-buddy test
python3 -m unittest discover -s products/linux-buddy/vps-gateway -p 'test_*.py'
git diff --check
```

执行 AI 还须新增并记录以下可复现入口；下列为交付要求，当前不宣称已存在：

- 一个 C/Python 共享音频及 JSON fixture 契约测试命令。
- 一个自行启动/关闭本地 stub gateway 的 host 集成测试命令。
- 一个编译当前 guest 源码并运行 XR872 QEMU 语音用例的命令。
- 一个显式启用真实 ASR/模型联调的可选命令，凭证不出现在命令行或日志。

每阶段交付必须包括修改文件、完成项、完整命令、实际通过/失败/跳过结果、资源报告和剩余阻塞。基线已有失败与本次引入的失败分开记录。环境不足不能以编译跳过或旧二进制替代功能通过。

建议提交顺序：

1. S0：协议补齐、共享向量、上传头文件契约。
2. S1：VAD/ADPCM/pipe/session 及 host 集成。
3. S2：网关音频接口、ASR adapter 和跨语言测试。
4. S3：XR872 guest 集成、源码构建与 CI。
5. S4：单独提交 TTS/播放/取消及真板适配。

最终更新 `sdk/prototype_plan.md`、相关 README 和 `docs/voice-pipeline-validation.md`，用“已通过本地回归 / 待真实云联调 / 待样机验证”准确区分状态。

## 10. 可直接转发给执行 AI 的指令

> 请执行 `docs/voice-pipeline-upgrade-plan.md`，承接现有 192/384 UTF-8 字节协议修复，优先完成 S0–S3。先读取当前工作区和仓库契约，保留其他 AI 的改动。按“音频字节规范与上传契约 → 公共流水线与 host 回归 → VPS 音频/ASR → XR872 QEMU 公共会话闭环”逐阶段交付；S4 另列进度。默认测试使用本地 stub，不消耗真实模型额度。不要停留在空目录、接口声明或计划描述；交付实际实现、可复现测试和真实结果。缺真实凭证、专有 ROM 资料或样机时准确标注阻塞，继续所有不依赖该条件的工作。未通过的端到端场景不得报告完成。
