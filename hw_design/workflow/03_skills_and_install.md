# 03 已下载 Skill 清单与导入方法

所有 skill 已预置在 `hw_design/skills/`，**各参赛 AI 使用同一副本，不要联网下载或私自改写**，以保证同题同工具。

## 清单

| 目录 | 来源 / Star | 许可 | 用途 |
|---|---|---|---|
| `easyeda-cli-skill` | easyeda 官方 / 143 | Apache-2.0 | **主力**：驱动桌面客户端内置 CLI，含只读探测器 `scripts/detect-easyeda-cli.sh` / `.ps1` |
| `easyeda-api-skill` | 官方 / 1411 | 未声明 | 完整 API 参考（120 类 / 62 枚举 / 70 接口），含 `references/`、`guide/` |
| `easyeda-eprj3-skill` | 官方 / 177 | MIT | 离线生成/编辑/校验 `.eprj3`，ERC/DRC、网表比对、客户端桥接 |
| `easyeda-enhanced-schematic-skill` | 官方 / 60 | 未声明 | 原理图增强，依赖 `easyeda-api-skill` |
| `easyeda-format-skill` | 官方 / 33 | Apache-2.0 | 格式数据生成；中文入口在 `skill_zh-cn/SKILL.md` |
| `easyeda-client-cli` | 官方 / 64 | 未声明 | 参考文档：`easyeda-cli.md`、`cli-for-ai.md`、`easyeda-format.md` |
| `easyeda-netlist-format` | 官方 / 2 | 未声明 | 参考文档：原理图网表格式与校验脚本 |
| `easyeda-eprj3-format` | 官方 / 8 | 未声明 | 参考文档：`.eprj3` 格式规范与示例 |
| `community/easyeda-agent` | 社区 / 1678 | 未声明 | Go 实现的增强方案，参考其网表金标准、快照、读回验证与护栏设计 |
| `community/kicad-happy` | 社区 / 2164 | MIT | 评审向 skill（原理图/BOM/EMC 预合规），可用于第三方交叉评审 |
| `community/foc-840-eda-input` | 嘉立创比赛范本 / 2 | MIT | 官方比赛的输入包与提示词组织范式（需求/步骤/工具三层） |
| `voice-buddy-kicad-hw` | **本仓自研（XR872AT EVT V2 实战提炼）** | 仓库自研 | **KiCad 10 单一真源 4 层硬件全流程**：单一冻结规格、QFN 4×4 EP/RF 3313+L3 避空/模拟 AEC 护栏、KiCad 10 `pcbnew` 铺铜与 rip-up 收敛、6 项门禁与自包含 ZIP 打包 |

> 许可提示：标"未声明"的仓库未附 LICENSE，仅限本次内部评估/比赛使用，商用前需另行确认。

## 各 Agent 的 Skill 目录与导入

三者均遵循 Agent Skills 标准（`SKILL.md` + YAML frontmatter `name` / `description`），内容通用，仅安装路径不同。

| 工具 | 用户级目录 | 项目级目录 | 调用方式 |
|---|---|---|---|
| **Codex CLI** | `~/.codex/skills/<name>/SKILL.md` | `.agents/skills/<name>/SKILL.md` | 自动触发或 `$<name>` |
| **CodeBuddy** | `~/.codebuddy/skills/<name>/SKILL.md` | `.codebuddy/skills/<name>/SKILL.md` | 自动触发 / `/<name>`；设置页可"导入 Skill" |
| **ZCode**（zcode.z.ai） | `~/.zcode/skills/<name>/SKILL.md` | 项目设置中启用 | `$<name>`；设置→技能→导入 可扫描 Claude Code / Codex 等已有目录 |
| zayfen/zcode（Rust CLI） | — | `docs/skills/<name>/SKILL.md` | 按 relevance 自动选择 |

**ZCode 特别限制**：`description` ≤1024 字符、正文 ≤100 KB；启用过多技能会导致注入元数据降级为仅名称，建议只启用 `easyeda-cli`、`easyeda-api`、`easyeda-eprj3` 三项。改完配置发送 `/reload` 生效。

### 一键安装（把官方主力 skill 接入各工具）

Windows PowerShell：

```powershell
$src = "E:\code\aec\voice-buddy\hw_design\skills"
$targets = @("$env:USERPROFILE\.codex\skills", "$env:USERPROFILE\.codebuddy\skills", "$env:USERPROFILE\.zcode\skills")
foreach ($t in $targets) {
  New-Item -ItemType Directory -Force -Path $t | Out-Null
  foreach ($s in @("easyeda-cli-skill","easyeda-api-skill","easyeda-eprj3-skill","easyeda-enhanced-schematic-skill")) {
    $dst = Join-Path $t $s
    if (-not (Test-Path $dst)) { Copy-Item -Recurse (Join-Path $src $s) $dst }
  }
}
```

Git Bash：

```bash
SRC=/e/code/aec/voice-buddy/hw_design/skills
for T in ~/.codex/skills ~/.codebuddy/skills ~/.zcode/skills; do
  mkdir -p "$T"
  for S in easyeda-cli-skill easyeda-api-skill easyeda-eprj3-skill easyeda-enhanced-schematic-skill; do
    [ -e "$T/$S" ] || cp -r "$SRC/$S" "$T/$S"
  done
done
```

若要让所有 AI 在同一工作区直接读取项目级 skill，也可在 `hw_design/` 下建立 `.agents/skills/` 与 `.codebuddy/skills/` 软链指向上述目录（Windows 需管理员或开发者模式；不确定时直接复制）。

## frontmatter `name` 对照（调用 `$<name>` 时以此为准，可能与目录名不同）

| 目录 | SKILL.md 路径 | `name` |
|---|---|---|
| `easyeda-cli-skill` | `SKILL.md` | `easyeda-cli` |
| `easyeda-api-skill` | `SKILL.md` | `easyeda-api` |
| `easyeda-eprj3-skill` | `SKILL.md` | `easyeda-eprj3` |
| `easyeda-enhanced-schematic-skill` | `SKILL.md` | `easyeda-schematic-net-fanout` |
| `easyeda-format-skill` | `skill_zh-cn/SKILL.md` | `easyeda-format` |
| `voice-buddy-kicad-hw` | `SKILL.md` | `voice-buddy-kicad-hw` |

> 注意：`easyeda-api-skill` v2.x 面向**扩展开发者的 API 查阅与签名核对**，不再包含桥接服务；实时驱动编辑器请用 `easyeda-cli` 或 `easyeda-eprj3`，旧桥接由 Run API Gateway 扩展提供。

## 使用约定

- `easyeda-cli-skill` 明确声明：**命令与 API 随客户端版本变化，以本机 `--help` 和 `doc` 为唯一权威**；先跑探测器，绝不硬编码 `C:\Program Files\...`。
- 查 `doc` 必须渐进式：`--search <keyword>` → `--class-name <Class>` → `--method-name <method>`，禁止裸跑 `doc api` 把整命名空间灌进上下文。
- 三个主力 skill 分工：`easyeda-cli`（驱动编辑器）、`easyeda-api`（查 API / 扩展开发）、`easyeda-eprj3`（无客户端离线构造与校验）；不要混用造成互相覆盖工程文件。
