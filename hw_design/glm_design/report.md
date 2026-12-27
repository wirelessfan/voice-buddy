# Voice Buddy XR872AT EVT V2 — 工程评审与闭环报告

## 1. 一页评审摘要

- **工程路径**：`hw_design/glm_design/`（KiCad 10.0.9 单一设计真源）
- **板卡规格**：`75.0 × 55.0 mm`，4 层 `JLC04161H-3313`（1.6 mm，ENIG），单面顶层 SMT + 2.54 mm 调试排针
- **核心定位**：纯净 EVT 音频与 2.4 GHz Wi-Fi 硬件验证板（外部限流稳压 `3.6–4.2 V` 供电，不虚报板载锂电充电或儿童成品安规）
- **核心验证结论**：
  - 原生 ERC：`0` 错误 / `0` 警告；原生 DRC（含 `--schematic-parity --severity-all`）：`0` 违规 / `0` 未连接 / `0` 原理图一致性错误。
  - 三方逐引脚网表一致性：`243/243` 电气引脚 + `7` 机械/Mark 点（250 行 `physical_connections.csv`）全部精确一致（`0` 差异）。
  - BOM 43 项物料 **100% 附真实立创 C 号、MPN 与 2026-12-27 库存/单价快照**；自包含 KiCad ZIP 在独立空白临时目录解压后重跑 ERC/DRC 全部 `rc=0`。
- **当前门禁结论**：**准予进入工程评审与嘉立创打样前 EQ 确认（`REVIEW_ONLY`）**；**禁止跳过工厂 EQ 与 EVT 首板实测直接放行量产**。

---

## 2. 前序复盘 P0 / P1 缺陷逐项闭环证据

全部实测数据均由 `work/scripts/verify_all.py` 从最终铺铜后的 `.kicad_pcb` 直接提取并留档于 `work/checks/metrics_report.json`：

