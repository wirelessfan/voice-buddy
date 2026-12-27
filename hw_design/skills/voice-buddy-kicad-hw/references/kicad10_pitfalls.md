# KiCad 10.0.9 自动化建板、铺铜与校验避坑速查

本文记录 Voice Buddy XR872AT EVT V2（`hw_design/glm_design/`）在 **KiCad 10.0.9** Windows 环境下实测验证的 API 细节、几何陷阱与布线收敛模式，供后续项目直接复用。

---

## 1. 工具链路径与职责分工

- **KiCad 10 CLI**：`C:\Users\<user>\AppData\Local\Programs\KiCad\10.0\bin\kicad-cli.exe`
  - 原理图/PCB 检查：`sch erc`、`pcb drc --schematic-parity`、`sch export netlist --format kicadsexpr`
  - 制造导出：`pcb export gerbers`、`pcb export drill`、`sch export pdf`
  - 3D 渲染：`pcb render --side top/bottom --quality high`（单面约 90–120 s）
- **KiCad 10 内置 Python 3.11**（含原生 `pcbnew`）：`C:\Users\<user>\AppData\Local\Programs\KiCad\10.0\bin\python.exe`
  - 用于 `build_pcb.py`（建板、布线、铺铜）以及 CPL 坐标/物理几何提取。
- **系统 Python 3.13**（含 `matplotlib`/`Pillow`/`pymupdf`）：
  - 用于编排脚本 `export_and_render.py`、`verify_all.py`、PDF 转 PNG 与 4 层铜层/布局绘图。

---

## 2. KiCad 10 `pcbnew` 实测 API 陷阱

| 常见误写（旧版/猜想） | KiCad 10.0.9 实测正确写法 | 说明 |
|---|---|---|
| `fp.GetFieldByName("LCSC")` | `fp.SetField("LCSC", val)` + `for f in fp.GetFields(): if f.GetName()=="LCSC": f.SetVisible(False)` | 缺隐藏 `LCSC` 字段会导致 `--schematic-parity` 报错 |
| `z.SetDoNotAllowCopperPour(True)` | `z.SetDoNotAllowZoneFills(True)` | RF 下方 L3 挖空规则区 |
| `board.GetZones()` | `board.Zones()` | 迭代所有铜区与规则区 |
| `via.GetWidth()`（缺参数） | `via.GetWidth(pcbnew.F_Cu)` 或 `via.GetDrillValue()` | 无层参数会触发 wxWidgets assert 刷屏 |
| `NewBoard()` 后直接 `ZONE_FILLER` | 先 `SaveBoard(pcb_path)` → 注入 `(stackup ...)` → `board2 = pcbnew.LoadBoard(pcb_path)` → `ZONE_FILLER(board2).Fill(board2.Zones())` → `SaveBoard()` | 重载后 `.kicad_pro` 的 NPTH `hole_clearance` 与 `copper_edge_clearance` 才生效！ |
| 矩形板铺铜 + 四角圆角 `R=2.0 mm` | 铜区多边形四角做 `2.2 mm` 倒角并内缩 `0.45 mm` | 否则四角 M3 孔与圆角边必报 `copper_edge_clearance` / `hole_clearance` |

---

## 3. KiCad 10 官方封装局部坐标实测备忘

在 `build_pcb.py` 排布紧密 0402 / 晶振 / MSOP-8 时，实测 KiCad 10 官方封装（Y 轴向下）焊盘坐标规律：

- **`R_0402_1005Metric` / `C_0402_1005Metric`**（焊盘中心距 `±0.51 mm`）：
  - `rot = 0°`：Pin 1 在 `-X`（左），Pin 2 在 `+X`（右）
  - `rot = 90°`：Pin 1 在 `+Y`（下），Pin 2 在 `-Y`（上）
  - `rot = 180°`：Pin 1 在 `+X`（右），Pin 2 在 `-X`（左）
  - `rot = 270°`：Pin 1 在 `-Y`（上），Pin 2 在 `+Y`（下）
- **`Crystal_SMD_3225-4Pin_3.2x2.5mm`**（`rot = 90°`）：
  - Pin 1 = `(+0.85, +1.10)`，Pin 2 = `(+0.85, -1.10)`，Pin 3 = `(-0.85, -1.10)`，Pin 4 = `(-0.85, +1.10)`
