---
name: voice-buddy-kicad-hw
description: 基于 Voice Buddy XR872AT EVT V2 实战提炼的 KiCad 10 单一真源 4 层硬件设计与验证 Skill。用于从零构建或重构高可靠 Wi-Fi+Audio SoC 硬件工程（冻结单一规格、自建 QFN/Flash 库、层次原理图、4 层叠层与 RF/模拟音频/QSPI 布线、KiCad 10 pcbnew 原生铺铜、迭代 rip-up & reroute 收敛、嘉立创制造包导出、6 项自动化门禁与诚实放行边界）。
---

# voice-buddy-kicad-hw — KiCad 10 单一真源 4 层硬件设计实战规范

当在 `hw_design/` 中使用 **KiCad 10** 作为单一设计真源（Single Source of Truth）开展新板设计、旧板重构（如从嘉立创 V1 迁移/纠偏）或硬件评审时启用本 skill。所有条款均来自 `hw_design/glm_design/`（XR872AT EVT V2）从 0 到 1 的实测工程闭环。

详细 KiCad 10 API / 封装坐标 / 算法避坑速查见 [references/kicad10_pitfalls.md](references/kicad10_pitfalls.md)。

---

## 1. 单一真源与确定性流水线（禁止手工散改）

永远用**一份冻结的 `design_spec.py`**驱动全部下游产物，避免原理图、PCB、BOM、CPL 与文档互相漂移：

```text
design_spec.py（唯一真源：引脚/网络/BOM 含实测 LCSC C#/叠层/坐标规则）
  ├── gen_spec_and_libs.py  ──► work/design_tables/*.csv + work/bom/*.csv + libs/glm_*.kicad_sym / .pretty
  ├── gen_schematic.py      ──► design/<proj>/<proj>.kicad_sch（顶层总览 + 分区 A3 子页）+ ERC 0/0
  ├── build_pcb.py          ──► 读 canonical schematic.net → 4 层布局/布线 → Save + Reload + ZONE_FILLER → DRC 0/0/0
  ├── export_and_render.py  ──► Gerber/Drill/BOM/CPL + 5 页 PDF/PNG + 3D + 4 层铜层图 + 自包含 KiCad ZIP
  └── verify_all.py         ──► 6 项强制门禁 + kicad-happy 交叉复核 + 独立空白临时目录 ZIP 重开验证
```

**目录边界**：
- `design/<proj>/`：KiCad 10 唯一设计真源（含 `sym-lib-table` / `fp-lib-table` 与 `${KIPRJMOD}/libs/` 自建库）。
- `work/`：`design_tables/`、`bom/`、`scripts/`、`checks/`（最终报告入库，中间 scratch dump 用 `.gitignore` 排除）。
- `output/`：`fab_review/`（含 `NOT_RELEASED.txt`）、`review/`、`voice-buddy-*-kicad.zip`。

---

## 2. 电路与 4 层 PCB 硬性设计护栏（关闭典型 P0/P1 缺陷）

### 2.1 裸片 QFN 热焊盘与封装（P0-01）
- 严格对照芯片原厂 Datasheet 封装尺寸表自建封装，核对引脚间距、焊盘宽度与 EP 距周边引脚间隙（如 XR872AT QFN52：`0.20×0.77 mm`，EP `4.50×4.50 mm`，距引脚 `0.3275 mm ≥ 0.25 mm`）。
- **EPAD 散热过孔**：严禁仅放 2×2 过孔；6×6 mm 级 Wi-Fi SoC 至少布置 **4×4（16 个）`0.20 mm` 钻孔 / `0.45 mm` 焊盘** GND 过孔阵列，配合**内缩 ≥0.20 mm、40%–60% 面积比的分格钢网开窗**防止锡珠与虚焊。

