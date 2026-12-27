# Voice Buddy XR872AT EVT V2 — KiCad 10 单一真源硬件工程

> **定位**：纯净 EVT 音频与射频硬件验证板（75.0 × 55.0 mm，4 层 `JLC04161H-3313`），以 **KiCad 10.0.9** 为唯一设计真源（Single Source of Truth），全面关闭前序 V1 复盘（`hw_design/reviews/01_xr872_evt_astra.md`）中的 **5 项 P0 缺陷与 5 项 P1 缺陷**，并对齐 `products/xr-buddy` 软硬件引脚契约。
>
> **放行状态**：**`REVIEW_ONLY / NOT_RELEASED_FOR_FABRICATION`**（静态电气、DRC/ERC、243 引脚一致性、几何指标与自包含 ZIP 重开全部通过；但**尚未放行量产**，仍需嘉立创叠层/阻抗 EQ、客供 XR872AT 批次核查以及 EVT 首板实测验证，见 `release_status.json`）。

---

## 1. 设计亮点与 V2 关键闭环

| 维度 | V2 硬性实现（KiCad 10 实测已验收） |
|---|---|
| **主控与热焊盘（P0-01）** | 自建 `XR872AT_QFN-52-1EP_6x6mm_P0.4mm_EP4.5x4.5mm`：52 脚 `0.20×0.77 mm`，EP `4.50×4.50 mm`，内置 **4×4（16 个）`0.20/0.45 mm` GND 散热过孔**与内缩分格钢网开窗。 |
| **供电与去耦（P0-02）** | 外部限流稳压 `3.6–4.2 V`（`J1`，禁 5 V USB）→ 单向 TVS `SMBJ5.0A`（`D3`/`C357965`，浪涌/ESD 保护）→ `0 Ω` 电流跳线 `R1` → `VBAT` 主干 **`0.55–0.60 mm`** + **L3 `VBAT` 电源区**；`FB1` 升级为 Murata `120 Ω@100 MHz / 2 A`（`C14709`）隔离功放 `U3`；`VDDIO_3V3`/`VDD_ANA_1V8` 主干 **`0.42 mm`**；全引脚就近 `1 µF`/`470 nF` 去耦 + `TP1..TP12` 完整测点。 |
| **参考地与晶振（P0-03）** | **L2（`In1.Cu`）100% 无切缝连续 `GND` 平面**（`0` 条信号线），音频角独立 `AGND` 岛经 `R2`（`0 Ω`）单点桥接 `GND`；L3（`In2.Cu`）`0` 条信号线；40 MHz 晶振 `Y1` 紧贴 `U1` Pin 1/2 且 `XTAL1`/`XTAL2` 100% 顶层走线并包地。 |
| **模拟音频与二阶 AEC（P0-04）** | `MIC_P/N`、`LINE_PHYS21/22` 主路径及二阶差分 AEC LPF（`510 Ω` + `10 nF` 回主 `GND` + `1 µF` + `10 kΩ` + 差分 `2 kΩ∥2.2 nF` + `100 nF`）全程 **100% 顶层（`F.Cu`）走线**；默认 `R20/R21` FIT，`R22/R23` DNP 保留极性互换位；`PAM8302A` `0.45 mm` BTL 功放输出 `J5`（严禁接地）。 |
| **2.4 GHz RF 与叠层（P0-05）** | 显式配置嘉立创 4 层 **`JLC04161H-3313`** 叠层（`0.0994 mm` 3313 PP, `εr=4.05`），`RF_SOC`/`RF_PORT` `0.20 mm` `F.Cu`-only 直连 Pi 匹配（`C15/R9/C16`）→ Hirose `U.FL`（`J3`），**L3 RF 下方规则区挖空**并包地过孔围栏；精确阻抗待嘉立创 EQ 确认。 |
| **Flash / 启动恢复与引脚纠偏（P1-01~05）** | `U2`（`W25Q64JVSSIQ` / `C179171`，官方白名单）距 `U1` 中心 `15.69 mm`；本地启动恢复座 `J2` 距 `U2` `14.01 mm`（消除 V1 63–69 mm QSPI 支线）；**`PA23`（Pin 27）硬定 `10 kΩ` 下拉（`TEST_PD`）**；**`AMP_EN` 移至 `PA15`（Pin 43）** + `100 kΩ` 下拉；UART0/SWD 共用 `PB00/PB01`（`J6`）。 |

---

## 2. 目录结构

