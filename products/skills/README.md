# 软件 Skill 清单与导入

本目录是 **voice-buddy 自研软件 skill**，遵循 Agent Skills 标准（`SKILL.md` + YAML frontmatter `name` / `description`）。与 `hw_design/skills/`（第三方嘉立创 EDA skill）严格分离，按工作场景切换启用，避免一次注入过多元数据。

## 清单

| 目录 / `name` | 用途 | 主要作用范围 |
|---|---|---|
| `voice-buddy-c-style` | 精简 C、轻量 OOP、register+cb、禁静态变量堆积与完整注释 | `sdk/`、`products/*` |
| `voice-buddy-osal-port` | FreeRTOS→OSAL、WiFi/lwIP 与 voice/AEC（以 xradio 为基准）抽象、新平台移植 | `sdk/`、`products/*/port/` |
| `voice-buddy-cloud` | VPS 网关、百炼 Token Plan、端云协议、长期记忆、多模型切换 | `sdk/cloud/`、`products/linux-buddy/` |
| `voice-buddy-ota-lowpower` | OTA 签名/双分区/回滚/断点续传与低功耗状态机 | `sdk/ota/`、`sdk/pm/`、`port/` |
| `voice-buddy-ci` | GitHub CI 编译矩阵、静态检查、资源预算、协议与硬件在环分层 | `.github/workflows/`、`tools/` |

## 各 Agent 的导入路径

| 工具 | 用户级目录 | 项目级目录 | 调用 |
|---|---|---|---|
| Codex CLI | `~/.codex/skills/<name>/SKILL.md` | `.agents/skills/<name>/SKILL.md` | 自动触发 / `$<name>` |
| CodeBuddy | `~/.codebuddy/skills/<name>/SKILL.md` | `.codebuddy/skills/<name>/SKILL.md` | 自动触发 / `/<name>`；设置页可导入 |
| ZCode（zcode.z.ai） | `~/.zcode/skills/<name>/SKILL.md` | 项目设置中启用 | `$<name>`；设置→技能→导入可扫描已有目录 |

### 一键导入软件 skill（Git Bash）

```bash
SRC=/e/code/aec/voice-buddy/products/skills
for T in ~/.codex/skills ~/.codebuddy/skills ~/.zcode/skills; do
  mkdir -p "$T"
  for S in voice-buddy-c-style voice-buddy-osal-port voice-buddy-cloud voice-buddy-ota-lowpower voice-buddy-ci; do
    rm -rf "$T/$S" && cp -r "$SRC/$S" "$T/$S"
  done
done
```

### 一键导入软件 skill（PowerShell）

```powershell
$src = "E:\code\aec\voice-buddy\products\skills"
$targets = @("$env:USERPROFILE\.codex\skills", "$env:USERPROFILE\.codebuddy\skills", "$env:USERPROFILE\.zcode\skills")
foreach ($t in $targets) {
  New-Item -ItemType Directory -Force -Path $t | Out-Null
  foreach ($s in @("voice-buddy-c-style","voice-buddy-osal-port","voice-buddy-cloud","voice-buddy-ota-lowpower","voice-buddy-ci")) {
    $dst = Join-Path $t $s
    if (Test-Path $dst) { Remove-Item -Recurse -Force $dst }
    Copy-Item -Recurse (Join-Path $src $s) $dst
  }
}
```

## 使用约定

- 软件开发时启用本目录 5 项 + 根 `AGENTS.md`、`sdk/AGENTS.md`、`products/AGENTS.md`。
- 硬件设计/AI 比赛时切换到 `hw_design/skills/` 中的 `easyeda-cli`、`easyeda-api`、`easyeda-eprj3`（导入方式见 `hw_design/workflow/03_skills_and_install.md`）。
- 修改本目录 skill 后同步到各工具目录，并发送 `/reload` 生效；项目级优先于用户级副本。