### 2.2 供电、去耦与保护诚实边界（P0-02）
- **纯 EVT 供电边界**：若无完整充放电/NTS/安规验证，明确只做外部限流稳压输入（如 `3.6–4.2 V`），**禁止 5 V USB 直灌**。
- **TVS ≠ OVP**：如 `SMBJ5.0A`（`Vbr=6.4–7.0 V`, `Vc=9.2 V`）仅能用于 ESD/浪涌防护，必须在原理图、BOM 与手册中诚实注明不能替代过压钳位稳压器。
- **功放电源隔离**：Class-D 音频功放（如 `PAM8302A`）供电必须经**≥2 A 低 DCR 功率磁珠**（如 Murata `BLM18PG121SN1D` `120 Ω@100 MHz, 2 A, 0.05 Ω`，严禁 0402 小电流磁珠）+ 独立 `10 µF + 1 µF` 退耦，上电使能脚配 `100 kΩ` 下拉防 POP 音。
- **电源主干宽度与平面**：主供电 `VBAT` **≥0.50 mm（20 mil）** + 内层（L3）电源平面；`VDDIO`/`VDD_ANA` **≥0.40 mm（16 mil）**；所有内部 LDO 输出与 Codec 参考脚（`VRA1/VRA2`）就近放 `1 µF`/`470 nF` 去耦，并配备完整电源域测点（`TP1..TP12`）。

### 2.3 4 层叠层、无切缝参考地与 40 MHz 晶振（P0-03 / P0-05）
- 显式声明标准 4 层叠层（如嘉立创 **`JLC04161H-3313`**：L1 `0.035` / PP3313 `0.0994 mm, εr=4.05` / L2 `0.0175` / Core `1.265` / L3 `0.0175` / PP3313 `0.0994` / L4 `0.035`，ENIG 沉金）。
- **L2（`In1.Cu`）零信号线铁律**：100% 完整 `GND` 参考面；仅在音频模拟角划出独立 `AGND` 岛，通过单颗 `0 Ω` 电阻紧靠芯片模拟地脚单点桥接 `GND`。**L3（`In2.Cu`）同样零信号线**（只走电源平面 + GND 填充）。
- **RF 50 Ω 与 L3 挖空**：RF 路径（`U1 RF → Pi 匹配 → U.FL`）全程 `F.Cu`-only、线宽匹配 QFN 焊盘（`0.20 mm` on `JLC04161H-3313`）、**L3 在匹配电路与 U.FL 正下方设规则区 `SetDoNotAllowZoneFills(True)` 挖空**、周边包地过孔围栏；同时在制造文档显式声明最终精确阻抗须由板厂 EQ 确认。
- **晶振（40 MHz）**：紧贴 SoC `XTAL1/XTAL2` 引脚顶层直连、零换层、包地打孔；负载电容位（如 `C12/C13`）默认可留 DNP 供首板频偏微调。

### 2.4 模拟音频与二阶差分 AEC（P0-04）
- **模拟差分全程顶层**：`MIC_P/N`、`LINEINP/N` 主路径及二阶 AEC LPF 全部在 `F.Cu` 成对直行、下方完整 `AGND` 覆盖；`BTL` 扬声器输出（`SPK_P/N`）宽线（`0.45 mm`）直推并明确标示**严禁接地**。
- **多级 AEC 接地分离**：一阶高频率电容（如 `10 nF`）退耦回主 `GND`（避免高频数字噪声耦合进敏感 `AGND` 岛），二阶差分网络与麦克风偏置滤波回 `AGND`。
- **互斥极性互换位**：提供 `0 Ω` 默认 FIT + 互换位 DNP（并在原理图/bringup 明确写清“严禁四颗同焊”）。

### 2.5 软硬件引脚契约与 Flash 本地恢复（P1-01）
- **先查芯片 Datasheet + 仓库固件代码再锁引脚**：
  - 严禁复用原厂测试模式脚（如 XR872AT `PA23` 必须硬定 `10 kΩ` 下拉，功放使能改配独立 GPIO）；
  - 严禁让 SWD 侵入 QSPI Flash `IO2/IO3`（SWD 与 UART0 复用到独立引脚）；
  - Flash 选原厂白名单型号（如 `W25Q64JVSSIQ`），紧贴 SoC 放置（中心距 `<18 mm`），下载恢复排针（`J2`）紧贴 Flash 就近引出（`<15 mm`），彻底消灭长支线。

