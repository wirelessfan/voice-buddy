# voice-buddy — AI Agent 协作总纲

> 本文件是仓库级契约，适用于在本仓库工作的所有 AI Agent（Codex / CodeBuddy / ZCode / WorkBuddy 等）与人类协作者。子目录另有 `AGENTS.md` 时，以子目录规则为准。

## 1. 项目定位

**voice-buddy** 是一个软硬件一体化、端云一体的低成本玩具「语音伴侣」平台：

- 形态：可嵌入玩具的 WiFi + Audio SoC 模块，能与孩子分享情感、探索未知、记住对话（长期记忆），成为孩子的小帮手。
- 能力：联网、语音采集与识别、与云端大模型交互对话；云端入口部署在自有 VPS，对接阿里云百炼 Token Plan，未来可扩展豆包、WorkBuddy 等模型。
- 策略：**硬件初期用 XR872/XR872AT 打通关键技术，后期可切换更高性价比平台**；软件初期参考 xradio-skylark-sdk 与 xiao-zhi，但不绑定单一芯片或框架。
- 最终目标：软硬件协同、端云一体的模块化平台，借助 AI 开发，并通过 GitHub CI 做回归与长期维护。

产品与技术需求的唯一权威来源是 `products/目标.txt`；SDK 分层约定见 `sdk/readme.txt`。改动前先读这两份文件。

## 2. 仓库地图

```
voice-buddy/
├── AGENTS.md                 # 本文件：总纲、边界与协作契约
├── .gitignore                # 忽略 hw_design/installer/ 等
├── products/
│   ├── AGENTS.md             # 平台产品目录规范
│   ├── 目标.txt              # 产品与技术宪法（先读）
│   ├── skills/               # 自研软件 Skill（AI 开发规范，见 skills/README.md）
│   ├── xr-buddy/             # 首选验证平台：XR872/XR872AT
│   ├── esp-buddy/            # ESP 系列移植
│   ├── bk-buddy/             # 博通集成/BK 系列移植
│   ├── linux-buddy/          # Linux 平台（含开发/仿真/网关侧）
│   └── win-buddy/            # Windows 平台（工具/仿真）
├── sdk/                      # 设备无关公共层，见 sdk/AGENTS.md
│   ├── AGENTS.md
│   └── readme.txt            # OSAL / WiFi / voice 抽象约定
└── hw_design/                # 硬件设计比赛包（与软件解耦）
    ├── workflow/README.md    # 硬件流程入口，先读它
    ├── skills/               # 嘉立创官方/社区 EDA Skill（第三方，勿混入自研 skill）
    ├── XR872_offical/        # XR872 官方资料与参考原理图
    ├── installer/            # 客户端安装包（不入库）
    └── contest/              # 各 AI 硬件参赛产物
```

**层级职责**：`sdk/` 只放与设备无关的公共抽象；`products/<platform>-buddy/` 放平台移植与产品应用；`hw_design/` 只管原理图/PCB 与硬件交付物，不放固件代码。

## 3. 技术宪法（不可违背）

1. **精简 C，不用 C++ 框架**。公共能力下沉到 `sdk/`，后续以 JerryScript 作为脚本扩展点。
2. **OSAL 优先**：底层能力统一经 OSAL 抽象；第一步完成 FreeRTOS → OSAL 对接。
3. **统一抽象，先以 xradio 为基准**：WiFi/lwIP、voice/AEC 先按 xradio 的接口形态定义抽象，再逐步泛化到 ESP/BK/Linux/Win。
4. **轻量面向对象**：用 C 实现结构体 + 函数表的对象复用；平台差异通过 **register + callback** 解耦，禁止 `#ifdef` 把平台逻辑铺满公共代码。
5. **编码风格**：开销轻、框架清晰、注释完整；不过度保护、不堆大量静态变量；风格统一（见 skill `voice-buddy-c-style`）。
6. **必备能力**：OTA 升级、低功耗特性、长期记忆与端云安全通信。
7. **自动化回归**：所有改动应能在 GitHub CI 中编译/检查/回归。

## 4. AI 协作规则

- **先读后写**：进入任务前按序阅读 `AGENTS.md` → `products/目标.txt` → `sdk/readme.txt` → 相关子目录 `AGENTS.md` → 对应 skill。
- **先契约后实现**：新增平台/模块时，先定义 `sdk/` 的接口头与回调注册契约，再写平台实现，最后写产品应用。
- **平台边界**：公共代码不得直接包含芯片头文件、寄存器操作或平台特定宏；平台代码不得复制公共逻辑。
- **外部资料**：`https://gitee.com/wukongyishuihan/xradio-skylark-sdk`（技术打通参考）、`https://gitee.com/henry121/xiao-zhi`（框架学习）、`E:\code\bw_sdk_0908\mifi-nat`（VPS 网关参考）**仅作参考**，可借鉴设计但不要把外部仓库整体拷入或硬编码本机路径；抽象接口应落在 `sdk/` 与 `products/` 内。
- **硬件边界**：不要直接读写 `hw_design/` 下的 `.eprj3` 源文件与编辑器并发；硬件相关改动遵循 `hw_design/workflow/` 的七步流程与护栏。
- **硬件布局门禁（布局不验收不布线）**：PCB 设计必须实行「布局冻结验收 → 再布线」两阶段硬门禁。布局阶段须先满足**板面紧凑度**（杜绝大面积无效留白）、**核心拓扑关系**（SoC 与 Flash、RF、时钟、电源、音频按芯片四边引脚朝向紧贴聚合）及**阻容外设就近原则**（去耦电容、串阻、滤波与上下拉紧贴对应引脚/外设），并通过布局 DRC（0 占位/丝印/孔边距冲突）+ 飞线拓扑图/3D 渲染人工看图验收；**布局未验收前，严禁进入布线阶段**。
- **验证优先**：每次改动给出可复现的编译/测试/CI 命令与结果；无法验证的（如带机功耗、真实云端延迟、样机音频质量）必须标注「待样机验证」，不得虚报通过。
- **不擅自扩大范围**：不修改 `products/目标.txt` 作为达成手段；需求有歧义时先向用户确认。

## 5. 技能使用

自研软件 skill 位于 `products/skills/`，遵循 Agent Skills 标准（`SKILL.md` + `name`/`description` frontmatter）。清单与导入方式见 `products/skills/README.md`。硬件 EDA skill 独立位于 `hw_design/skills/`，两套 skill 不得混用或互相覆盖。