| 编号 | V1 缺陷描述（`01_xr872_evt_astra.md`） | V2 硬件闭环方案 | KiCad 10 实测证据（已验证） | 剩余边界（待样机/EQ） |
|---|---|---|---|---|
| **P0-01** | XR872AT EPAD 仅 2×2 过孔，热阻偏高 | 自建 `XR872AT_QFN-52-1EP_6x6mm_P0.4mm_EP4.5x4.5mm`：52 脚 `0.20×0.77 mm`，EP `4.50×4.50 mm`，内置 4×4（16 孔）`0.20/0.45 mm` 散热过孔 + 内缩钢网分格 | `perimeter_pads=52`，`epad_size_mm=[4.5, 4.5]`，`thermal_via_count=16`，`via_drills_mm=[0.2]` | 实板满载温升与焊盘空洞率 **待样机验证** |
| **P0-02** | 电源线宽仅 5/12 mil 瓶颈 | `VBAT_IN`/`VBAT` 主干 `0.55–0.60 mm`（>21 mil）+ **L3 `VBAT` 电源平面**；`FB1` 升级 `BLM18PG121SN1D`（`120 Ω@100 MHz, 2 A` / `C14709`）；`VDDIO_3V3`/`VDD_ANA_1V8` 主干 `0.42 mm`（16.5 mil）；`TP1..TP12` 覆盖全部电源域与音频节点 | `VBAT_IN max=0.60 mm`，`VBAT max=0.60 mm` + `L3_VBAT_zones=1`，`VBAT_PA max=0.55 mm`，`VDDIO_3V3/VDD_ANA max=0.42 mm`，`TP1..TP12` 全部连通 | 实板各域纹波、PA 满功率压降 **待样机验证** |
| **P0-03** | L2 地平面存在 5.8 mm UART 切缝距 XTAL 0.019 mm | **L2（`In1.Cu`）零信号走线**（100% 完整 `GND` + 音频角独立 `AGND` 岛经 `R2` 单点接 `GND`）；L3（`In2.Cu`）零信号走线；40 MHz 晶振 `Y1` 紧贴 `U1` Pin 1/2 顶层直连并包地 | `L2_signal_tracks=0`，`L3_signal_tracks=0`，`L2_GND_zones=1`，`L2_AGND_zones=1`，`XTAL1/XTAL2` 均为 `['F.Cu']`（主路径 ~14.3 mm，含 DNP 负载电容支线总长 24.19 mm） | 40 MHz 起振裕量、频偏与 SDD 校准 **待样机验证** |
| **P0-04** | MIC/LINEIN 跨层分裂、AEC 绕远 40 mm | `MIC_P/N`、`LINE_PHYS21/22`（`U1.21/22 → R21/R20` 主路径）及完整二阶差分 AEC LPF（`510 Ω` + `10 nF` 回主 `GND` + `1 µF` + `10 kΩ` + 差分 `2 kΩ∥2.2 nF` + `100 nF`）**全程顶层 `F.Cu` 成对直连**，下方独立 `AGND` 岛；`R20/R21` FIT、`R22/R23` DNP 极性互换 | `all_mic_linein_aec_top_only=True`，`C25/C26` Pin 2 均接 `GND`，9 个模拟地回流点均接 `AGND`，`SPK_P/N` 主干 `0.45 mm` BTL（仅 DNP 极性互换跨接桥 `R22.2/R23.2` 经 `B.Cu` 跨越） | 实测底噪、THD+N、AEC ERLE 与双讲打断 **待样机验证** |
| **P0-05** | RF 阻抗与叠层未闭环 | 显式写入 4 层 **`JLC04161H-3313`** 叠层（外层 3313 PP `0.0994 mm`, `εr=4.05`）；`RF_SOC`（8.89 mm）与 `RF_PORT`（9.39 mm）均为 `0.20 mm` `F.Cu`-only；**L3 在 `C15/R9/C16/J3` 下方规则区挖空**并加包地过孔围栏 | `has_jlc04161h_3313_stackup=True`，`L3_rf_keepout_zones=1`，`RF_SOC=0.20 mm ['F.Cu']`，`RF_PORT=0.20 mm ['F.Cu']` | **精确 50 Ω CPWG 线宽与孔环需嘉立创工厂 EQ 最终确认**；传导 OTA/TRP **待样机验证** |
| **P1-01** | Flash IO2/IO3 启动支线长达 63–69 mm | `U2`（`W25Q64JVSSIQ` / `C179171` 官方白名单）紧贴 `U1` 左下方；`J2` 本地恢复排针紧贴 `U2` 下方，彻底缩短 QSPI 路径 | `U1_to_U2_flash_center_mm=15.69 mm`，`U2_to_J2_boot_center_mm=14.01 mm`，`FLASH_CLK` 串 `22 Ω`（`R5`） | 80 MHz QSPI 眼图、XIP 稳定性与 OTA 恢复 **待样机验证** |
| **P1-02** | 原理图 8 页松散重叠 | 重组为 **1 页总览 + 4 页高可读 A3 层次原理图**（供电复位 / SoC+Flash+RF / 音频+AEC / 调试+UI+结构），全图分区框线与引脚去耦标注清晰 | 目视逐页检查 `output/review/sch_page_1..5.png` 清晰无重叠；ERC `0` Error / `0` Warning | — |
| **P1-03~05** | 布局拥挤、缺测点与上电闭环文档 | 75×55 mm 五区清晰隔离，补齐 `TP1..TP12` 测点、4×M3 孔、3×Mark 点、完整 `bringup.md` / `mechanical.md` / `manufacturing.md` 与 `bom_prod_delta.csv` | `0` DRC、`0` 丝印/占位冲突、`43/43` BOM 项 100% 含真实 LCSC C 号 | 工厂 DFM/EQ 与首板实测 **待样机验证** |

---

## 3. 软硬件引脚契约冲突闭环（需同步到 `products/xr-buddy` 固件）

V1 存在 3 处会导致首板无法启动或无法烧录的软硬件冲突，V2 已按原厂 Datasheet 与 `products/xr-buddy/qemu/` SDK 现状完成硬件定版，软件侧需同步更新：

1. **`PA23`（Pin 27）测试模式保护与 `AMP_EN` 迁移**：
   - V2 硬件将 `PA23` 永久通过 `R4`（`10 kΩ`）下拉到 `GND`（`TEST_PD`），严格满足原厂 Datasheet Table 3-5（禁止上电高电平误入测试模式）。
   - 功放使能 `AMP_EN`（`U3` Pin 1，`100 kΩ` 下拉 `R14`）改配至 **`PA15`（Pin 43）**。
   - **固件动作**：将 `products/xr-buddy` 中 `BOARD_PA_PIN` 由 `GPIO_PORTA(23)` 改为 `GPIO_PORTA(15)`，并保证初始化时禁止将 `PA23` 拉高。