### 2.6 原理图可读性与供应链真实性（P1-02 / P1-05）
- **4+1 页 A3 层次化**：顶层架构总览 + 按功能拆分 4 页（供电复位 / SoC+Flash+RF / 音频+AEC / 调试+UI+机械），每页画虚线功能框、每颗去耦电容显式标注所服务的芯片脚号。
- **BOM 100% 真实性**：每一颗电气物料必须带实时核验的立创 `LCSC Part #`、MPN、库存与参考单价快照及日期；非官方白名单器件（如特定晶振）和客供裸片（如 `XR872AT`）必须显式标出；附带 `bom_prod_delta.csv` 标明 EVT(DBG) → 量产(PROD) 裁剪项。

---

## 2.7 硬门禁：布局不验收不布线（Placement Sign-Off Gate）

> **宪法级红线**：在执行任何布线算法（Tier-1 手工走线或自动布线）之前，必须先完成**纯布局（Placement-Only）交付与验收**。布局未通过以下 4 项硬判据前，**严禁进入布线阶段**：

1. **板面紧凑度**：器件包络占板面积紧凑合理，无大块死白区域；在保留接插件插拔、M3 孔禁布区、测试点探针空间与合理布线通道的前提下，尺寸应紧凑贴合核心电路密度（如 XR872AT EVT 级验证板约 `50–56 × 36–40 mm`，避免 `75×55 mm` 级松散排布）。
2. **引脚驱动的核心拓扑**：以主控芯片四边真实引脚分布定朝向，**RF 正对射频脚直出**、**晶振紧贴 XTAL 脚（≤3 mm）**、**去耦电容紧贴对应电源脚（≤2.5 mm）**、**Flash 正对 QSPI 边（主路径短直）**、**音频 PA / MIC / AEC 紧贴模拟音频边形成短小闭环**。
3. **阻容与外设强就近原则**：所有去耦电容、匹配/滤波阻容、LED 限流电阻与按键上拉电阻均须紧贴其关联 IC 引脚或外设器件（禁止出现远离父器件的“孤立阻容排”）。
4. **布局验收交付物**：产出 **0 占位冲突 / 0 丝印重叠 / 0 原理图差异** 的纯布局 `.kicad_pcb`、**关键信号飞线拓扑图**、**同比例前后对比图**、**顶面 3D 渲染图**与**量化距离/就近度评估表**，经人工看图签核通过后再启动布线。

---

## 3. KiCad 10 自动化构建与 0-DRC 收敛铁律

以下均为 KiCad 10.0.9 实测踩坑总结，编写 `build_pcb.py` 时必须遵守（代码示例见 `references/kicad10_pitfalls.md`）：

1. **原生铺铜必须“先保存 → 再 `LoadBoard()` → 再 `ZONE_FILLER`”**：新建内存板直接 `ZONE_FILLER` 会丢失 `.kicad_pro` 中的 NPTH `hole_clearance`、`copper_edge_clearance` 与 netclass 规则；保存到 `.kicad_pro` 同目录后重新 `pcbnew.LoadBoard()` 再铺铜，孔边距与板边距才会 100% 生效。
2. **`--schematic-parity` 零差异铁律**：
   - PCB 网表不得手写映射，必须通过 `kicad-cli sch export netlist --format kicadsexpr` 导出并解析平衡括号 S-expression 作为唯一权威网表；
   - 每个 PCB 封装必须用 `fp.SetField("LCSC", c["lcsc"])` 写入隐藏 `LCSC` 字段（KiCad 10 无 `GetFieldByName`，须遍历 `fp.GetFields()` 设 `SetVisible(False)`）。
