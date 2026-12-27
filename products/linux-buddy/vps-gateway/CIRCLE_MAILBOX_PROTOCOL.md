# 设备组队与跨设备祝福信箱协议草案（`CIRCLE_MAILBOX_PROTOCOL.md`）

> 适用场景：毕业/生日/过年礼品级多设备联动（例如宿舍 4–6 位同学各自定制外壳的桌面小闹钟，在云端组成同一个 Circle，生日前提醒室友录祝福、生日当天自动触发原声祝福播报与一键回谢）。
> 设计原则：**零侵入现有 P0 接口**（`/v1/chat`、`/v1/audio` 保持不变）、**零第三方 Python 依赖**（标准库 `sqlite3` + `http.server`）、**复用设备端既有 IMA ADPCM 编解码与 `vb_cloud_proto` 轻量 JSON 解析器**。

## 1. 端到端业务闭环

```text
[生日前 3 天] 室友 A 的时钟 ──GET /v1/inbox/poll──▶ VPS 发现成员 B 临近生日
                                                      │ 返回 event_hint="wish_prompt"
              室友 A 按键录音 ──POST /v1/inbox/voice──▶ VPS 存 IMA ADPCM，设 deliver_after=B生日当天08:00

[生日当天]    寿星 B 的时钟 ──GET /v1/inbox/poll──▶ VPS 返回 pending_count=N, event_hint="birthday_today"
              B 切生日动画/亮灯，按键或到点播放：
              ├── GET /v1/inbox/{msg_id}/meta   (获取发送人昵称 + 可选 AI 串词)
              ├── GET /v1/inbox/{msg_id}/audio  (流式拉取 IMA ADPCM 原声并解码播报)
              └── POST /v1/inbox/{msg_id}/ack   (标记已播，继续下一条)

[播完回谢]    寿星 B 一键录音 ──POST /v1/inbox/voice (Target="circle_all", Kind="reply_all")──▶ 广播回全宿舍
```

## 2. 服务端数据模型（Python 标准库 `sqlite3`）

数据库路径通过环境变量 `VB_CIRCLE_DB_PATH` 注入（默认 `/var/lib/voice-buddy/circles.db`），语音二进制文件落盘在 `VB_MAILBOX_AUDIO_DIR`（默认 `/var/lib/voice-buddy/mailbox/`），不入代码库。

- **`circles`**：`circle_id`（主键，如 `dorm-402`）、`name`、`created_at_utc`
- **`circle_members`**：`circle_id`、`device_id`（主键）、`nickname`（UTF-8 ≤ 32 字节）、`birthday_mmdd`（如 `0520`）、`calendar_type`（`solar` / `lunar`）、`tz_offset_min`（默认 `480` 即 UTC+8）、`persona_hint`（供 AI 生成贴心串词的简短记忆标签）
- **`mailbox_messages`**：
  - `msg_id`（短字符串 ID，≤ 32 字节）、`circle_id`、`from_device_id`、`to_device_id`
  - `kind`：`birthday_wish` | `voice_note` | `reply_all`
  - `deliver_after_utc`（未到该时间前不对接收端可见，确保生日惊喜不提前泄露）
  - `audio_path`、`sample_rate`（8000 / 16000）、`sample_count`、`duration_ms`
  - `transcript`（可选 ASR 文本，≤ 384 字节）、`ai_intro`（可选大模型生成的暖场串词，≤ 384 字节）
  - `status`：`scheduled` | `ready` | `played` | `expired`、`expires_at_utc`（默认投递后 30 天自动清理音频文件）

## 3. HTTP 接口契约

所有设备端接口沿用现有 `Authorization: Bearer $VB_DEVICE_TOKEN` 鉴权；群组管理接口沿用 `Authorization: Bearer $VB_ADMIN_TOKEN`（未配置时返回 404）。所有文本字段严格保证 UTF-8 安全且 ≤ 384 字节，以兼容 `sdk/common/src/vb_cloud_proto.c` 共享解码器。

### 3.1 管理端：创建群组与绑定设备
| Method | Path | 说明 |
| :--- | :--- | :--- |
| `POST` | `/v1/circles` | 创建群组：`{"circle_id":"dorm-402","name":"402宿舍"}` |
| `POST` | `/v1/circles/{circle_id}/members` | 绑定/更新设备成员（`device_id`、`nickname`、`birthday_mmdd`、`calendar_type`、`tz_offset_min`） |

### 3.2 设备端：低频心跳轮询（`GET /v1/inbox/poll`）
桌面常供电时钟每 5–15 分钟（或按键唤醒时）调用一次；后续 P2 升级 WebSocket / MQTT 长连接时可复用同一 JSON 载荷格式。