- **`U.FL_Hirose_U.FL-R-SMT-1_Vertical`**：
  - 内嵌 `F.Cu` 中心 Keepout；具备**左右两个同号 `"2"` GND 焊盘**（`±1.475 mm`），必须分别向 `-X` / `+X` 外拉打孔，禁止横穿中心。
- **`SW_Push_1P1T_XKB_TS-1187A`**：
  - 具备两个同号 `"1"` 与两个同号 `"2"` 焊盘；布线前先短接每对同号焊盘，网表比对时按 `(ref, pin)` 去重。

---

## 4. 关键代码模式速查

### 4.1 解析 KiCad 10 多行 `schematic.net`（唯一网表真源）
KiCad 10 的 `.net` 采用多行缩进 S-expression（不同于 KiCad 7/8 单行写法），不要用单行正则，直接用 25 行平衡括号分词器递归查找 `(nets (net (name ...) (node (ref ...) (pin ...))))`；并用 `net_name.rsplit("/", 1)[-1]` 统一跨层次页网名前缀，参考 `hw_design/glm_design/work/scripts/verify_all.py`。

### 4.2 铜区保存 → 注入叠层 → 重载 → 原生铺铜
```python
pcbnew.SaveBoard(str(pcb_path), board)
# 1) 注入 (stackup ...) 到 (setup ...) 段，显式声明 JLC04161H-3313
pcb_path.write_text(inject_stackup(pcb_path.read_text(encoding="utf-8")), encoding="utf-8")
# 2) 重载使 .kicad_pro 全部 DRC 规则生效后再铺铜
board2 = pcbnew.LoadBoard(str(pcb_path))
pcbnew.ZONE_FILLER(board2).Fill(board2.Zones())
pcbnew.SaveBoard(str(pcb_path), board2)
```

### 4.3 4 层两信号层（`F.Cu`/`B.Cu`）防“关笼子”收敛要点
1. **Tier-1 固定手工走线**：RF 50 Ω、40 MHz 晶振、MIC/LINEIN/AEC 差分、BTL 扬声器、主电源输入与 QFN52 数学发散 active-only 扇出全部先定稿，记入 `base_segs` / `base_vias`。
2. **Via 软排斥晕（`unrouted_bcu_halo`）**：对所有尚未布出的 QFN 扇出过孔，在 `B.Cu` 周围 `±1.15 mm` 附加代价 `+5.0`（不阻断但强烈绕行），彻底消除宽电源/信号线把未布过孔“围死”的问题。
3. **宽线分级间距**：`width > 0.17 mm` 时占格半宽用 `width/2 + 0.26`（补偿栅格 floor 舍入误差），且 `width >= 0.35 mm` 时 A* 检查 `±1` 格 `extra_r`；但仅对 `arr[nrem]` 保留严格 `near_end <= 1` 防跨线，对 `extra_r` 在起终点 `<= 2` 格豁免以便宽线平滑走出 0402/MSOP-8 窄焊盘。
4. **`dry_run` 迭代优先级提升**：失败网络提到队首重排（每轮仅数秒），`0 failed edges` 后用 `commit_to_board(skip_segs=len(base_segs), skip_vias=len(base_vias))` 避免重复写入已添加的 Tier-1 走线与过孔（杜绝 `holes_co_located`）。
5. **禁止 `route_mst` fallback 路由到自身连通分量**：若使用已有过孔做 fallback，必须过滤掉距离目标焊盘 `< 1.5 mm` 的同网过孔，否则会把未连通焊盘自连成环并误合并并查集导致 `unconnected_items`。

### 4.4 自包含 KiCad ZIP（零本机路径依赖）
打包时扫描所有 `.kicad_sch` 的 `(lib_id "LIB:...")` 与 `.kicad_pcb` 的 `(footprint "LIB:...")`，将引用到的官方 `.kicad_sym` 和 `.pretty` 复制到 `libs/kicad_official/`，并重写 ZIP 内 `sym-lib-table` / `fp-lib-table` 为 `${KIPRJMOD}/libs/kicad_official/...`。随后在 `tempfile.TemporaryDirectory()` 解压重跑 `kicad-cli sch erc` 与 `kicad-cli pcb drc --schematic-parity` 双双 `rc=0` 才算通过。
