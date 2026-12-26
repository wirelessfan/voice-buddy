# 09 开赛前环境预检与交接边界（开放式主控 / gpt-6.1-sol）

> 本文只固化**基础设施、环境证据与分工边界**，不包含任何选型结论、引脚分配、BOM 或原理图/PCB 设计数据。关键设计部分完整留给 `gpt-6.1-sol` 按 `05_contest_prompt.md` 独立完成，以保证所有参赛 AI 题面与输入一致。

## 1. 本机环境就绪证据（2026-12-26 实测）

| 项目 | 实测值 |
|---|---|
| 客户端 | 嘉立创 EDA 专业版 `4.1.140.8cc86230`（mainland / `lceda-pro`） |
| 安装目录 | `D:\Program Files\lceda-pro\lceda-pro.exe` |
| CLI 桥接 | `doctor` → `{"ok":true,"value":{"endpoint":"JLCEDAPro2907a893","connected":true,"bridgeVersion":"4.1.140.8cc86230","versionMatch":true,"resultChannel":true}}` |
| 运行模式 | `HALF_OFFLINE`（`onlineService: https://pro.lceda.cn`）；本地 `.eprj3` 双向同步，选料查库需联网 |
| 客户端数据根 | `E:\UserData\a\Personal\LCEDA-Pro\`（`projects/`、`example-projects/`、`libraries/`、`database/web.db`、`config.json`） |
| PATH 适配 | 客户端装在 D 盘，官方探测器只扫 `%ProgramFiles%`（C 盘）；已在 `C:\Users\a\bin\lceda-pro` 建立调用 `D:\Program Files\lceda-pro\lceda-pro.exe` 的 Git Bash shim |

**一键复检**：

```bash
bash hw_design/skills/easyeda-cli-skill/scripts/detect-easyeda-cli.sh --text --doctor
```

预期：`Found 1 installation(s)`、`CLI usable : true`、`on PATH : true`，且 `doctor` 中 `connected: true`、`versionMatch: true`。若返回 `No EasyEDA Pro CLI installation found`，检查 `C:\Users\a\bin` 是否在 PATH，或直接调用绝对路径 `"/d/Program Files/lceda-pro/lceda-pro.exe"`。

## 2. 共享输入与规则入口（不替参赛 AI 做设计）

| 文件 | 作用 |
|---|---|
| `05_contest_prompt.md` | **统一题面**：voice-buddy 开放式主控选型，可嵌入玩具、联网、语音采集识别、云端模型对话；主控/模组不限定 |
| `04_contest_rules.md` | 评分表与自检门禁 |
| `02_lceda_cli_flow.md` | 七步闭环与硬性护栏 |
| `hw_design/skills/` | 统一 skill 目录（`easyeda-cli-skill`、`easyeda-api-skill`、`easyeda-eprj3-skill` 等） |
| `hw_design/XR872_offical/` | 唯一参考输入包（XR872/XR872AT 系列官方资料之一，**非强制选型**） |

> 参赛 AI 的设计依据**仅限**上述官方输入包、芯片厂家官网、嘉立创 EDA 官方文档与立创商城官方资料；不得读取其他参赛目录、历史会话或其他 AI 的产出。

## 3. 已准备 vs 明确留白

**已由组织者准备（基础设施）**

- 客户端安装与 CLI 桥接打通，`doctor` 确认 `connected: true`。
- `hw_design/contest/gpt-6.1-sol/` 空骨架：`design/`、`output/`、`work/{design_tables,bom,netlist,checks}`。
- 统一题面、规则、流程、skill 目录与参考输入包就绪。

**完整留给 gpt-6.1-sol 独立完成（关键部分，未预置任何结论）**

1. 主控/模组选型与论证（可使用 XR872 或自选其他 SoC/模组）。
2. 模块划分、电源树、时钟/复位/启动配置、去耦/ESD、天线与音频前端方案。
3. 主控实体引脚分配表与逐物理引脚连接表。
4. 设计 BOM 与立创商城 C 号、当日库存与用量核实。
5. 原理图绘制、原生网表逐脚比对、ERC 0 错。
6. PCB 板框/层叠/布局/布线/铺铜、导入变更与原生 DRC 0 错。
7. 独立后台会话重开校验、ZIP 打包解压重开、`report.md` 与 `manifest.json`。

## 4. 只读预检命令速查（不产生图元、不改动工程）

```bash
# 渐进式查询 CLI / API 签名，禁止凭记忆猜测
lceda-pro --help
lceda-pro --search <keyword>
lceda-pro doc api --search <keyword>
lceda-pro doc format --search <keyword>

# 查看已有会话（复用 user/cli 会话，避免重复 open）
lceda-pro session list
lceda-pro mode query
```

绘图阶段必须遵守 `02_lceda_cli_flow.md` 第 2 节护栏：每次调用检查顶层 `ok`、`invoke` 还要检查 `value`；大脚本用 `--code-file`；不直接读写 `.eprj3` 源文件与编辑器并发；路径统一正斜杠、工程路径纯 ASCII 无空格。

## 5. 交接注意事项

- 客户端 GUI 已打开（截图中可直接看到工程目录 `E:\UserData\a\Personal\LCEDA-Pro\...`）；`lceda-pro open` 每次创建新会话与新窗口，优先用 `session list` 复用已有会话。
- `E:\UserData\a\Personal\LCEDA-Pro\libraries` 目前为空，不预置任何自定义符号/封装；每个 C 号使用嘉立创官方自带、未修改的符号与封装。
- `hw_design/contest/README.md` 规定目录结构与跨目录隔离；本骨架仅建目录，不写入任何设计内容。