3. **封装局部坐标实测核对**：在写任何被动件坐标与旋转角前，先用 `pcbnew` 打印官方 `R_0402`/`C_0402`/`Crystal`/`MSOP-8` 在 `rot=0/90/180/270` 下的真实焊盘坐标，避免旋转 180° 造成成片 `solder_mask_bridge` 与交叉短路。
4. **注意官方封装内嵌 Keepout**：如 `U.FL_Hirose_U.FL-R-SMT-1_Vertical` 内嵌 `F.Cu` 中心禁布区，且有两个同号 `"2"` GND 焊盘——必须分别向**左右两侧外拉**接 GND 过孔，严禁横穿座体中心。
5. **4 层两信号层（`F.Cu`/`B.Cu`）收敛算法**：
   - 使用一维扁平数组 `occ0` / `occ1` / `via_occ`（O(1) 查表），单次全板布线仅需数秒；
   - QFN52 扇出跳过 NC 脚，采用数学发散 45° 阶梯走线保证 ≥0.24 mm 线距；
   - 顶层去耦 GND 过孔上移（如 `y=16.2`）为 `B.Cu` 顶部电源水平走廊留出 2 mm 通道；
   - 为尚未布出的扇出过孔在 `B.Cu` 添加软排斥晕（`unrouted_bcu_halo`，半径 ~1.15 mm 加代价），防止先布宽线把未布过孔“关进笼子”；
   - 宽电源线按宽度叠加 `extra_r` 与中心半宽冗余（`width/2 + 0.26`），同时仅在焊盘出口 `near_wide` 豁免 `extra_r`（保留 `near_end <= 1` 严防跨线）；
   - 采用 `dry_run=True` 的**迭代优先级提升（rip-up & reroute）**：每轮将失败网络提到队首重排，收敛到 `0 failed edges` 后仅提交新增段与过孔（跳过 Tier-1 已提交段，杜绝 `holes_co_located`）。
6. **丝印与占位零冲突**：所有 `F.SilkS` 位号统一 `0.85 mm / 0.15 mm`（满足 DRC 最小字高），0402 阻容位号下沉 `F.Fab`；测试点、按键、排针与 IC 位号显式错开焊盘与邻件丝印。

---

## 4. 六项强制交付门禁与诚实发布治理

任何交付必须一键运行 `verify_all.py` 全部通过后才允许声明静态门禁通过：

1. **原生 ERC**：`kicad-cli sch erc --severity-all --exit-code-violations` → `0` Errors, `0` Warnings。
2. **原生 DRC + 原理图一致性**：`kicad-cli pcb drc --schematic-parity --severity-all --exit-code-violations` → `0` Violations, `0` Unconnected, `0` Footprint/Parity Errors。
3. **三方逐引脚网表一致性**：CSV 设计表 vs `schematic.net` vs `pcbnew` 实际焊盘网表，逐脚比对 `0` 差异。
4. **P0/P1 硬件几何指标脚本验收**：从最终 `.kicad_pcb` 自动校验 EP `4×4=16` 孔、L2/L3 `0` 信号线、音频顶层成对、RF 线宽/叠层/L3 避空、电源主干宽度、BOM C 号覆盖率与关键引脚绑定。
5. **第三方 `kicad-happy` 交叉审计 + 目视看图检查**：运行 `analyze_schematic.py` / `analyze_pcb.py` 诚实记录处置；逐张打开查看渲染后的原理图 PNG、4 层铜层复合图、布局图与顶/底 3D 渲染确认无重叠错连。
6. **制造包完整性 + 独立空白临时目录 ZIP 重开**：校验 `gerbers.zip` 全文件非空；将自包含 KiCad ZIP（内嵌全部引用官方符号/封装库并用 `${KIPRJMOD}` 相对路径）解压到全新临时目录重跑 ERC + DRC 均返回 `rc=0`。

**诚实放行红线**：
- 静态 EDA 全绿 ≠ 可量产；必须在 `output/fab_review/NOT_RELEASED.txt`、`release_status.json` 与 `report.md` 中显式区分「静态已验证项」「工厂 EQ 阻塞项」与「**待样机验证**项」（温升/X-Ray 空洞率、电源纹波、晶振起振与 SDD、Flash/OTA 断电恢复、音频底噪/THD+N/AEC ERLE/双讲打断、RF 传导与 OTA/TRP、整机续航）。
