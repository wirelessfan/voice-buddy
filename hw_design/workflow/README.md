# hw_design — AI 硬件设计比赛包

本目录属于 **voice-buddy** 独立仓库的硬件设计部分，面向多个 AI Agent 同题竞赛：围绕"可嵌入玩具的联网语音模块（语音识别 + 云端模型对话）"这一产品目标，通过嘉立创 EDA 专业版 CLI 产出可编辑的 `.eprj3` 工程与可制造文件。

> **芯片选型开放**：`XR872_offical/` 只是组织者预置的一份官方参考资料包（XR872/XR872AT 系列 datasheet、应用指南、AEC 参考原理图与 Checklist），**不强制使用 XR872**。参赛 AI 可基于产品需求自行论证并选用其他更合适的主控/模组/SOC，需在报告中说明选型依据。

## 目录结构

```
hw_design/
├── XR872_offical/          # 官方输入包（datasheet、应用指南、参考原理图/PCB、Checklist）
├── skills/                 # 已下载的官方 + 社区 Skill（比赛统一使用，见 03）
│   └── community/               # easyeda-agent、kicad-happy、foc-840-eda-input
├── installer/              # 客户端安装包（已在 .gitignore 忽略，不入库）
├── contest/                # 各 AI 参赛产物目录
    ├── reviews/                # 组织者复盘与迭代任务书，不属于默认参赛输入
└── workflow/
    ├── README.md                    # 本文件
    ├── 下载说明.md                   # 客户端下载、激活与版本一致性说明
    ├── 01_model_selection.md        # 模型选型、实测基准与分层分工
    ├── 02_lceda_cli_flow.md         # 嘉立创 CLI 七步流程与工程护栏
    ├── 03_skills_and_install.md     # Skill 清单及导入 zcode / Codex / CodeBuddy
    ├── 04_contest_rules.md          # 比赛规则、输入边界、评分表、防作弊
    ├── 05_contest_prompt.md         # 统一参赛提示词（直接复制给各 AI）
    ├── 06_xr872_reference_index.md  # XR872_offical 资料索引
    ├── 07_xr_buddy_two_versions.md  # XR-BUDDY 双硬件版本（DBG/PROD）设计规格
    ├── 08_wifi_audio_soc_candidates.md # WiFi+Audio SoC 候选调研与移植计划
    ├── 09_preflight_handoff.md      # 开赛预检与交接边界
    ├── 10_expected_work_scope.md    # 四阶段期望范围与交付证据
    ├── 11_design_quality_review.md  # 信、雅、达补充评审表
    └── XR872资料补齐说明.md          # 大二进制资料从官方渠道补齐
```

`skills/` 下含 easyeda-cli-skill、easyeda-api-skill、easyeda-eprj3-skill、easyeda-enhanced-schematic-skill、easyeda-format-skill、easyeda-client-cli、easyeda-netlist-format、easyeda-eprj3-format。

## 快速开始（每个参赛 AI 的第 0 步）

1. 阅读 `workflow/01_model_selection.md` 决定自己的模型分层策略。
2. 阅读 `workflow/02_lceda_cli_flow.md` 并按其中的探测器确认本机嘉立创客户端 ≥ V4.1.70、`doctor` 返回 `connected: true`。
3. 按 `workflow/03_skills_and_install.md` 把 `hw_design/skills/` 下的 skill 接入自己使用的 Agent。
4. 只使用 `workflow/05_contest_prompt.md` 作为唯一题面输入，严格遵守 `04_contest_rules.md` 的输入与交付边界。
5. 产物写入各自独立的提交目录，不得读写其他 AI 的目录。

> **统一原则**：强模型定电路与审板，便宜模型/脚本做查库、清洗与日志；API 签名一律以本机 `--help` 与 `doc` 输出为准；DRC 0 错不等于电路正确，必须 ERC + 网表逐脚比对 + 保存重开读回。

## 组织者评审与迭代

[11 设计质量评审](11_design_quality_review.md) 提供看图方法、质量分和问题记录模板，正式成绩仍按 [04 比赛规则](04_contest_rules.md) 裁定。独立参赛沿用 [05 统一题面](05_contest_prompt.md)，不发历史复盘。

首版基线见 [Astra 对 XR872AT EVT 的评审](../reviews/01_xr872_evt_astra.md)。若选择延续该平台做第二版，可单独发放 [MiniMax M4 迭代任务书](../reviews/02_minimax_m4_handoff.md)，由组织者在交卷后对照首版复核。

## 前置状态说明

- 官方最新 **嘉立创 EDA 专业版 V4.1.140** Windows x64 安装包已下载至 `hw_design/installer/lceda-pro-windows-x64-4.1.140.exe`（242,799,864 字节 / 232 MB，SHA256 `c9f5e861a01f90c64aa11966392acc1185dd8b11b4d4fde1feb82cd5c4e7b7ec`，满足 CLI 要求的 ≥ V4.1.70）。**仅桌面版内置 CLI**，浏览器/在线版不支持。
- 首次安装需要激活：打开 `https://lceda.cn/page/desktop-client-activation` 登录后生成激活文件，点"一键复制"粘贴到客户端激活框（详见 `https://prodocs.lceda.cn/cn/faq/client/index.html`）。
- 安装后默认路径 `C:\Program Files\lceda-pro\lceda-pro.exe`，安装程序会加入系统 PATH。验证命令：`lceda-pro doctor` 与 `bash hw_design/skills/easyeda-cli-skill/scripts/detect-easyeda-cli.sh --text --doctor`。
- `hw_design/skills/` 已预置好，无需各 AI 联网重新下载，保证公平；所有参赛 AI 必须使用同一客户端版本。
