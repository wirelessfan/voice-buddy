# voice-buddy

软硬件一体化、端云一体的低成本玩具「语音伴侣」平台：可嵌入玩具的 WiFi + Audio SoC 模块，支持联网、语音识别与云端大模型对话，能够记住与孩子们的对话并伴随成长。

## 仓库导航

| 目录 | 说明 |
|---|---|
| `AGENTS.md` | AI Agent 协作总纲（先读） |
| `products/目标.txt` | 产品与技术需求宪法（最高优先级输入） |
| `products/AGENTS.md` | 平台产品目录规范与推进顺序 |
| `products/*-buddy/` | 各硬件平台移植与产品应用（规划：xr / esp / bk / rtl / ws / linux / win） |
| `products/skills/` | 自研软件 Agent Skills（C 风格、OSAL 移植、端云、OTA/低功耗、CI） |
| `sdk/AGENTS.md`、`sdk/readme.txt`、`sdk/common/` | 设备无关公共层契约与框架（OSAL、WiFi/lwIP、voice/AEC、OTA/PM/Cloud；含 XR872 × BK7258 共性调研与 host 回归） |
| `products/bk-buddy/AGENTS.md` | BK7258 平台移植契约与 `sdk/common` 能力映射 |
| `hw_design/` | 硬件设计赛道：嘉立创 EDA CLI 工作流、技能包、XR872/BK7258 官方资料与 AI 比赛规则 |
| `hw_design/platform_docs/bk7258/` | BK7258 官方 Datasheet V2.2 与平台资料包 |
| `.github/workflows/sdk-common.yml` | GitHub CI：公共框架 host 编译回归 |
| `docs/` | 端云音频与云端网关设计：P0 音频协议、VPS ASR 交接约定、P0 架构与成本、云端网关整体设计（P0–P3）；网关实现见 `products/linux-buddy/vps-gateway/` |

## 关键约定

- **硬件**：初期以 XR872/XR872AT 打通关键技术，BK7258 为全双工首发推进平台；芯片选型开放，WiFi+Audio SoC 候选调研与移植计划见 `hw_design/workflow/08_wifi_audio_soc_candidates.md`，BK7258 官方资料见 `hw_design/platform_docs/bk7258/README.md`，工作流入口见 `hw_design/workflow/README.md`。
- **软件**：精简 C（不用 C++ 框架），轻量 OOP + `register`/`callback` 解耦，公共部分下沉 `sdk/`，后续支持 JerryScript 扩展，必备 OTA 与低功耗。
- **端云**：自有 VPS 网关对接阿里云百炼 Token Plan，未来可扩展豆包、WorkBuddy 等模型；对话长期记忆与隐私保护由网关统一管理。
- **安装包与官方资料**：嘉立创 EDA 专业版客户端安装包（232 MB）与 XR872 官方大二进制资料（182 MB）均未入库；下载与激活见 `hw_design/workflow/下载说明.md`，XR872 资料从官方渠道补齐见 `hw_design/workflow/XR872资料补齐说明.md`。

## 快速开始

1. 阅读 `AGENTS.md` → `products/目标.txt` → `sdk/readme.txt`。
2. 软件开发启用 `products/skills/` 下的 5 项 skill（导入命令见 `products/skills/README.md`）。
3. 硬件设计与 AI 比赛从 `hw_design/workflow/README.md` 开始，并启用 `hw_design/skills/` 中的嘉立创官方 EDA skill。
