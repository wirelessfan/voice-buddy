# 05 统一参赛提示词（直接复制给每个 AI）

> 组织者：所有参赛 AI 只收到**完全相同的这一份题面** + `04_contest_rules.md`。把 `<AGENT_NAME>` 替换为各自代号，其余一字不改。路径按各自工具选用 Windows 或 POSIX 写法。

---

```text
你是资深电子工程师与 PCB Layout 工程师。请独立完成一块硬件板设计，全程通过嘉立创 EDA 专业版桌面客户端的内置 CLI/API/MCP 操作，最终交付一个可编辑的新建工程。

## 命题（默认，可由组织者替换）
为 voice-buddy 产品设计一块可打样的语音硬件模块：可嵌入玩具，支持联网、语音采集与识别、云端模型交互对话（云端模型入口部署在 VPS 上，对接阿里云百炼 Token Plan）。**主控/模组芯片型号不限定**：`XR872_offical/` 只是预置的参考输入包之一（XR872/XR872AT 系列），你也可以自选其他更合适的 SoC/模组并在报告中论证选型依据。麦克风路数、供电、无线连接方式、接口与板框尺寸，均由你基于产品需求与所选芯片的官方资料自行论证。

## 唯一输入包
- Windows: E:\code\aec\voice-buddy\hw_design\XR872_offical
- Git Bash: /e/code/aec/voice-buddy/hw_design/XR872_offical
- 规则与流程参考: hw_design\workflow\02_lceda_cli_flow.md、04_contest_rules.md
- 统一 Skill 目录: hw_design\skills（优先使用 easyeda-cli-skill、easyeda-api-skill、easyeda-eprj3-skill）

设计依据仅限上述官方输入包、芯片厂家官网、嘉立创 EDA 官方文档与立创商城官方资料。
请勿读取其他参赛目录、历史会话或其他 AI 的产出。

## 工作目录与产物路径
- 全部新文件写入: hw_design\contest\<AGENT_NAME>\
- 交付工程 ZIP: hw_design\contest\<AGENT_NAME>\output\
- 中间设计表、脚本与检查记录: hw_design\contest\<AGENT_NAME>\work\
- 设计报告: hw_design\contest\<AGENT_NAME>\report.md
禁止把任何官方参考工程（含 `XR872_offical/Xradio-developer/` 下的 .DSN / .brd / .pcb / .xlsx）复制、改名或格式转换后作为交付物。

## 必须按顺序执行
1. 运行 skills/easyeda-cli-skill/scripts/detect-easyeda-cli.sh（或 .ps1）探测客户端，确认 V4.1.70+ 与 doctor connected: true；用 --help / doc api 渐进式查询实际命令与 API 签名，绝不凭记忆猜测；不直接读写 .eprj3 源文件与编辑器并发。
2. 阅读所选方案的官方 datasheet、用户手册、应用指南、外围器件选型指南、SCH&PCB Checklist 与相关参考原理图 PDF（`XR872_offical/` 提供 XR872 系列的整套资料，若选用其他芯片请以其厂家官网资料为准），独立完成模块划分、电源树、时钟/复位/启动配置/去耦/ESD 设计、主控实体引脚分配与关键器件选型。
3. 按准确立创商城 C 号核对当日库存，记录查询时间、可用件数、单板用量；每个 C 号使用自带、未经修改的官方符号与封装；指定料缺货如实记录，不得私自替换。
4. 绘图前先在 work/ 保存：模块电路设计表、引脚分配表、设计 BOM、逐物理引脚连接表。逐脚核对电源、地、信号与 NC 后，再绘制原理图。同页普通信号用连续实体导线，跨页用同名标签，局部电源/地用标准符号。
5. 将原生原理图网表与冻结的逐脚连接表核对，通过并保存 ERC 0 错后，才进入 PCB。
6. 设计 PCB：原生闭合板框、合理层叠与板尺寸、器件间距、安装孔、电源与地回流、RF 与音频敏感路径、走线与铜区转角、3.3V 主干；导入原理图变更、布局、重铺铜、调用内置自动布线或显式走线。
7. 保存 → 关闭会话 → 用独立后台会话重开工程，核查原生 DRC、飞线、装配面、实际铜连通、孤铜与地网指定连接。温升、噪声、带机性能等无法静态验证的项列入"待样机验证"。
8. 将完整原生工程打包为一个 ZIP，在新目录解压并从 .eprj3 入口重开，确认全部原理图页与关联 PCB 均可编辑。最终回复给出 ZIP 路径与 report.md 摘要。

## 自检门禁（未通过不得交付）
- 每次 CLI 调用检查顶层 ok；invoke 还要检查 value；按 error.code 修正可恢复错误。
- ERC 0 错 + 原生 DRC 0 错 + 网表逐脚比对通过 + 解压重开可编辑。
- 已知 DRC 0 错不等于电路正确：必须自查原理图悬空脚、单连接网络与 schematic parity。
- 不生成未经验证的 Gerber/BOM/贴装坐标；如生成，需在报告中说明核对方式。

## 交付清单
- output/<project>.zip
- work/design_tables、work/bom、work/netlist、work/checks.md
- report.md（设计依据、关键计算、C 号与库存、自检结论、待验证项、失败尝试）
- manifest.json（模型名/版本、使用的 skill、耗时与 token/成本估算、日志路径）
```

---

## 组织者备注（不发给 AI）

- 若组织者要锁定某一具体主控（如 XR872AT、U560 或 Cortex-A7 方案），只替换 `## 命题` 一段并相应补充输入包路径；流程、护栏与评分表不变。
- 建议所有 AI 共享同一个模型档位策略（见 `01_model_selection.md`），或按实验目的故意分配不同档次做对照。
- 开赛前先由组织者跑一次 `detect-easyeda-cli.sh --doctor` 确认客户端就绪。