- **请求头**：`Authorization: Bearer <token>`、`X-VB-Version: 1`、`X-VB-Device-Id: <device_id>`
- **响应（200 OK，扁平 JSON，兼容轻量 C 解析器）**：
```json
{
  "version": 1,
  "type": "inbox_poll",
  "pending_count": 3,
  "next_msg_id": "m_20260520_01",
  "event_hint": "birthday_today",
  "target_device_id": "",
  "prompt_text": "生日快乐！402宿舍有3条语音祝福等你拆开"
}
```
- `event_hint` 枚举：
  - `"none"`：无事发生
  - `"wish_prompt"`：群里有成员将在未来 3 天内过生日，且本设备尚未录制祝福；此时 `target_device_id` 填寿星 `device_id`，`prompt_text` 提示录制
  - `"birthday_today"`：今天是本设备主人生日且有待播祝福（触发时钟生日表盘/灯效）
  - `"new_voice_note"`：有日常跨设备语音留言或寿星回谢待播

### 3.3 设备端：录制并发送跨设备语音祝福（`POST /v1/inbox/voice`）
100% 复用 `/v1/audio` 的 ADPCM 线格式（无头经典 IMA ADPCM，高半字节优先，与 `sdk/common/src/vb_adpcm.c` 一致）与基础头，仅新增 3 个路由头：

| 新增请求头 | 必填 | 说明 |
| :--- | :---: | :--- |
| `X-VB-Target-Device-Id` | 是 | 目标设备 `device_id`，或 `"circle_all"`（向同组除自己外所有成员广播，用于回谢） |
| `X-VB-Kind` | 是 | `birthday_wish` / `voice_note` / `reply_all` |
| `X-VB-Deliver-After` | 否 | Unix 秒级时间戳；`birthday_wish` 未传时由服务端自动对齐目标成员生日当天本地 `08:00` |

- **响应（200 OK）**：`{"version":1,"type":"inbox_sent","msg_id":"m_20260520_01","deliver_after":1779235200}`
- **校验与限流**：复用 `VB_DEVICE_QUOTA_AUDIO_SECONDS_PER_DAY` 与最大时长上限（建议单条祝福 ≤ 15 s），非同组设备互发直接返回 `403 forbidden`。

### 3.4 设备端：拉取并播报祝福 + 确认已播
1. **`GET /v1/inbox/{msg_id}/meta`**（校验当前 `X-VB-Device-Id` 必须为该消息 `to_device_id`）：
   - 返回 `{"version":1,"type":"inbox_meta","msg_id":"...","from_nickname":"大刘","sample_rate":16000,"sample_count":64000,"duration_ms":4000,"ai_intro":"接下来是大刘从上海发来的生日祝福"}`
2. **`GET /v1/inbox/{msg_id}/audio`**：
   - 返回 `Content-Type: audio/x-ima-adpcm` 原始字节流，支持按小块流式读取并经 `vb_adpcm` 解码直出 DAC（避免整段音频撑爆小 RAM 设备）。
3. **`POST /v1/inbox/{msg_id}/ack`**：
   - 标记该消息为 `played`，响应 `{"version":1,"type":"inbox_ack","msg_id":"...","remaining":2}`。

## 4. 设备端 `sdk/common` 最小边界设计

在 `sdk/common/` 新增完全平台无关的轻量模块 `vb_inbox`（不引入任何芯片/RTOS 头文件，仅复用 `vb_net_ops_t`、`vb_adpcm`、`vb_cloud_proto`）：

- **回调事件**：
  - `VB_INBOX_EVENT_WISH_PROMPT`：提示录制祝福（时钟亮柔和提示灯或播报 `prompt_text`）
  - `VB_INBOX_EVENT_READY`：有待播祝福/留言（`birthday_today` 时切生日表盘/动画）
  - `VB_INBOX_EVENT_PLAY_DONE`：队列播完，可引导用户短按回录 `reply_all`
- **内存预算**：轮询 JSON 缓冲复用 `vb_session` 既有响应缓冲（≤ 1 KB）；播放音频采用 1–2 KB 分块拉取解码，XR872 / BK7258 / BL618 均可零压力运行。

## 5. 分阶段落地计划

1. **P1（最小可用闭环）**：在 `voice_gateway.py` 增加 `sqlite3` 群组/信箱存储与上述 6 个 HTTP 端点 + 全量 `unittest` 覆盖；先实现纯原声 ADPCM 录制、定时解锁与按序播报。
2. **P2（贴心体验增强）**：接入农历生日换算、大模型自动生成串场祝福词（`ai_intro`）与 TTS 播报、以及桌面常供电时钟的 WebSocket / MQTT 实时推送替代轮询。
3. **P3（礼盒定制化）**：提供极简 Web 配置页，支持出厂前或扫码配网时一键创建宿舍群组、填写真实生日与自定义外壳/角色人设。