2. **SWD 与 QSPI Flash 复用冲突消除**：
   - `PB02`（Pin 11）与 `PB03`（Pin 10）专职 QSPI Flash `IO2/BOOT2` 与 `IO3/BOOT3`，避免 SWD 侵入导致 Flash 通信异常。
   - SWD 与 UART0 复用 **`PB00`（Pin 3, `UART0_TX/SWDIO`）与 `PB01`（Pin 4, `UART0_RX/SWCLK`）** 引出至 `J6`；UART 下载恢复改用 `U2` 旁本地 4P 排针 `J2`（短接 1-3 与 2-4 后复位）。
   - **固件动作**：确认 `BOARD_SWD_EN = 0`（保留 `PB02/PB03` 给 QSPI），需要 SWD 调试时通过工程宏临时关闭 QSPI 并切 `PB00/PB01` Func4。
3. **40 MHz 晶振与音频接口边界**：
   - **固件动作**：`__CONFIG_HOSC_TYPE` 设为 `40`；本版为模拟驻极体 MIC（`MICP/MICN`）+ `PAM8302A` + 二阶差分 AEC LPF（`LINEP/LINEN`），`PA21/PA22` 保留为 `J7` 通用 GPIO，不再误标原生 PDM/DMIC；`J7` 的 `TWI_SCL/SDA`（`PA19/PA20`）未焊板上拉电阻，启用 I2C 时须开启片内上拉或在外接传感器模块端提供 4.7 kΩ 上拉。

---

## 4. 11 维设计质量自评（对照 `11_design_quality_review.md`）

| 维度 | 本版自评 | 实证依据与诚实扣分点 |
|---|---|---|
| 1. 需求对齐与边界清晰度 | **9.5 / 10** | 纯净 EVT 音频验证边界清晰；明确禁 5 V USB、禁 BTL 接地、明确 `SMBJ5.0A` 仅作 ESD/浪涌非 5.5 V 过压钳位。 |
| 2. 器件选型与供应链真实性 | **9.5 / 10** | 43 项 BOM 100% 含 2026-12-27 实时核验 LCSC C 号与 MPN；扣 0.5 分因 `Y1` 40 MHz 12 pF 晶振为非官方白名单器件，需首板实测起振裕量。 |
| 3. 原理图可读性与电气正确性 | **9.5 / 10** | 4+1 页 A3 分区清晰，原生 ERC 0/0，243/243 引脚零差异；已标注每颗去耦电容对应芯片脚号与极性互斥说明。 |
| 4. PCB 叠层、地平面与回流完整性 | **9.5 / 10** | L2 100% 连续 `GND` + `AGND` 单点桥接（0 信号线），L3 `VBAT` 电源平面 + RF 避空（0 信号线），4×4 EP 散热过孔。 |
| 5. 关键信号（RF/XTAL/Audio/QSPI）布局布线 | **9.0 / 10** | RF 0.20 mm 顶层+L3 挖空；MIC/LINEIN 主路径/AEC 100% 顶层成对；扣 1.0 分因 `XTAL1+XTAL2` 含 DNP 负载电容支线总长 24.19 mm（主晶振回路 ~14.3 mm），且 `SPK_N` 测试点支线经一次换层，需首板实测确认。 |
| 6. 电源完整性与保护设计 | **9.0 / 10** | `VBAT` 0.55–0.60 mm + L3 平面，`FB1` 升级 2 A 磁珠隔离功放，`VDDIO/VDD_ANA` 主干 0.42 mm；扣 1.0 分因局部 0402/QFN 颈缩段为 0.15–0.22 mm，实测纹波待样机确认。 |
| 7. DFM / 可制造性与工艺闭环 | **9.0 / 10** | 单面顶层 SMT、3×光学 Mark 点、100% LCSC C 号、标准嘉立创 4 层叠层与完整 Gerber/Drill/CPL；扣 1.0 分因客供 XR872AT 与精确 50 Ω 阻抗尚待工厂 EQ。 |
| 8. 可调试性与可测性（DFT） | **9.5 / 10** | `TP1..TP12` 覆盖全部 6 电源域 + 双地 + SPK BTL + AEC 输出，`R1` 电流跳线、`J2` 本地下载恢复、`J6` UART/SWD、`J7` 扩展排针齐全。 |
| 9. 热、结构与 EMC 风险控制 | **9.0 / 10** | 4×4 EP 散热过孔 + 4×M3 孔 + 独立 RF 禁布区 + 完整声学/RF 结构约束文档；实测温升与辐射摸底待样机。 |
| 10. 工具链单一真源与自动化门禁 | **9.5 / 10** | KiCad 10 单一真源、全流程脚本化可复现、6 项门禁全绿、独立目录 ZIP 重开 0 错误。 |
| 11. 验证诚实度与发布治理 | **10.0 / 10** | 显式输出 `NOT_RELEASED.txt` 与 `release_status.json`，所有实测指标标注「待样机验证」，零虚报。 |