```text
hw_design/glm_design/
├── README.md                                 # 本文件：工程总览与复现入口
├── report.md                                 # 一页评审摘要、11 维质量自评、P0/P1 证据、固件修改项与待样机验证矩阵
├── bringup.md                                # EVT 首板带电上电、测点电压、Flash 恢复与音射频排查手册
├── mechanical.md                             # 75x55mm 外形、4xM3 孔位、3xMark 点、RF/声学结构约束
├── manufacturing.md                          # JLC04161H-3313 叠层、嘉立创 Gerber/BOM/CPL 与 PROD 裁剪说明
├── release_status.json                       # 机器可读放行门禁状态（REVIEW_ONLY）
├── manifest.json                             # 全产物清单与 SHA-256 校验值
├── design/voice-buddy-xr872-v2/              # KiCad 10.0.9 唯一设计真源（4+1 页原理图、4 层 PCB、自建库）
├── work/
│   ├── design_tables/                        # 冻结设计表（pin_assignments / physical_connections / power_tree / checklist / layout_plan）
│   ├── bom/                                  # 含真实立创 C 号与库存快照的 BOM / CPL / PROD 裁剪表
│   ├── scripts/                              # 可重复一键构建、铺铜、导出、渲染与 6 项门禁脚本
│   └── checks/                               # ERC/DRC 报告、243 引脚一致性、几何指标、kicad-happy 复核与 ZIP 重开记录
└── output/
    ├── voice-buddy-xr872-v2-kicad.zip        # 自包含可独立打开的 KiCad 工程包（内嵌全部引用符号与封装库）
    ├── fab_review/                           # 评审用制造包（gerbers.zip、bom_jlcpcb.csv、cpl_jlcpcb.csv、NOT_RELEASED.txt）
    └── review/                               # 5 页原理图 PDF/PNG、4 层铜层复合图、顶/底 3D 渲染与功能分区布局图
```

---

## 3. 一键复现与验证命令

所有脚本均在 Windows Git Bash + KiCad 10.0.9 环境下可重复执行：

```bash
# 1. 由冻结单一规格生成设计表、BOM、自建符号/封装库与 5 页层次原理图
"/c/Python313/python.exe" hw_design/glm_design/work/scripts/gen_spec_and_libs.py
"/c/Python313/python.exe" hw_design/glm_design/work/scripts/gen_schematic.py

# 2. 生成 4 层 PCB、执行迭代布线与 KiCad 原生 4 层铺铜
"/c/Users/a/AppData/Local/Programs/KiCad/10.0/bin/python.exe" hw_design/glm_design/work/scripts/build_pcb.py

# 3. 导出嘉立创 Gerber/Drill/BOM/CPL、5 页原理图 PDF/PNG、3D 渲染、4 层铜层图与自包含 KiCad ZIP
"/c/Python313/python.exe" hw_design/glm_design/work/scripts/export_and_render.py

# 4. 执行全量 6 项门禁（ERC / DRC --schematic-parity / 243 引脚一致性 / P0-P1 几何指标 / kicad-happy / 独立目录 ZIP 重开）
"/c/Python313/python.exe" hw_design/glm_design/work/scripts/verify_all.py
```

---

## 4. 当前已验证结果快照

| 门禁项 | 命令/来源 | 实测结果 | 状态 |
|---|---|---|---|
| 原生 KiCad 10 ERC | `kicad-cli sch erc --severity-all --exit-code-violations` | `0` Errors, `0` Warnings | **PASS** |
| 原生 KiCad 10 DRC + 原理图一致性 | `kicad-cli pcb drc --schematic-parity --severity-all --exit-code-violations` | `0` Violations, `0` Unconnected, `0` Parity Errors | **PASS** |
| 三方逐物理引脚网表一致性 | `work/scripts/verify_all.py`（CSV vs `schematic.net` vs `pcbnew`） | `243/243` 电气引脚 + `7` 机械/Mark，`0` 差异 | **PASS** |
| P0/P1 几何与叠层硬性指标 | `work/checks/metrics_report.json` | EP `4×4=16` 孔、L2/L3 `0` 信号线、MIC/AEC 顶层、RF 3313+避空 | **PASS** |
| 制造包完整性检查 | `work/checks/zip_reopen_report.json` | `gerbers.zip` 14 文件非空、BOM 43 项全含 C 号、CPL 72 贴装位 | **PASS** |
| 独立临时目录自包含 ZIP 重开 | `output/voice-buddy-xr872-v2-kicad.zip` 解压重跑 ERC+DRC | ERC `rc=0`, DRC `--schematic-parity` `rc=0` | **PASS** |
| 第三方 `kicad-happy` 交叉审计 | `work/checks/kicad_happy_audit.json` | PCB `0` Error（21 项 `0.15 mm` 信号线宽提示 + 1 项测点覆盖率提示）；原理图 2 项外部资料路径/MPN 属性提示见 `report.md` 处置 | **RECORDED** |
| 嘉立创 EQ / 首板实测 | 温升、噪声底、AEC ERLE、双讲打断、RF 实测、续航、OTA 恢复 | 尚未打样 | **待样机验证** |
