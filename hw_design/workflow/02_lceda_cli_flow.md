# 02 嘉立创 EDA 专业版 CLI 流程与工程护栏

权威来源永远是**本机已安装客户端**的 `--help`、`doctor`、`doc api` 与 `doc format`；本文件和 `skills/` 里的说明都可能滞后。

## 0. 环境与探测器

- 客户端：**嘉立创 EDA 专业版 V4.1.70+ 桌面版**（浏览器版无 CLI）。已备好官方 V4.1.140 Windows x64 安装包：`hw_design/installer/lceda-pro-windows-x64-4.1.140.exe`；官方下载页 `https://lceda.cn/page/download`，激活文件 `https://lceda.cn/page/desktop-client-activation`，安装说明 `https://prodocs.lceda.cn/cn/faq/client/index.html`。
- 工作模式：**半离线 + 本地 `.eprj3` 工程**（无需登录，但选料查库需联网）。
- 先运行 skill 自带探测器（只读，不启动/关闭编辑器）：

```bash
bash hw_design/skills/easyeda-cli-skill/scripts/detect-easyeda-cli.sh --text --doctor
```

返回 `ok: true` 后再看 `distribution`：`lceda-pro`（大陆版）或 `easyeda-pro`（国际版），API 与工程格式相同，命令名按检测结果替换。确认 `doctor` 中 `connected: true`。

> **本机（2026-12-26）实测补充**：客户端为 `4.1.140.8cc86230`，装在 `D:\Program Files\lceda-pro\`，而探测器默认只扫 `%ProgramFiles%`（C 盘），已通过 `C:\Users\a\bin\lceda-pro` shim 加入 PATH 后探测通过、`doctor` 显示 `connected: true`；客户端数据根为 `E:\UserData\a\Personal\LCEDA-Pro\`（`HALF_OFFLINE`）。完整环境快照与交接边界见 `09_preflight_handoff.md`。

也可直接作为 MCP 服务接入：

```bash
lceda-pro --mcp stdio
# 或远程/浏览器端：lceda-pro --mcp http --port 3030 --token <token> --host 127.0.0.1
```

> 外部访问 `--mcp http` 必须设置 token；CLI 默认放开全部本地文件权限，**务必限定独立工程目录**，不要在 Documents 等个人目录根目录运行。

## 1. 七步闭环

1. **探测与建工程**：`--help` → `doctor` → `open`（或 `--headless true`）拿 `sessionId`。文档操作前必须 `DMT_EditorControl.openDocument()` 并等待 `waitForDocumentReady()`。
2. **规格冻结**：保存模块电路设计表、MCU 引脚表、设计 BOM、**逐物理引脚连接表**。绘图前逐脚核对电源、地、信号、NC。
3. **选料**：按准确立创商城 C 号查询当日库存，记录查询时间、可用数量、单板用量；指定料缺货如实记录，不私自换料。每个 C 号使用自带、未修改的官方符号与封装。
4. **原理图绘制**：用 `SCH_SourcePrimitiveComponent / Wire / Attribute` 减少重绘；无端点吸附，需用 `SCH_SourcePin.getGeometry()` 读真实引脚坐标。同页普通信号用连续实体导线，跨页用同名标签。**原生网表与冻结逐脚表比对通过后才进 PCB**。
5. **ERC + 强模型审板**：ERC 必须 0 错；人工/强模型检查 VCAP、去耦、BOOT、复位、晶振负载电容、ESD、音频与 RF 接地。
6. **PCB 布局与布线**：`pcb_Document.importChanges(undefined, true)` 导入变更；按功能区聚合布局，关键器件位置人工锁定；低速板直接 `pcb_Document.startAutoRouting({ optimization: 2 })` 配合 `engineConfig` 设置层方向与网络类线宽，轮询 `getAutoJobStatus()` 至 `completed`。
7. **读回与交付**：重铺铜 → 保存 → 关闭会话 → **用独立后台会话重开** → 核查原生 DRC、飞线、装配面、铜连通性、孤铜与地网指定连接 → 打包 ZIP 并在新目录解压重开验证 → 导出 Gerber / BOM / 贴片坐标。

## 2. 硬性护栏（所有参赛 AI 必须遵守）

| 规则 | 原因 |
|---|---|
| **不要让 AI 直接读写 `.eprj3` 磁盘源文件并与编辑器并发** | 编辑器双向同步，并发写盘会损坏工程；优先通过扩展 API |
| **渐进式查文档**：`--search` → `doc api --search` → `--class-name` → `--method-name` | 裸 `doc api` 会倾泻整个命名空间、耗尽上下文 |
| **每次调用检查顶层 `ok`；`invoke` 还要检查 `value`** | `ok: true` 只表示脚本执行成功，不代表业务成功 |
| **错误码驱动重试**：按 `error.code` 处理；`REQUEST_TIMEOUT` 先查会话与文件状态再重试 | 避免重复执行造成重复图元 |
| **大脚本用 `--code-file`** | Windows `--code` 约 32 KB 限制，易触发 `ENAMETOOLONG` |
| **路径统一用正斜杠 `C:/Users/...`，工程路径纯 ASCII 无空格** | 反斜杠在终端/JSON 中易被错误转义 |
| **DRC 通过 ≠ 电路正确** | 实测存在原理图地脚悬空、PCB 却接对而 DRC 0 错的案例；必须看 ERC 与 schematic parity |
| **最终工程审查归工程师** | 电气正确性、机构配合、散热裕量、可采购性均需签核 |

## 3. CLI 能力边界

- **不支持** SPICE 仿真、电磁/热仿真、3D 光线追踪渲染导出；需导出到外部工具（如 ngspice、KiCad/PI 工具）。
- `@alpha` 的 PCB / DMT Source 类接口需在本机客户端确认后再用。
- 单次调用默认 60 s，`--timeout` 最长 24 h；超时后已启动的代码可能仍在运行。
- 会话关闭用 `--destroy`；卡死时可先输入"继续"，无效再关闭重开。

## 4. 故障速查

| 现象 | 处理 |
|---|---|
| `doctor` 返回 `connected: false` | 启动 EasyEDA Pro 或执行 `lceda-pro open` |
| `exit by single instance lock` | 关闭已打开的 EasyEDA Pro 窗口与残留进程后重试 |
| PowerShell 输出空字符串 | 用 `\| Out-String`、`Start-Process -Wait` 或 Bash |
| 找不到元件 | 检查联网与零件库；半离线模式仍需网络选料 |