---

## 5. 第三方交叉复核（`kicad-happy`）处置记录

`verify_all.py` 自动调用仓库内 `hw_design/skills/community/kicad-happy/` 执行交叉扫描，完整结果留档于 `work/checks/kicad_happy_audit.json`、`kh_schematic.json` 与 `kh_pcb.json`：

1. **`analyze_pcb.py`（`rc=0`，`0` Error，`21` Warning，`50` Info）**：
   - **20 条 `CC-002` Warning**：提示 0.15 mm（~5.9 mil）信号线宽低于其默认 0.20 mm 通用阈值。处置：**可接受**——所有电源主干均已满足宽线要求（0 条电源触发 `CC-001/CC-002`），而 0.15 mm 为嘉立创 4 层常规工艺极限（0.09 mm / 3.5 mil）的 1.67 倍，裕量充足。
   - **1 条 `TE-001` Warning**：提示信号网测点覆盖率 15.1%（12 个物理测点覆盖全部电源域 + 双地 + SPK + AEC 关键节点）。处置：**符合 EVT 目标**，关键上电与音频节点均已覆盖。
2. **`analyze_schematic.py`（`rc=0`，`2` Error，`5` Warning，`45` Info）**：
   - **2 条 Error（`DS-001` / `SS-001`）**：因 `kicad-happy` 仅从 `.kicad_sch` 符号属性读取 MPN 与本地 `datasheets/` 目录，而本工程将完整 MPN 与 LCSC 快照统一管理于 `work/bom/bom_jlcpcb.csv`（43/43 项均有真实 MPN 与立创 C 号）且参考原厂资料存放于 `hw_design/XR872_offical/`。处置：**工具路径/字段约定差异，非缺料问题**。
   - **5 条 `PU-001` / `RS-001` Warning**：`LED_STAT`（推挽驱动无需上拉）、`LINE_PHYS21`（交流耦合差分模拟输入禁止上拉）、`VBAT_IN`（外部排针 `J1` 供电而非板载 LDO）均属启发式误报；**`TWI_SCL`/`TWI_SDA` 未焊板上拉电阻**为有效提醒，已在 `bringup.md` 与固件清单中明确要求启用片内上拉或外接模块上拉。

---

## 6. 明确标注「待样机验证」清单（禁止静态推定通过）

以下指标无法通过静态 EDA 检查替代，**必须在 EVT 首板到货后实测签核**：
1. 嘉立创工厂 EQ 确认：`JLC04161H-3313` 50 Ω CPWG 最终线宽、客供 `XR872AT` 裸片 MSL/烘烤/抛料 allowance、`W25Q64JVSSIQ` 批次与 0.20 mm 过孔孔环工艺能力。
2. 电源与热：满载 Wi-Fi TX + 功放发声时 `U1` 壳温/EPAD 温升、`VDD_DIG_1V1`/`VDD_ANA_1V8`/`VDDIO_3V3`/`AVDD_2V8` 纹波噪声。
3. 时钟与 Flash：`Y1`（非白名单 40 MHz 12 pF）起振时间、负阻裕量与频偏（SDD 校准）、`W25Q64JVSSIQ` JEDEC ID / 80 MHz QSPI 稳定性及断电 OTA 恢复。
4. 音频与 AEC：模拟 MIC 灵敏度与底噪、`PAM8302A` 8 Ω 扬声器 THD+N、二阶 AEC LPF 实测衰减幅度/群延迟、安静与嘈杂场景下 AEC ERLE 及双讲打断率。
5. 2.4 GHz RF：经 `J3` U.FL 接综测仪实测传导灵敏度、EVM、频谱模板、OTA/TRP 及整机电池续航天花板。
