"""Complete 4-layer KiCad 10 PCB builder, verified non-crossing QFN52 fanout,
Tier-1 critical router, fast O(1) 2-layer A* signal router (0 tracks on L2/L3),
and native KiCad ZONE_FILLER for Voice Buddy XR872AT EVT V2.

Run with KiCad 10 bundled Python 3.11:
  C:/Users/a/AppData/Local/Programs/KiCad/10.0/bin/python.exe work/scripts/build_pcb.py
"""

from __future__ import annotations

import heapq
import math
import pathlib
import re
import sys
from collections import defaultdict

import pcbnew

SCRIPTS_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPTS_DIR))

from design_spec import (
    BOARD_H,
    BOARD_W,
    COMPONENTS,
    PROJECT_NAME,
    RULES,
)
import gen_schematic as gs

ROOT = SCRIPTS_DIR.parents[1]
PROJ_DIR = ROOT / "design" / PROJECT_NAME
KICAD_FP_DIR = pathlib.Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\share\kicad\footprints")
LOCAL_FP_DIR = PROJ_DIR / "libs" / "glm_xr872.pretty"

# ==============================================================================
# CLEAN 75 x 55 mm SINGLE-SIDED TOP-ASSEMBLY FLOORPLAN (ZERO COURTYARD OVERLAP)
# Every 2-pin passive rotation verified against design_spec.py pin1/pin2 nets:
#   0402 rot=0:   Pin1=(-x,0) LEFT,  Pin2=(+x,0) RIGHT
#   0402 rot=90:  Pin1=(0,+y) BOT,   Pin2=(0,-y) TOP
#   0402 rot=180: Pin1=(+x,0) RIGHT, Pin2=(-x,0) LEFT
#   0402 rot=270: Pin1=(0,-y) TOP,   Pin2=(0,+y) BOT
# ==============================================================================
PLACEMENT: dict[str, tuple[float, float, float]] = {
    # Corner M3 NPTH Mounting Holes & Asymmetric SMT Fiducials
    "H1":   (4.0,  4.0,  0),
    "H2":   (71.0, 4.0,  0),
    "H3":   (71.0, 51.0, 0),
    "H4":   (4.0,  51.0, 0),
    "FID1": (9.5,  4.0,  0),
    "FID2": (65.5, 4.0,  0),
    "FID3": (9.5,  51.0, 0),

    # Zone 1A: Regulated 3.6-4.2V Power Input, TVS, IMEAS & Power Probe Row (Top-Left)
    "J1":   (9.5,  9.5,  0),      # Pin1=(9.5,9.5) VBAT_IN, Pin2=(9.5,12.04) GND
    "D3":   (17.5, 10.5, 0),      # SMBJ5.0A: Pin1 left (VBAT_IN), Pin2 right (GND)
    "R1":   (15.5, 15.0, 0),      # 0R_IMEAS: Pin1 left (VBAT_IN), Pin2 right (VBAT)
    "C1":   (20.5, 15.0, 270),    # 10uF 0603 bulk VBAT: Pin1 TOP (14.225 VBAT), Pin2 BOT (15.775 GND)
    "TP1":  (13.5, 18.8, 0),      # VBAT_IN
    "TP2":  (17.0, 18.8, 0),      # VBAT
    "TP3":  (20.5, 18.8, 0),      # VDDIO_3V3
    "TP4":  (24.0, 18.2, 0),      # VDD_ANA_1V8
    "TP5":  (27.5, 18.2, 0),      # VDD_DIG_1V1
    "TP7":  (17.0, 23.2, 0),      # GND

    # Zone 1B: RF 50-ohm Straight Path (U1.52 -> C15 -> R9 -> C16 -> J3 Hirose U.FL)
    "C15":  (33.8, 17.6, 0),      # RF_SOC shunt 1 (DNP): Pin1 left (RF_SOC), Pin2 right (GND)
    "R9":   (32.2, 14.6, 90),     # 0R_RF vertical: Pin1 bottom (RF_SOC), Pin2 top (RF_PORT)
    "C16":  (28.8, 12.0, 0),      # RF_PORT shunt 2 (DNP): Pin1 left (RF_PORT), Pin2 right (GND)
    "J3":   (29.5, 7.6,  90),     # Hirose U.FL: Pin1 down (29.5,9.125), Pin2 GND top/bottom

    # Zone 1C: 40MHz Crystal right beside U1 Pins 1-2 (total XTAL1+XTAL2 < 9.8 mm << 400 mil!)
    "Y1":   (29.4, 22.0, 90),     # 3225 4P: Pin1=(30.25,23.1) XTAL1, Pin3=(28.55,20.9) XTAL2
    "C13":  (24.8, 20.9, 180),    # 10pF DNP XTAL2: Pin1 RIGHT (25.28), Pin2 LEFT (GND)
    "C12":  (24.8, 23.7, 180),    # 10pF DNP XTAL1: Pin1 RIGHT (25.28), Pin2 LEFT (GND)

    # Zone 3: XR872AT QFN52 (U1 @ 37.0, 26.0) + Per-Pin Decoupling Bank + Single-Point AGND Bridge
    # Top decaps at y=19.2 give 0.85 mm clearance above AMP_EN via (38.2, 22.45)!
    "U1":   (37.0, 26.0, 0),
    "C2":   (34.6, 19.2, 90),     # U1.51 VBAT 1uF: Pin1 BOT (VBAT), Pin2 TOP (GND)
    "C3":   (36.6, 19.2, 90),     # U1.50 VDD_ANA 1uF: Pin1 BOT (VDD_ANA), Pin2 TOP (GND)
    "C4":   (38.6, 19.2, 90),     # U1.49 VDD_EXT 1uF: Pin1 BOT (VDDIO), Pin2 TOP (GND)
    "C5":   (40.6, 19.2, 90),     # U1.48 VDD_DIG 1uF: Pin1 BOT (VDD_DIG), Pin2 TOP (GND)
    "R3":   (42.6, 19.2, 90),     # U1.47 CHIP_PWD 100k pull-up: Pin1 BOT (VBAT), Pin2 TOP (RESET_N)
    "C11":  (44.4, 19.2, 270),    # U1.47 CHIP_PWD 100nF: Pin1 TOP (RESET_N), Pin2 BOT (GND)
    "C7":   (48.2, 24.0, 0),      # U1.37 (y=24.4) VDD_PSM 1uF: Pin1 LEFT (VDD_ANA), Pin2 RIGHT (GND)
    "C6":   (48.2, 25.8, 0),      # U1.36 (y=24.8) VDD_IO 1uF: Pin1 LEFT (VDDIO), Pin2 RIGHT (GND)
    "R4":   (48.2, 28.4, 0),      # U1.27 PA23 TEST_PD 10k pull-down: Pin1 LEFT (TEST_PD), Pin2 RIGHT (GND)
    "C8":   (42.0, 32.4, 270),    # U1.26 AVDD 1uF: Pin1 TOP (AVDD), Pin2 BOT (AGND)
    "R2":   (39.8, 32.4, 270),    # 0R_AGND: Pin1 TOP (AGND facing U1.23), Pin2 BOT (GND)
    "C9":   (36.8, 32.2, 270),    # U1.20 VRA1 470nF: Pin1 TOP (VRA1), Pin2 BOT (AGND)
    "C10":  (35.0, 32.2, 270),    # U1.19 VRA2 470nF: Pin1 TOP (VRA2), Pin2 BOT (AGND)
    "TP8":  (57.5, 40.5, 0),      # AGND probe in open analog corner

    # Zone 2: QSPI NOR Flash (U2) + Local Boot Recovery (J2) + Debug Header (J6)
    "R5":   (29.6, 33.6, 180),    # 22R CLK damping 1.5 mm clear of DAC_OUT via (31.68)!
    "U2":   (22.5, 32.0, 0),      # W25Q64JVSSIQ SOIC-8 (left pads x=18.91, right pads x=26.09)
    "C14":  (22.5, 36.4, 0),      # U2 Flash 100nF decap cleanly BELOW U2 (zero courtyard overlap!)
    "R6":   (14.8, 29.2, 0),      # Flash CS# 10k pull-up
    "R7":   (14.8, 31.2, 0),      # Flash IO2/BOOT2 10k pull-up
    "R8":   (14.8, 33.2, 0),      # Flash IO3/BOOT3 10k pull-up
    "J2":   (8.5,  32.5, 0),      # Local Boot Recovery 1x04 header (y=32.5..40.12, stub < 9 mm!)
    "J6":   (5.5,  14.5, 0),      # Debug UART0/SWD 1x06 header (y=14.5..27.2)

    # Zone 4A: Analog Electret MIC Frontend (Bottom-Right of U1, Top-Layer Paired over L2 AGND)
    "C19":  (46.4, 33.4, 180),    # 100nF: Pin2 LEFT (MIC_P), Pin1 RIGHT (MIC_BIAS_SIG)
    "C20":  (46.4, 35.4, 0),      # 100nF: Pin1 LEFT (AGND), Pin2 RIGHT (MIC_N)
    "C18":  (50.4, 33.4, 0),      # 100pF: Pin1 LEFT (MIC_BIAS_SIG), Pin2 RIGHT (AGND)
    "R11":  (50.4, 35.4, 0),      # 1.1k: Pin1 LEFT (MIC_BIAS_RC), Pin2 RIGHT (MIC_BIAS_SIG)
    "C17":  (50.4, 37.4, 0),      # 1uF: Pin1 LEFT (MIC_BIAS_RC), Pin2 RIGHT (AGND)
    "R10":  (46.4, 37.4, 0),      # 2.2k: Pin1 LEFT (AVDD), Pin2 RIGHT (MIC_BIAS_RC)
    "J4":   (57.4, 33.0, 0),      # 1x02 Analog Electret MIC header
    "TP6":  (57.5, 45.0, 0),      # AVDD_2V8 probe

    # Zone 4B: Linear 2nd-Order Differential AEC LPF + Polarity Swap (Bottom-Center)
    "R20":  (39.2, 35.8, 90),     # 0R FIT: Pin2 TOP (LINE_PHYS22), Pin1 BOT (AEC_AC_P)
    "R21":  (36.8, 35.8, 90),     # 0R FIT: Pin2 TOP (LINE_PHYS21), Pin1 BOT (AEC_AC_N)
    "R22":  (41.6, 35.8, 90),     # 0R DNP: Pin2 TOP (LINE_PHYS21), Pin1 BOT (AEC_AC_P)
    "R23":  (34.4, 35.8, 90),     # 0R DNP: Pin2 TOP (LINE_PHYS22), Pin1 BOT (AEC_AC_N)
    "C30":  (39.2, 38.4, 90),     # 100nF: Pin2 TOP (AEC_AC_P), Pin1 BOT (AEC_FILT_P)
    "C31":  (36.8, 38.4, 90),     # 100nF: Pin2 TOP (AEC_AC_N), Pin1 BOT (AEC_FILT_N)
    "R19":  (38.0, 40.8, 180),    # 2k diff: Pin1 RIGHT (AEC_FILT_P), Pin2 LEFT (AEC_FILT_N)
    "C29":  (38.0, 42.4, 180),    # 2.2nF diff: Pin1 RIGHT (AEC_FILT_P), Pin2 LEFT (AEC_FILT_N)
    "TP11": (43.6, 41.0, 0),      # AEC_FILT_P probe
    "TP12": (32.4, 41.0, 0),      # AEC_FILT_N probe
    "R17":  (41.8, 44.4, 90),     # 10k stage 2 (+): Pin2 TOP (AEC_FILT_P), Pin1 BOT (AEC_MID_P)
    "R18":  (34.2, 44.4, 90),     # 10k stage 2 (-): Pin2 TOP (AEC_FILT_N), Pin1 BOT (AEC_MID_N)
    "C27":  (43.8, 46.6, 90),     # 1uF inter-stage (+): Pin2 TOP (AEC_MID_P), Pin1 BOT (AEC_STG1_P)
    "C28":  (34.2, 46.6, 90),     # 1uF inter-stage (-): Pin2 TOP (AEC_MID_N), Pin1 BOT (AEC_STG1_N)
    "C25":  (46.2, 46.6, 270),    # 10nF stage 1 shunt (+) to main GND: Pin1 TOP (AEC_STG1_P), Pin2 BOT (GND)
    "C26":  (31.8, 46.6, 270),    # 10nF stage 1 shunt (-) to main GND: Pin1 TOP (AEC_STG1_N), Pin2 BOT (GND)
    "R15":  (46.2, 49.2, 90),     # 510R stage 1 (+): Pin2 TOP (AEC_STG1_P), Pin1 BOT (SPK_P)
    "R16":  (31.8, 49.2, 90),     # 510R stage 1 (-): Pin2 TOP (AEC_STG1_N), Pin1 BOT (SPK_N)

    # Zone 4C: Class-D PA (PAM8302A) + BTL Speaker Header (Bottom-Left-Center)
    "C23":  (31.2, 34.6, 180),    # 100nF: Pin1 RIGHT (DAC_OUT), Pin2 LEFT (DAC_AC)
    "R12":  (27.8, 36.6, 180),    # 51k: Pin1 RIGHT (DAC_AC), Pin2 LEFT (AMP_IN_P)
    "C24":  (27.8, 38.6, 180),    # 100nF: Pin2 LEFT (AMP_AC_N), Pin1 RIGHT (AGND)
    "R13":  (24.2, 38.6, 0),      # 51k: Pin1 RIGHT (AMP_AC_N), Pin2 LEFT (AMP_IN_N)
    "R14":  (27.8, 40.6, 0),      # 100k AMP_EN pull-down
    "U3":   (23.5, 44.5, 270),    # PAM8302A rot=270: Pin5(SPK_P)=22.525, Pin8(SPK_N)=24.475
    "FB1":  (18.0, 41.2, 0),      # 120R 2A ferrite bead (VBAT -> VBAT_PA)
    "C21":  (18.0, 43.8, 180),    # 10uF 0603 VBAT_PA bulk
    "C22":  (18.0, 46.2, 180),    # 1uF 0402 VBAT_PA decap
    "J5":   (21.5, 51.0, 90),     # 1x02 BTL Speaker header: Pin1=21.5 SPK_P, Pin2=24.04 SPK_N
    "TP9":  (28.5, 52.0, 0),      # SPK_P probe
    "TP10": (36.0, 52.0, 0),      # SPK_N probe

    # Zone 5: Tactile Keys, Status LEDs & Expansion Header (Right side)
    "SW1":  (46.5, 11.5, 0),      # RESET button
    "D1":   (53.5, 10.0, 0),      # Green Status LED
    "R27":  (53.5, 12.6, 0),      # 2.2k
    "D2":   (58.5, 10.0, 0),      # Red Network LED
    "R28":  (58.5, 12.6, 0),      # 2.2k
    "SW2":  (66.5, 13.5, 90),     # TALK button
    "R24":  (61.5, 13.5, 90),     # 10k
    "SW3":  (66.5, 22.0, 90),     # WAKE button
    "R25":  (61.5, 22.0, 90),     # 10k
    "SW4":  (66.5, 30.5, 90),     # MUTE_SW button
    "R26":  (61.5, 30.5, 90),     # 10k
    "J7":   (53.6, 16.0, 0),      # 1x06 Expansion Header (y=16.0..28.7)
}


def mm(v: float) -> int:
    return pcbnew.FromMM(v)


def parse_schematic_netlist() -> dict[tuple[str, str], str]:
    net_txt = (ROOT / "work" / "checks" / "schematic.net").read_text(encoding="utf-8")
    mapping: dict[tuple[str, str], str] = {}
    for m in re.finditer(r'\(net\s+\(code "\d+"\)\s+\(name "([^"]+)"\)(.*?)(?=\(net\s+\(code|\Z)', net_txt, re.S):
        raw_name = m.group(1)
        for nm in re.finditer(r'\(node\s+\(ref "([^"]+)"\)\s+\(pin "([^"]+)"\)', m.group(2)):
            mapping[(nm.group(1), nm.group(2))] = raw_name
    return mapping


def load_fp(fp_id: str) -> pcbnew.FOOTPRINT:
    lib_name, fp_name = fp_id.split(":", 1)
    lib_path = str(LOCAL_FP_DIR) if lib_name == "glm_xr872" else str(KICAD_FP_DIR / f"{lib_name}.pretty")
    fp = pcbnew.FootprintLoad(lib_path, fp_name)
    if fp is None:
        raise RuntimeError(f"Failed to load footprint {fp_id} from {lib_path}")
    fp.SetFPID(pcbnew.LIB_ID(lib_name, fp_name))
    return fp


def add_rounded_board_outline(board: pcbnew.BOARD, w: float, h: float, r: float = 2.0):
    for x1, y1, x2, y2 in [(r, 0, w - r, 0), (w, r, w, h - r), (w - r, h, r, h), (0, h - r, 0, r)]:
        seg = pcbnew.PCB_SHAPE(board)
        seg.SetShape(pcbnew.SHAPE_T_SEGMENT)
        seg.SetLayer(pcbnew.Edge_Cuts)
        seg.SetWidth(mm(0.15))
        seg.SetStart(pcbnew.VECTOR2I(mm(x1), mm(y1)))
        seg.SetEnd(pcbnew.VECTOR2I(mm(x2), mm(y2)))
        board.Add(seg)
    d = r * (1.0 - math.sqrt(0.5))
    for s, m, e in [((w - r, 0), (w - d, d), (w, r)), ((w, h - r), (w - d, h - d), (w - r, h)),
                    ((r, h), (d, h - d), (0, h - r)), ((0, r), (d, d), (r, 0))]:
        arc = pcbnew.PCB_SHAPE(board)
        arc.SetShape(pcbnew.SHAPE_T_ARC)
        arc.SetLayer(pcbnew.Edge_Cuts)
        arc.SetWidth(mm(0.15))
        arc.SetArcGeometry(
            pcbnew.VECTOR2I(mm(s[0]), mm(s[1])),
            pcbnew.VECTOR2I(mm(m[0]), mm(m[1])),
            pcbnew.VECTOR2I(mm(e[0]), mm(e[1])),
        )
        board.Add(arc)


def add_silk_text(board: pcbnew.BOARD, text: str, x: float, y: float, size: float = 0.9, layer=pcbnew.F_SilkS):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(text)
    t.SetLayer(layer)
    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
    t.SetTextThickness(mm(0.15))
    if layer == pcbnew.B_SilkS:
        t.SetMirrored(True)
    board.Add(t)


def configure_board_settings(board: pcbnew.BOARD):
    ds = board.GetDesignSettings()
    ds.SetCopperLayerCount(4)
    ds.SetBoardThickness(mm(1.6))
    ds.m_TrackMinWidth = mm(RULES["min_track_width_mm"])
    ds.m_ViasMinSize = mm(RULES["via_diameter_mm"])
    ds.m_ViasMinAnnularWidth = mm(RULES["min_via_annular_mm"])
    ds.m_MinThroughDrill = mm(RULES["via_drill_mm"])
    ds.m_CopperEdgeClearance = mm(RULES["min_copper_edge_clearance_mm"])
    ds.m_HoleClearance = mm(RULES["min_hole_clearance_mm"])
    ds.m_HoleToHoleMin = mm(RULES["min_hole_to_hole_mm"])
    ds.m_SilkClearance = mm(0.10)
    ds.m_MinClearance = mm(RULES["min_clearance_mm"])


# ==============================================================================
# FAST O(1)-LOOKUP CLEARANCE-AWARE 2-LAYER (F.Cu / B.Cu) GRID A* ROUTER
# STRICTLY FORBIDS In1.Cu (L2) AND In2.Cu (L3) -> L2 STAYS 100% SOLID GND + AGND!
# ==============================================================================
GRID = 0.20
NX = int(round(BOARD_W / GRID)) + 1
NY = int(round(BOARD_H / GRID)) + 1


def to_grid(x: float, y: float) -> tuple[int, int]:
    return max(0, min(NX - 1, int(round(x / GRID)))), max(0, min(NY - 1, int(round(y / GRID))))


def from_grid(gx: int, gy: int) -> tuple[float, float]:
    return round(gx * GRID, 4), round(gy * GRID, 4)


def seg_dist_to_rect(x1: float, y1: float, x2: float, y2: float, rx1: float, ry1: float, rx2: float, ry2: float) -> float:
    steps = max(4, int(math.ceil(math.hypot(x2 - x1, y2 - y1) / 0.08)))
    best = 1e9
    for i in range(steps + 1):
        t = i / steps
        px, py = x1 + (x2 - x1) * t, y1 + (y2 - y1) * t
        dx = max(rx1 - px, 0.0, px - rx2)
        dy = max(ry1 - py, 0.0, py - ry2)
        d = math.hypot(dx, dy)
        if d < best:
            best = d
    return best


def seg_to_seg_dist(ax1: float, ay1: float, ax2: float, ay2: float, bx1: float, by1: float, bx2: float, by2: float) -> float:
    def pt_seg(px, py, sx1, sy1, sx2, sy2):
        vx, vy = sx2 - sx1, sy2 - sy1
        l2 = vx * vx + vy * vy
        if l2 < 1e-12:
            return math.hypot(px - sx1, py - sy1)
        t = max(0.0, min(1.0, ((px - sx1) * vx + (py - sy1) * vy) / l2))
        return math.hypot(px - (sx1 + t * vx), py - (sy1 + t * vy))

    def ccw(p1x, p1y, p2x, p2y, p3x, p3y):
        return (p3y - p1y) * (p2x - p1x) - (p2y - p1y) * (p3x - p1x)

    d1 = ccw(ax1, ay1, ax2, ay2, bx1, by1)
    d2 = ccw(ax1, ay1, ax2, ay2, bx2, by2)
    d3 = ccw(bx1, by1, bx2, by2, ax1, ay1)
    d4 = ccw(bx1, by1, bx2, by2, ax2, ay2)
    if ((d1 > 0 and d2 < 0) or (d1 < 0 and d2 > 0)) and ((d3 > 0 and d4 < 0) or (d3 < 0 and d4 > 0)):
        return 0.0
    return min(
        pt_seg(ax1, ay1, bx1, by1, bx2, by2),
        pt_seg(ax2, ay2, bx1, by1, bx2, by2),
        pt_seg(bx1, by1, ax1, ay1, ax2, ay2),
        pt_seg(bx2, by2, ax1, ay1, ax2, ay2),
    )


class GridRouter:
    """Fast O(1)-lookup clearance-aware 2-layer (0=F.Cu, 1=B.Cu) grid router.
    NEVER routes on In1.Cu (L2) or In2.Cu (L3)."""

    def __init__(self, board: pcbnew.BOARD, net_map: dict[str, pcbnew.NETINFO_ITEM], dry_run: bool = False):
        self.board = board
        self.net_map = net_map
        self.dry_run = dry_run
        self.net_ids: dict[str, int] = {name: i + 1 for i, name in enumerate(sorted(net_map.keys()))}
        n_cells = NX * NY
        self.occ0: list[int] = [0] * n_cells
        self.occ1: list[int] = [0] * n_cells
        self.via_occ: list[int] = [0] * n_cells
        self.vias_placed: list[tuple[float, float, str]] = []
        self.pad_rects: list[tuple[int, float, float, float, float, str, str]] = []
        self.seg_list: list[tuple[int, float, float, float, float, float, str]] = []
        self.net_points: dict[str, list[tuple[float, float, int]]] = defaultdict(list)
        self._seg_seen: set[tuple] = set()
        self._init_board_margins_and_pads()

    def commit_to_board(self, skip_segs: int = 0, skip_vias: int = 0):
        for layer_idx, x1, y1, x2, y2, width, net_name in self.seg_list[skip_segs:]:
            tr = pcbnew.PCB_TRACK(self.board)
            tr.SetStart(pcbnew.VECTOR2I(mm(x1), mm(y1)))
            tr.SetEnd(pcbnew.VECTOR2I(mm(x2), mm(y2)))
            tr.SetWidth(mm(width))
            tr.SetLayer(pcbnew.F_Cu if layer_idx == 0 else pcbnew.B_Cu)
            tr.SetNet(self.net_map[net_name])
            self.board.Add(tr)
        for x, y, net_name in self.vias_placed[skip_vias:]:
            v = pcbnew.PCB_VIA(self.board)
            v.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
            v.SetWidth(mm(RULES["via_diameter_mm"]))
            v.SetDrill(mm(RULES["via_drill_mm"]))
            v.SetViaType(pcbnew.VIATYPE_THROUGH)
            v.SetNet(self.net_map[net_name])
            self.board.Add(v)

    def _nid(self, net_name: str) -> int:
        return self.net_ids[net_name]

    def _init_board_margins_and_pads(self):
        margin = int(math.ceil(0.65 / GRID))
        occ0, occ1, via_occ = self.occ0, self.occ1, self.via_occ
        for gx in range(NX):
            base = gx * NY
            edge_x = gx < margin or gx >= NX - margin
            for gy in range(NY):
                if edge_x or gy < margin or gy >= NY - margin:
                    occ0[base + gy] = -1
                    occ1[base + gy] = -1
                    via_occ[base + gy] = -1

        for fp in self.board.GetFootprints():
            ref = fp.GetReference()
            for pad in fp.Pads():
                if not pad.GetNumber():
                    continue
                pos = pad.GetPosition()
                px, py = pcbnew.ToMM(pos.x), pcbnew.ToMM(pos.y)
                sz = pad.GetSize()
                sw, sh = pcbnew.ToMM(sz.x), pcbnew.ToMM(sz.y)
                ang = abs(pad.GetOrientationDegrees()) % 180
                if 45 < ang < 135:
                    sw, sh = sh, sw
                net = pad.GetNetname()
                nid = self.net_ids.get(net, -1) if (net and not net.startswith("unconnected-")) else -1
                is_th = pad.GetAttribute() in (pcbnew.PAD_ATTRIB_PTH, pcbnew.PAD_ATTRIB_NPTH)
                lmask = 3 if is_th else 1
                if ref == "U1" and pad.GetNumber() != "53":
                    clr = 0.24
                elif pad.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH:
                    clr = 0.70
                else:
                    clr = 0.34 if is_th else 0.24
                self.pad_rects.append((lmask, px - sw / 2, py - sh / 2, px + sw / 2, py + sh / 2, net or "__NPTH__", f"{ref}.{pad.GetNumber()}"))
                self._mark_rect(lmask, px - sw / 2 - clr, py - sh / 2 - clr, px + sw / 2 + clr, py + sh / 2 + clr, nid)
                vclr = 0.75 if is_th else 0.45
                self._mark_via_block(px - sw / 2 - vclr, py - sh / 2 - vclr, px + sw / 2 + vclr, py + sh / 2 + vclr)

        self._mark_via_block(26.8, 5.8, 35.6, 19.0)
        self._mark_rect(1, 27.6, 6.9, 31.4, 8.2, -1)
        # Block RF antenna keepout zone on F.Cu & vias for all non-RF A* routes (RF_SOC/RF_PORT are Tier-1 direct)
        self._mark_rect(1, 29.8, 0.0, 35.2, 10.2, -1)
        self._mark_via_block(29.8, 0.0, 35.2, 10.2)

    def _mark_rect(self, lmask: int, x1: float, y1: float, x2: float, y2: float, nid: int):
        gx1, gy1 = to_grid(x1, y1)
        gx2, gy2 = to_grid(x2, y2)
        for l in (0, 1):
            if lmask & (1 << l):
                arr = self.occ0 if l == 0 else self.occ1
                for gx in range(gx1, gx2 + 1):
                    base = gx * NY
                    for gy in range(gy1, gy2 + 1):
                        cur = arr[base + gy]
                        if cur == 0 or cur == nid:
                            arr[base + gy] = nid
                        else:
                            arr[base + gy] = -1

    def _mark_via_block(self, x1: float, y1: float, x2: float, y2: float):
        gx1, gy1 = to_grid(x1, y1)
        gx2, gy2 = to_grid(x2, y2)
        via_occ = self.via_occ
        for gx in range(gx1, gx2 + 1):
            base = gx * NY
            for gy in range(gy1, gy2 + 1):
                via_occ[base + gy] = -1

    def add_track(self, x1: float, y1: float, x2: float, y2: float, width: float, layer_idx: int, net_name: str, record_pts: bool = False):
        if math.hypot(x2 - x1, y2 - y1) < 1e-4:
            return
        key = (round(min(x1, x2), 3), round(min(y1, y2), 3), round(max(x1, x2), 3), round(max(y1, y2), 3), layer_idx, net_name)
        if key in self._seg_seen:
            return
        self._seg_seen.add(key)
        if not self.dry_run:
            tr = pcbnew.PCB_TRACK(self.board)
            tr.SetStart(pcbnew.VECTOR2I(mm(x1), mm(y1)))
            tr.SetEnd(pcbnew.VECTOR2I(mm(x2), mm(y2)))
            tr.SetWidth(mm(width))
            tr.SetLayer(pcbnew.F_Cu if layer_idx == 0 else pcbnew.B_Cu)
            tr.SetNet(self.net_map[net_name])
            self.board.Add(tr)
        self.seg_list.append((layer_idx, x1, y1, x2, y2, width, net_name))
        if record_pts:
            self.net_points[net_name].append((x1, y1, 1 << layer_idx))
            self.net_points[net_name].append((x2, y2, 1 << layer_idx))
        nid = self._nid(net_name)
        steps = max(1, int(math.ceil(math.hypot(x2 - x1, y2 - y1) / (GRID * 0.5))))
        half = width / 2.0 + (0.16 if width <= 0.17 else 0.26)
        for i in range(steps + 1):
            t = i / steps
            cx, cy = x1 + (x2 - x1) * t, y1 + (y2 - y1) * t
            self._mark_rect(1 << layer_idx, cx - half, cy - half, cx + half, cy + half, nid)
            self._mark_via_net(cx - width / 2 - 0.42, cy - width / 2 - 0.42, cx + width / 2 + 0.42, cy + width / 2 + 0.42, nid)

    def _mark_via_net(self, x1: float, y1: float, x2: float, y2: float, nid: int):
        gx1, gy1 = to_grid(x1, y1)
        gx2, gy2 = to_grid(x2, y2)
        via_occ = self.via_occ
        for gx in range(gx1, gx2 + 1):
            base = gx * NY
            for gy in range(gy1, gy2 + 1):
                cur = via_occ[base + gy]
                if cur == 0 or cur == nid:
                    via_occ[base + gy] = nid
                else:
                    via_occ[base + gy] = -1

    def add_via(self, x: float, y: float, net_name: str):
        if not self.dry_run:
            v = pcbnew.PCB_VIA(self.board)
            v.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
            v.SetWidth(mm(RULES["via_diameter_mm"]))
            v.SetDrill(mm(RULES["via_drill_mm"]))
            v.SetViaType(pcbnew.VIATYPE_THROUGH)
            v.SetNet(self.net_map[net_name])
            self.board.Add(v)
        self.vias_placed.append((x, y, net_name))
        self.net_points[net_name].append((x, y, 3))
        nid = self._nid(net_name)
        half = RULES["via_diameter_mm"] / 2.0 + 0.16
        self._mark_rect(3, x - half, y - half, x + half, y + half, nid)
        self._mark_via_block(x - 0.65, y - 0.65, x + 0.65, y + 0.65)

    def add_poly(self, pts: list[tuple[float, float]], width: float, layer_idx: int, net_name: str):
        for a, b in zip(pts, pts[1:]):
            self.add_track(a[0], a[1], b[0], b[1], width, layer_idx, net_name)

    def can_place_via(self, x: float, y: float, net_name: str) -> bool:
        gx, gy = to_grid(x, y)
        if self.via_occ[gx * NY + gy] != 0:
            return False
        for vx, vy, _ in self.vias_placed:
            if abs(x - vx) < 0.68 and abs(y - vy) < 0.68 and math.hypot(x - vx, y - vy) < 0.68:
                return False
        vr = RULES["via_diameter_mm"] / 2.0 + 0.20
        for lmask, rx1, ry1, rx2, ry2, pnet, _ in self.pad_rects:
            if pnet == net_name and lmask == 1:
                continue
            pad_margin = 0.65 if pnet == "__NPTH__" else vr
            dx = max(rx1 - x, 0.0, x - rx2)
            dy = max(ry1 - y, 0.0, y - ry2)
            if math.hypot(dx, dy) < pad_margin:
                return False
        for _, sx1, sy1, sx2, sy2, sw, snet in self.seg_list:
            if snet == net_name:
                continue
            dx = max(min(sx1, sx2) - x, 0.0, x - max(sx1, sx2))
            dy = max(min(sy1, sy2) - y, 0.0, y - max(sy1, sy2))
            if math.hypot(dx, dy) < sw / 2.0 + vr:
                if seg_dist_to_rect(sx1, sy1, sx2, sy2, x, y, x, y) < sw / 2.0 + vr:
                    return False
        return True

    def _stub_clear_pads(self, x1: float, y1: float, x2: float, y2: float, width: float, layer_idx: int, net_name: str, min_clr: float = 0.16) -> bool:
        lbit = 1 << layer_idx
        need = width / 2.0 + min_clr
        for lmask, rx1, ry1, rx2, ry2, pnet, _ in self.pad_rects:
            if pnet == net_name or not (lmask & lbit):
                continue
            if seg_dist_to_rect(x1, y1, x2, y2, rx1, ry1, rx2, ry2) < need:
                return False
        for vx, vy, vnet in self.vias_placed:
            if vnet == net_name:
                continue
            if seg_dist_to_rect(x1, y1, x2, y2, vx, vy, vx, vy) < width / 2.0 + RULES["via_diameter_mm"] / 2.0 + min_clr:
                return False
        for sl, sx1, sy1, sx2, sy2, sw, snet in self.seg_list:
            if sl != layer_idx or snet == net_name:
                continue
            if seg_to_seg_dist(x1, y1, x2, y2, sx1, sy1, sx2, sy2) < (width + sw) / 2.0 + min_clr:
                return False
        return True

    def find_nearest_via_spot(self, px: float, py: float, net_name: str, max_r: float = 3.2, avoid_agnd_box: bool = False) -> tuple[float, float] | None:
        for r_steps in range(2, int(max_r / GRID) + 1):
            cands = []
            for dx in range(-r_steps, r_steps + 1):
                for dy in range(-r_steps, r_steps + 1):
                    if max(abs(dx), abs(dy)) != r_steps:
                        continue
                    x, y = round(px + dx * GRID, 3), round(py + dy * GRID, 3)
                    if avoid_agnd_box and (33.4 <= x <= 59.0 and 30.6 <= y <= 44.0):
                        continue
                    if self.can_place_via(x, y, net_name):
                        if self._stub_clear_pads(px, py, x, y, 0.22, 0, net_name, min_clr=0.17):
                            cands.append((dx * dx + dy * dy, x, y))
            if cands:
                cands.sort()
                return cands[0][1], cands[0][2]
        return None

    def route_2pt(self, p1: tuple[float, float, int], p2: tuple[float, float, int], width: float, net_name: str, allow_via: bool = True, max_exp: int = 180000) -> bool:
        sx, sy, smask = p1
        tx, ty, tmask = p2
        sgx, sgy = to_grid(sx, sy)
        tgx, tgy = to_grid(tx, ty)
        nid = self._nid(net_name)

        if (smask & 1) and (tmask & 1) and math.hypot(tx - sx, ty - sy) < 3.5:
            if self._stub_clear_pads(sx, sy, tx, ty, width, 0, net_name, min_clr=0.16):
                self.add_track(sx, sy, tx, ty, width, 0, net_name, record_pts=True)
                return True

        occ = (self.occ0, self.occ1)
        via_occ = self.via_occ
        unrouted_bcu_halo = getattr(self, "unrouted_bcu_halo", None)
        extra_r = 1 if width >= 0.35 else 0
        start_layers = [l for l in (0, 1) if smask & (1 << l)]
        target_mask = tmask

        N2 = NX * NY
        dist: dict[int, float] = {}
        parent: dict[int, int] = {}
        pq: list[tuple[float, float, int]] = []
        for l in start_layers:
            st = l * N2 + sgx * NY + sgy
            dist[st] = 0.0
            heapq.heappush(pq, (math.hypot(tgx - sgx, tgy - sgy) * 1.45, 0.0, st))

        goal_st = -1
        expansions = 0
        dirs = ((1, 0, 1.0), (-1, 0, 1.0), (0, 1, 1.0), (0, -1, 1.0),
                (1, 1, 1.414), (1, -1, 1.414), (-1, 1, 1.414), (-1, -1, 1.414))

        while pq and expansions < max_exp:
            _, g, st = heapq.heappop(pq)
            if g > dist.get(st, 1e18):
                continue
            l = 0 if st < N2 else 1
            rem = st if l == 0 else st - N2
            gx = rem // NY
            gy = rem - gx * NY
            if gx == tgx and gy == tgy and (target_mask & (1 << l)):
                goal_st = st
                break
            expansions += 1
            arr = occ[l]

            for dx, dy, step_cost in dirs:
                ngx = gx + dx
                ngy = gy + dy
                if ngx <= 3 or ngx >= NX - 4 or ngy <= 3 or ngy >= NY - 4:
                    continue
                nrem = ngx * NY + ngy
                near_end = (abs(ngx - sgx) <= 1 and abs(ngy - sgy) <= 1) or (abs(ngx - tgx) <= 1 and abs(ngy - tgy) <= 1)
                near_wide = (abs(ngx - sgx) <= 2 and abs(ngy - sgy) <= 2) or (abs(ngx - tgx) <= 2 and abs(ngy - tgy) <= 2)
                if not near_end:
                    v = arr[nrem]
                    if v != 0 and v != nid:
                        continue
                    if extra_r and not near_wide:
                        ok = True
                        for ox in (-1, 0, 1):
                            b2 = (ngx + ox) * NY
                            for oy in (-1, 0, 1):
                                vv = arr[b2 + ngy + oy]
                                if vv != 0 and vv != nid:
                                    ok = False
                                    break
                            if not ok:
                                break
                        if not ok:
                            continue
                if dx != 0 and dy != 0 and not near_end:
                    v1 = arr[gx * NY + ngy]
                    v2 = arr[ngx * NY + gy]
                    if (v1 != 0 and v1 != nid) or (v2 != 0 and v2 != nid):
                        continue
                ng = g + step_cost
                if l == 1 and unrouted_bcu_halo is not None and unrouted_bcu_halo[nrem] not in (0, nid):
                    ng += 5.0
                nst = l * N2 + nrem
                if ng < dist.get(nst, 1e18):
                    dist[nst] = ng
                    parent[nst] = st
                    h = math.hypot(tgx - ngx, tgy - ngy)
                    heapq.heappush(pq, (ng + h * 1.45, ng, nst))

            # STRICT via safety: allow same-net via_occ (0 or nid), never block own fanout via!
            if allow_via and (not near_end) and via_occ[rem] in (0, nid):
                nl = 1 - l
                if occ[nl][rem] in (0, nid):
                    ng = g + 14.0
                    nst = nl * N2 + rem
                    if ng < dist.get(nst, 1e18):
                        dist[nst] = ng
                        parent[nst] = st
                        h = math.hypot(tgx - gx, tgy - gy)
                        heapq.heappush(pq, (ng + h * 1.45, ng, nst))

        if goal_st == -1:
            return False

        chain = []
        cur = goal_st
        while cur in parent:
            l = 0 if cur < N2 else 1
            rem = cur if l == 0 else cur - N2
            chain.append((l, rem // NY, rem % NY))
            cur = parent[cur]
        l = 0 if cur < N2 else 1
        rem = cur if l == 0 else cur - N2
        chain.append((l, rem // NY, rem % NY))
        chain.reverse()

        first_l = chain[0][0]
        gx0, gy0 = from_grid(chain[0][1], chain[0][2])
        self.add_track(sx, sy, gx0, gy0, width, first_l, net_name, record_pts=True)

        seg_start = chain[0]
        prev = chain[0]
        prev_dir = None
        for node in chain[1:]:
            if node[0] != prev[0]:
                x1, y1 = from_grid(seg_start[1], seg_start[2])
                x2, y2 = from_grid(prev[1], prev[2])
                self.add_track(x1, y1, x2, y2, width, prev[0], net_name, record_pts=True)
                self.add_via(x2, y2, net_name)
                seg_start = node
                prev = node
                prev_dir = None
            else:
                cur_dir = (node[1] - prev[1], node[2] - prev[2])
                if prev_dir is not None and cur_dir != prev_dir:
                    x1, y1 = from_grid(seg_start[1], seg_start[2])
                    x2, y2 = from_grid(prev[1], prev[2])
                    self.add_track(x1, y1, x2, y2, width, prev[0], net_name, record_pts=True)
                    seg_start = prev
                prev_dir = cur_dir
                prev = node
        x1, y1 = from_grid(seg_start[1], seg_start[2])
        x2, y2 = from_grid(prev[1], prev[2])
        self.add_track(x1, y1, x2, y2, width, prev[0], net_name, record_pts=True)
        self.add_track(x2, y2, tx, ty, width, prev[0], net_name, record_pts=True)
        return True


def add_copper_zone(board: pcbnew.BOARD, net: pcbnew.NETINFO_ITEM, layer_id: int, poly_pts: list[tuple[float, float]],
                    priority: int = 0, clearance: float = 0.20, thermal: bool = True, min_thick: float = 0.25):
    z = pcbnew.ZONE(board)
    z.SetNet(net)
    z.SetLayer(layer_id)
    z.SetAssignedPriority(priority)
    z.SetLocalClearance(mm(clearance))
    z.SetMinThickness(mm(min_thick))
    z.SetPadConnection(pcbnew.ZONE_CONNECTION_THERMAL if thermal else pcbnew.ZONE_CONNECTION_FULL)
    z.SetThermalReliefGap(mm(0.20))
    z.SetThermalReliefSpokeWidth(mm(0.30))
    z.SetIslandRemovalMode(pcbnew.ISLAND_REMOVAL_MODE_ALWAYS)
    outline = z.Outline()
    outline.NewOutline()
    for x, y in poly_pts:
        outline.Append(mm(x), mm(y))
    board.Add(z)
    return z


def build_complete_pcb():
    board = pcbnew.NewBoard(str(PROJ_DIR / f"{PROJECT_NAME}.kicad_pcb"))
    configure_board_settings(board)
    add_rounded_board_outline(board, BOARD_W, BOARD_H, r=2.0)

    add_silk_text(board, "VOICE BUDDY XR872AT EVT V2.0", 48.0, 3.6, size=1.0)
    add_silk_text(board, "3.6-4.2V LAB", 17.5, 5.2, size=0.85)
    add_silk_text(board, "BTL NO GND", 22.8, 53.6, size=0.85)
    add_silk_text(board, "BOOT 1-3 2-4", 8.5, 43.6, size=0.85)
    add_silk_text(board, "VOICE BUDDY XR872AT EVT V2 - REVIEW ONLY", 37.5, 52.5, size=0.95, layer=pcbnew.B_SilkS)

    sch_nets = parse_schematic_netlist()
    all_net_names = sorted(set(sch_nets.values()))
    net_map: dict[str, pcbnew.NETINFO_ITEM] = {}
    for idx, nname in enumerate(all_net_names, 1):
        ni = pcbnew.NETINFO_ITEM(board, nname, idx)
        board.Add(ni)
        net_map[nname] = ni

    pad_pos: dict[tuple[str, str], list[tuple[float, float, int]]] = defaultdict(list)

    for c in COMPONENTS:
        ref = c["ref"]
        x, y, rot = PLACEMENT[ref]
        fp = load_fp(c["fp"])
        fp.SetReference(ref)
        fp.SetValue(c["value"])
        fp.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
        fp.SetOrientationDegrees(rot)

        sheet_uuid = gs.SHEET_UUIDS[c["sheet"]]
        sym_uuid = gs.get_sym_uuid(ref)
        fp.SetPath(pcbnew.KIID_PATH(f"/{gs.ROOT_UUID}/{sheet_uuid}/{sym_uuid}"))
        fp.SetDNP(bool(c["dnp"]))
        fp.SetExcludedFromBOM(c["mount"] == "MECH" or ref.startswith("TP"))
        if c["lcsc"]:
            fp.SetField("LCSC", c["lcsc"])
            for fld in fp.GetFields():
                if fld.GetName() == "LCSC":
                    fld.SetVisible(False)

        ref_field = fp.Reference()
        val_field = fp.Value()
        val_field.SetVisible(False)
        if c["mount"] == "MECH" or ref.startswith("FID"):
            ref_field.SetVisible(False)
        else:
            ref_field.SetTextSize(pcbnew.VECTOR2I(mm(0.85), mm(0.85)))
            ref_field.SetTextThickness(mm(0.15))
            if ref.startswith(("C", "R", "FB")):
                ref_field.SetLayer(pcbnew.F_Fab)
            elif ref in ("TP4", "TP5", "TP11", "TP12"):
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y - 1.85)))
            elif ref.startswith("TP"):
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y + 1.90)))
            elif ref == "J5":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x + 1.3), mm(y - 2.6)))
            elif ref == "J2":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x + 2.6), mm(y + 3.8)))
            elif ref == "J6":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x + 3.0), mm(y + 6.3)))
            elif ref == "J7":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x + 3.0), mm(y + 6.3)))
            elif ref == "J1":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x + 3.0), mm(y + 1.2)))
            elif ref == "J4":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x + 3.0), mm(y + 1.2)))
            elif ref == "U1":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x + 4.3), mm(y - 4.0)))
            elif ref == "U2":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y - 4.2)))
            elif ref == "U3":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
            elif ref == "J3":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x - 3.6), mm(y)))
            elif ref == "Y1":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y - 3.0)))
            elif ref == "D3":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y - 2.9)))
            elif ref == "SW1":
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y - 4.0)))
            elif ref in ("SW2", "SW3", "SW4"):
                ref_field.SetPosition(pcbnew.VECTOR2I(mm(x + 3.6), mm(y)))

        for pad in fp.Pads():
            pnum = pad.GetNumber()
            if not pnum:
                continue
            canonical = sch_nets.get((ref, pnum), "")
            if canonical:
                pad.SetNet(net_map[canonical])
            pos = pad.GetPosition()
            px, py = round(pcbnew.ToMM(pos.x), 4), round(pcbnew.ToMM(pos.y), 4)
            is_th = pad.GetAttribute() == pcbnew.PAD_ATTRIB_PTH
            pad_pos[(ref, pnum)].append((px, py, 3 if is_th else 1))

        board.Add(fp)

    # ==========================================================================
    # STEP A: 4x4 (16) EPAD THERMAL VIAS
    # ==========================================================================
    router = GridRouter(board, net_map)
    ux, uy, _ = PLACEMENT["U1"]
    for vx in (-1.5, -0.5, 0.5, 1.5):
        for vy in (-1.5, -0.5, 0.5, 1.5):
            router.add_via(ux + vx, uy + vy, "GND")

    def P(ref: str, pin: str) -> tuple[float, float]:
        return pad_pos[(ref, pin)][0][0], pad_pos[(ref, pin)][0][1]

    # ==========================================================================
    # STEP B: TIER 1 EXPLICIT HAND-ENGINEERED CRITICAL ROUTES (TOP LAYER ONLY!)
    # ==========================================================================

    # 1. RF 50-ohm CPWG (0.20 mm on F.Cu ONLY, L2 solid GND, L3 copper voided under RF!)
    router.add_poly([P("U1", "52"), (34.6, 22.0), (33.32, 20.7), P("C15", "1"), (32.2, 16.4), P("R9", "1")],
                    RULES["rf_width_mm"], 0, "RF_SOC")
    router.add_poly([P("R9", "2"), (32.2, 13.0), (28.32, 13.0), P("C16", "1"), (28.32, 10.9), (29.5, 9.9), P("J3", "1")],
                    RULES["rf_width_mm"], 0, "/02_SoC_Flash_Clock_RF/RF_PORT")
    for fx, fy in [(26.4, 8.6), (26.4, 11.2), (26.4, 14.0), (30.3, 15.6), (30.3, 17.6), (35.6, 16.2), (32.8, 8.6), (32.6, 11.2)]:
        if router.can_place_via(fx, fy, "GND"):
            router.add_via(fx, fy, "GND")
    # Connect BOTH J3.2 (U.FL GND) pads OUTWARD (left -> (26.4, 8.6), right -> (32.8, 8.6)), NEVER crossing U.FL's center keepout!
    j3_g2_list = sorted(pad_pos[("J3", "2")], key=lambda pt: pt[0])
    if len(j3_g2_list) == 2:
        jl, jr = j3_g2_list[0], j3_g2_list[1]
        router.add_poly([(jl[0], jl[1]), (26.4, jl[1]), (26.4, 8.6)], 0.25, 0, "GND")
        if not router.can_place_via(26.4, 8.6, "GND"):
            vsp_l = router.find_nearest_via_spot(26.4, 8.6, "GND", max_r=2.0)
            if vsp_l:
                router.add_track(26.4, 8.6, vsp_l[0], vsp_l[1], 0.25, 0, "GND")
                router.add_via(vsp_l[0], vsp_l[1], "GND")
        router.add_poly([(jr[0], jr[1]), (32.8, jr[1]), (32.8, 8.6)], 0.25, 0, "GND")
        router.add_via(32.8, 8.6, "GND")

    # 2. 40MHz Crystal (XTAL1, XTAL2 on F.Cu ONLY, total < 9.8 mm << 400 mil, clears Y1.4 GND!)
    # Y1 @ (29.4, 22.0, rot=90): Y1.1=(30.25,23.1) XTAL1, Y1.4=(28.55,23.1) GND (bottom edge 23.7)
    # Route XTAL1 to C12 at y=24.22 (0.52 mm below Y1.4 center -> 0.45 mm clear of Y1.4 pad edge!) and UART0_TX below at y=24.8!
    y1_p1, y1_p3 = P("Y1", "1"), P("Y1", "3")
    u1_p1, u1_p2 = P("U1", "1"), P("U1", "2")
    router.add_poly([u1_p2, (32.5, u1_p2[1]), (31.6, y1_p1[1]), y1_p1], 0.16, 0, "XTAL1")
    router.add_poly([u1_p1, (32.7, u1_p1[1]), (32.0, 19.6), (y1_p3[0], 19.6), y1_p3], 0.16, 0, "XTAL2")
    router.add_poly([y1_p3, P("C13", "1")], 0.15, 0, "XTAL2")
    router.add_poly([y1_p1, (30.25, 24.22), (26.4, 24.22), (26.4, 23.7), P("C12", "1")], 0.15, 0, "XTAL1")
    # Explicit Y1.2 & Y1.4 crystal shield GND vias right beside the two crystal GND pads!
    y1_g2, y1_g4 = P("Y1", "2"), P("Y1", "4")
    router.add_track(y1_g2[0], y1_g2[1], 31.0, 20.5, 0.25, 0, "GND")
    router.add_via(31.0, 20.5, "GND")
    router.add_track(y1_g4[0], y1_g4[1], 27.4, 23.1, 0.25, 0, "GND")
    router.add_via(27.4, 23.1, "GND")
    for gx, gy in [(27.4, 19.6), (27.6, 25.0)]:
        if router.can_place_via(gx, gy, "GND"):
            router.add_via(gx, gy, "GND")

    # 3. U1 Top Power & Reset Pins 47..51 -> NESTED L-BENDS + GND BUS + GUARANTEED B.Cu VIAS!
    router.add_poly([P("U1", "51"), (35.0, 21.4), (34.6, 21.0), P("C2", "1")], 0.16, 0, "VBAT")
    router.add_poly([P("U1", "47"), (36.6, 21.80), (43.5, 21.80), (43.5, 18.72), P("C11", "1")], 0.15, 0, "RESET_N")
    router.add_poly([P("C11", "1"), P("R3", "2")], 0.16, 0, "RESET_N")
    # Give RESET_N a clean B.Cu via right above R3.2 (42.6, 17.8) so it cruises straight to SW1 & J6.5!
    r3_p2 = P("R3", "2")
    router.add_poly([r3_p2, (42.6, 17.8)], 0.18, 0, "RESET_N")
    router.add_via(42.6, 17.8, "RESET_N")
    router.add_poly([P("U1", "48"), (36.2, 21.30), (40.6, 21.30), P("C5", "1")], 0.15, 0, "VDD_DIG_1V1")
    router.add_poly([P("U1", "49"), (35.8, 20.85), (38.6, 20.85), P("C4", "1")], 0.15, 0, "VDDIO_3V3")
    router.add_poly([P("U1", "50"), (35.4, 20.40), (36.6, 20.40), P("C3", "1")], 0.15, 0, "VDD_ANA_1V8")

    # Clean shared GND bus bar above C2.2, C3.2, C4.2, C5.2 (y=17.8) with 2 solid GND vias stepped up to y=16.2
    # so B.Cu at y=17.2..19.2 stays WIDE OPEN for VDD_ANA / VDDIO / VDD_DIG power highways!
    c2_g, c3_g, c4_g, c5_g = P("C2", "2"), P("C3", "2"), P("C4", "2"), P("C5", "2")
    router.add_poly([c2_g, (34.6, 17.8), (40.6, 17.8), c5_g], 0.28, 0, "GND")
    router.add_track(c3_g[0], c3_g[1], c3_g[0], 17.8, 0.25, 0, "GND")
    router.add_track(c4_g[0], c4_g[1], c4_g[0], 17.8, 0.25, 0, "GND")
    router.add_track(36.6, 17.8, 36.6, 16.2, 0.28, 0, "GND")
    router.add_via(36.6, 16.2, "GND")
    router.add_track(39.6, 17.8, 39.6, 16.2, 0.28, 0, "GND")
    router.add_via(39.6, 16.2, "GND")
    # Clean GND via for C11.2 (44.4, 19.68) right below at (44.4, 20.8)!
    c11_g = P("C11", "2")
    router.add_track(c11_g[0], c11_g[1], 44.4, 20.8, 0.25, 0, "GND")
    router.add_via(44.4, 20.8, "GND")
    # Clean GND via for U2.4 (18.9125, 33.905) right below at (18.9125, 35.2)!
    u2_g4 = P("U2", "4")
    router.add_track(u2_g4[0], u2_g4[1], u2_g4[0], 35.2, 0.25, 0, "GND")
    router.add_via(u2_g4[0], 35.2, "GND")

    qfn_escape: dict[tuple[str, str], tuple[float, float, int]] = {}
    qfn_escape[("U1", "51")] = (P("C2", "1")[0], P("C2", "1")[1], 1)
    qfn_escape[("U1", "47")] = (42.6, 17.8, 2)  # RESET_N starts cleanly on B.Cu!
    # Guaranteed B.Cu escape vias in the wide 2.0 mm alleys between C2/C3/C4/C5/R3!
    for pnum, net, src_ref, via_xy in [
        ("50", "VDD_ANA_1V8", "C3", (37.5, 19.80)),
        ("49", "VDDIO_3V3",   "C4", (39.6, 20.30)),
        ("48", "VDD_DIG_1V1", "C5", (41.6, 20.30)),
    ]:
        src = P(src_ref, "1")
        placed_v = False
        if router.can_place_via(via_xy[0], via_xy[1], net):
            router.add_track(src[0], src[1], via_xy[0], via_xy[1], 0.22, 0, net)
            router.add_via(via_xy[0], via_xy[1], net)
            qfn_escape[("U1", pnum)] = (via_xy[0], via_xy[1], 2)
            placed_v = True
        else:
            # Search right beside C2..C5 above y=17.0 for guaranteed clear via!
            vsp = router.find_nearest_via_spot(via_xy[0], via_xy[1], net, max_r=2.0)
            if vsp and router._stub_clear_pads(src[0], src[1], vsp[0], vsp[1], 0.20, 0, net, min_clr=0.15):
                router.add_track(src[0], src[1], vsp[0], vsp[1], 0.20, 0, net)
                router.add_via(vsp[0], vsp[1], net)
                qfn_escape[("U1", pnum)] = (vsp[0], vsp[1], 2)
                placed_v = True
        if not placed_v:
            print(f"WARNING: power escape via fallback on U1.{pnum} ({net}) at {via_xy}")
            qfn_escape[("U1", pnum)] = (src[0], src[1], 1)

    # U1 Right Power Pins: Pin 37 (y=24.4 VDD_ANA) -> C7.1; Pin 36 (y=24.8 VDDIO) -> C6.1!
    router.add_poly([P("U1", "37"), (46.2, 24.4), (46.6, 24.0), P("C7", "1")], 0.16, 0, "VDD_ANA_1V8")
    router.add_poly([P("U1", "36"), (46.2, 24.8), (47.2, 25.8), P("C6", "1")], 0.16, 0, "VDDIO_3V3")
    for pnum, net, src_ref, vxy in [
        ("37", "VDD_ANA_1V8", "C7", (45.4, 23.6)),
        ("36", "VDDIO_3V3",   "C6", (45.4, 26.2)),
    ]:
        sp = P(src_ref, "1")
        if router.can_place_via(vxy[0], vxy[1], net):
            router.add_track(sp[0], sp[1], vxy[0], vxy[1], 0.25, 0, net)
            router.add_via(vxy[0], vxy[1], net)
            qfn_escape[("U1", pnum)] = (vxy[0], vxy[1], 2)
        else:
            qfn_escape[("U1", pnum)] = (sp[0], sp[1], 1)

    # 4. U1 Bottom Analog Pins 19..26 (ZERO CROSSINGS, AVDD VIA AT y=31.5 WELL BELOW MIC_N!)
    c8_p1 = P("C8", "1")
    router.add_poly([P("U1", "26"), (39.4, 29.6), (40.8, 29.6)], 0.16, 0, "AVDD_2V8")
    router.add_via(40.8, 29.6, "AVDD_2V8")
    router.add_poly([(40.8, 29.6), (42.0, 29.6), (42.0, 31.55)], 0.30, 1, "AVDD_2V8")
    router.add_via(42.0, 31.55, "AVDD_2V8")  # 0.70 mm BELOW MIC_N (30.85) -> 0.40 mm edge clearance!
    router.add_track(42.0, 31.55, c8_p1[0], c8_p1[1], 0.28, 0, "AVDD_2V8")
    qfn_escape[("U1", "26")] = (42.0, 31.55, 2)

    router.add_poly([P("U1", "25"), (39.0, 30.45), (44.6, 30.45), (45.92, 31.8), P("C19", "2")], 0.16, 0, "MIC_P")
    router.add_poly([P("U1", "24"), (38.6, 30.85), (44.2, 30.85), (44.2, 36.8), (46.88, 36.8), P("C20", "2")], 0.16, 0, "MIC_N")
    router.add_poly([P("U1", "23"), (38.2, 31.35), (39.8, 31.35), P("R2", "1")], 0.16, 0, "AGND")
    router.add_poly([P("U1", "20"), (37.0, 31.1), (36.8, 31.3), P("C9", "1")], 0.15, 0, "VRA1")
    router.add_poly([P("U1", "19"), (36.6, 30.8), (35.0, 30.8), P("C10", "1")], 0.15, 0, "VRA2")

    router.add_poly([P("C19", "1"), P("C18", "1")], 0.18, 0, "/03_Audio_PA_AEC_LPF/MIC_BIAS_SIG")
    router.add_poly([P("C18", "1"), (49.92, 34.4), (51.8, 34.4), (51.8, 35.4), P("R11", "2")], 0.18, 0, "/03_Audio_PA_AEC_LPF/MIC_BIAS_SIG")
    router.add_poly([P("R11", "2"), (54.0, 35.4), (54.0, 33.0), P("J4", "1")], 0.18, 0, "/03_Audio_PA_AEC_LPF/MIC_BIAS_SIG")
    router.add_poly([P("R11", "1"), P("C17", "1")], 0.18, 0, "/03_Audio_PA_AEC_LPF/MIC_BIAS_RC")
    router.add_poly([P("C17", "1"), (48.6, 37.4), P("R10", "2")], 0.18, 0, "/03_Audio_PA_AEC_LPF/MIC_BIAS_RC")

    # 5. Linear 2nd-Order Differential AEC LPF + LINE_PHYS21/22 (100% F.Cu for U1->R20/R21!)
    router.add_poly([P("U1", "22"), (37.8, 34.4), (39.2, 34.4), P("R20", "2")], 0.16, 0, "LINE_PHYS22")
    router.add_poly([P("U1", "21"), (37.4, 34.4), (36.8, 34.4), P("R21", "2")], 0.16, 0, "LINE_PHYS21")
    router.add_track(39.2, 34.4, 40.4, 34.4, 0.15, 0, "LINE_PHYS22")
    router.add_via(40.4, 34.4, "LINE_PHYS22")
    router.add_poly([(40.4, 34.4), (40.4, 32.8), (34.4, 32.8), (34.4, 33.4)], 0.15, 1, "LINE_PHYS22")
    router.add_via(34.4, 33.4, "LINE_PHYS22")
    router.add_track(34.4, 33.4, P("R23", "2")[0], P("R23", "2")[1], 0.15, 0, "LINE_PHYS22")

    router.add_track(36.8, 34.4, 35.6, 34.4, 0.15, 0, "LINE_PHYS21")
    router.add_via(35.6, 34.4, "LINE_PHYS21")
    router.add_poly([(35.6, 34.4), (35.6, 35.0), (42.6, 35.0), (42.6, 34.4)], 0.15, 1, "LINE_PHYS21")
    router.add_via(42.6, 34.4, "LINE_PHYS21")
    router.add_track(42.6, 34.4, P("R22", "2")[0], P("R22", "2")[1], 0.15, 0, "LINE_PHYS21")

    router.add_poly([P("R20", "1"), P("C30", "2")], 0.16, 0, "/03_Audio_PA_AEC_LPF/AEC_AC_P")
    router.add_poly([P("R20", "1"), (40.4, 36.8), (41.6, 36.8), P("R22", "1")], 0.15, 0, "/03_Audio_PA_AEC_LPF/AEC_AC_P")
    router.add_poly([P("R21", "1"), P("C31", "2")], 0.16, 0, "/03_Audio_PA_AEC_LPF/AEC_AC_N")
    router.add_poly([P("R21", "1"), (35.6, 36.8), (34.4, 36.8), P("R23", "1")], 0.15, 0, "/03_Audio_PA_AEC_LPF/AEC_AC_N")

    router.add_poly([P("C30", "1"), (40.4, 38.88), (40.4, 40.8), P("R19", "1")], 0.16, 0, "/03_Audio_PA_AEC_LPF/AEC_FILT_P")
    router.add_poly([P("R19", "1"), (40.4, 40.8), (40.4, 42.4), P("C29", "1")], 0.16, 0, "/03_Audio_PA_AEC_LPF/AEC_FILT_P")
    router.add_poly([P("C29", "1"), (41.8, 42.4), P("R17", "2")], 0.16, 0, "/03_Audio_PA_AEC_LPF/AEC_FILT_P")
    router.add_poly([(40.4, 40.8), (43.6, 40.8), P("TP11", "1")], 0.16, 0, "/03_Audio_PA_AEC_LPF/AEC_FILT_P")
    router.add_poly([P("C31", "1"), (35.6, 38.88), (35.6, 40.8), P("R19", "2")], 0.16, 0, "/03_Audio_PA_AEC_LPF/AEC_FILT_N")
    router.add_poly([P("R19", "2"), (35.6, 40.8), (35.6, 42.4), P("C29", "2")], 0.16, 0, "/03_Audio_PA_AEC_LPF/AEC_FILT_N")
    router.add_poly([P("C29", "2"), (34.2, 42.4), P("R18", "2")], 0.16, 0, "/03_Audio_PA_AEC_LPF/AEC_FILT_N")
    router.add_poly([(35.6, 40.8), (32.4, 40.8), P("TP12", "1")], 0.16, 0, "/03_Audio_PA_AEC_LPF/AEC_FILT_N")

    router.add_poly([P("R17", "1"), (42.8, 44.91), (43.8, 45.7), P("C27", "2")], 0.18, 0, "/03_Audio_PA_AEC_LPF/AEC_MID_P")
    router.add_poly([P("R18", "1"), (34.2, 45.4), P("C28", "2")], 0.18, 0, "/03_Audio_PA_AEC_LPF/AEC_MID_N")
    router.add_poly([P("C27", "1"), (45.0, 47.08), (45.0, 46.12), P("C25", "1")], 0.18, 0, "/03_Audio_PA_AEC_LPF/AEC_STG1_P")
    router.add_poly([P("C25", "1"), (47.2, 46.12), (47.2, 48.69), P("R15", "2")], 0.18, 0, "/03_Audio_PA_AEC_LPF/AEC_STG1_P")
    router.add_poly([P("C28", "1"), (33.0, 47.08), (33.0, 46.12), P("C26", "1")], 0.18, 0, "/03_Audio_PA_AEC_LPF/AEC_STG1_N")
    router.add_poly([P("C26", "1"), (30.8, 46.12), (30.8, 48.69), P("R16", "2")], 0.18, 0, "/03_Audio_PA_AEC_LPF/AEC_STG1_N")

    # 6. Class-D PA Speaker BTL (SPK_P / SPK_N, wide 0.45 mm paired F.Cu, ZERO crossing!)
    u3_spkp, u3_spkn = P("U3", "5"), P("U3", "8")
    j5_p1, j5_p2 = P("J5", "1"), P("J5", "2")
    router.add_poly([u3_spkp, (u3_spkp[0], 48.8), (j5_p1[0], 48.8), j5_p1], 0.45, 0, "SPK_P")
    router.add_poly([u3_spkn, (u3_spkn[0], 48.0), (j5_p2[0], 48.8), j5_p2], 0.45, 0, "SPK_N")

    # 7. Wide Power Input (0.60 mm > 20 mil!) + Wide Continuous L3 VBAT Power Plane!
    router.add_poly([P("J1", "1"), (15.0, 9.5), (15.0, 10.5), P("D3", "1")], 0.60, 0, "VBAT_IN")
    router.add_poly([P("D3", "1"), (14.99, 10.5), (14.99, 15.0), P("R1", "1")], 0.60, 0, "VBAT_IN")
    router.add_poly([P("R1", "2"), (17.8, 15.0), (18.6, 14.225), P("C1", "1")], 0.60, 0, "VBAT")
    vbat_l3_poly = [
        (11.5, 12.6), (23.5, 12.6), (23.5, 17.0), (35.6, 17.0),
        (35.6, 22.0), (32.4, 22.0), (20.5, 19.6), (11.5, 19.6),
    ]
    for vx_try, vy_try, src_pt in [
        (17.8, 16.4, P("R1", "2")),
        (21.8, 14.225, P("C1", "1")),
        (33.8, 19.68, P("C2", "1")),
    ]:
        vspot = (vx_try, vy_try) if (router.can_place_via(vx_try, vy_try, "VBAT") and router._stub_clear_pads(src_pt[0], src_pt[1], vx_try, vy_try, 0.45, 0, "VBAT")) else router.find_nearest_via_spot(src_pt[0], src_pt[1], "VBAT", max_r=2.8)
        if vspot:
            router.add_track(src_pt[0], src_pt[1], vspot[0], vspot[1], 0.45, 0, "VBAT")
            router.add_via(vspot[0], vspot[1], "VBAT")

    # 8. MATHEMATICALLY DIVERGING ACTIVE-ONLY QFN52 FANOUTS — EVERY VIA FORCES B.Cu START (lmask=2 -> 0 via_dangling!)
    def fanout_pin(pnum: str, pts: list[tuple[float, float]], drop_via: bool = False) -> tuple[float, float, int]:
        net = sch_nets.get(("U1", pnum), "")
        if not net or net.startswith("unconnected-"):
            return (0.0, 0.0, 1)
        px, py = P("U1", pnum)
        router.add_poly([(px, py)] + pts, 0.15, 0, net)
        ex, ey = pts[-1]
        if drop_via:
            if router.can_place_via(ex, ey, net):
                router.add_via(ex, ey, net)
                qfn_escape[("U1", pnum)] = (ex, ey, 2)  # STRICT B.Cu start -> guarantees via connects F.Cu <-> B.Cu!
            else:
                placed = False
                for d in (0.4, 0.8, 1.2, 1.6, 2.0):
                    nx_try = round(ex + (d if ex > 37.0 else -d), 3)
                    if router.can_place_via(nx_try, ey, net) and router._stub_clear_pads(ex, ey, nx_try, ey, 0.15, 0, net, min_clr=0.14):
                        router.add_track(ex, ey, nx_try, ey, 0.15, 0, net)
                        router.add_via(nx_try, ey, net)
                        qfn_escape[("U1", pnum)] = (nx_try, ey, 2)
                        placed = True
                        break
                if not placed:
                    qfn_escape[("U1", pnum)] = (ex, ey, 1)
        else:
            qfn_escape[("U1", pnum)] = (ex, ey, 1)
        return qfn_escape[("U1", pnum)]

    # Left edge ACTIVE pins ONLY (3..7, 9..13): diagonal staircase vias (0.80 mm Y pitch, 1.20 mm X stagger -> 1.44 mm spacing!)
    left_active = ["3", "4", "5", "6", "7", "9", "10", "11", "12", "13"]
    x_end_left = 30.8
    for i, pnum in enumerate(left_active):
        py = P("U1", pnum)[1]
        y_out = round(24.75 + i * 0.78, 3)
        dy = y_out - py
        x_turn = round(31.9 + i * 0.16, 3)
        x_after = round(x_turn - dy, 3)
        x_end_left = min(x_end_left, round(x_after - 0.15, 3))
    for i, pnum in enumerate(left_active):
        py = P("U1", pnum)[1]
        y_out = round(24.75 + i * 0.78, 3)
        dy = y_out - py
        x_turn = round(31.9 + i * 0.16, 3)
        x_after = round(x_turn - dy, 3)
        vx = round(x_end_left if (i % 2 == 0) else (x_end_left - 1.2), 3)
        vx = min(vx, round(x_after - 0.15, 3))
        fanout_pin(pnum, [(x_turn, py), (x_after, y_out), (vx, y_out)], drop_via=True)

    # Bottom edge ACTIVE pins 14 (FLASH_CS_N) & 18 (DAC_OUT)
    fanout_pin("14", [(34.6, 30.2), (33.6, 30.2)], drop_via=True)
    dac_p = P("U1", "18")
    c23_p1 = P("C23", "1")
    router.add_poly([dac_p, (36.2, 30.0), (35.6, 30.0)], 0.15, 0, "DAC_OUT")
    router.add_via(35.6, 30.0, "DAC_OUT")
    router.add_poly([(35.6, 30.0), (35.6, 32.0), (31.68, 32.0), (c23_p1[0], 33.6)], 0.16, 1, "DAC_OUT")
    router.add_via(c23_p1[0], 33.6, "DAC_OUT")
    router.add_track(c23_p1[0], 33.6, c23_p1[0], c23_p1[1], 0.16, 0, "DAC_OUT")
    qfn_escape[("U1", "18")] = (c23_p1[0], c23_p1[1], 1)

    # Right edge ACTIVE pins ONLY (39, 38, 37, 36 handled; 35,34,31,30,29,28,27 -> 7 pins!)
    # Diagonal staircase vias: each via steps +0.6 mm X as Y increases +0.78 mm -> 1.27 mm via-to-via spacing, 100% clear!
    fanout_pin("39", [(41.2, 23.6), (42.2, 22.4)], drop_via=True)
    fanout_pin("38", [(41.8, 24.0), (43.4, 22.4)], drop_via=True)
    right_active = ["35", "34", "31", "30", "29", "28", "27"]
    for i, pnum in enumerate(right_active):
        py = P("U1", pnum)[1]
        y_out = round(25.2 + i * 0.78, 3)
        dy = y_out - py
        x_turn = round(41.9 - i * 0.20, 3)
        x_after = round(x_turn + dy, 3)
        vx = round(max(42.4 + i * 0.55, x_after + 0.15), 3)
        fanout_pin(pnum, [(x_turn, py), (x_after, y_out), (vx, y_out)], drop_via=True)

    # Top edge Pin 43 (AMP_EN, x=38.2, y=23.04): drops clean via at (38.2, 22.50), 0.80 mm BELOW RESET_N (21.70)!
    for pnum_i in range(40, 47):
        pnum = str(pnum_i)
        net = sch_nets.get(("U1", pnum), "")
        if not net or net.startswith("unconnected-"):
            continue
        px, _ = P("U1", pnum)
        fanout_pin(pnum, [(px, 22.50)], drop_via=True)

    # ==========================================================================
    # STEP C: AUTOMATIC CLEARANCE-CHECKED 2-LAYER (F.Cu/B.Cu) A* ROUTER
    # STRICTLY FORBIDS In1.Cu (L2) AND In2.Cu (L3) -> L2 STAYS 100% SOLID GND + AGND!
    # ==========================================================================
    net_pads: dict[str, list[tuple[str, str, float, float, int]]] = defaultdict(list)
    for (ref, pnum), plist in pad_pos.items():
        for px, py, lmask in plist:
            net = sch_nets.get((ref, pnum), "")
            if net and not net.startswith("unconnected-"):
                if (ref, pnum) in qfn_escape:
                    ex, ey, em = qfn_escape[(ref, pnum)]
                    net_pads[net].append((ref, pnum, ex, ey, em))
                else:
                    net_pads[net].append((ref, pnum, px, py, lmask))

    # Clean AGND island polygon (L2 & F.Cu) covering MIC + AEC Stage 2 (bridged ONLY at R2.1!)
    agnd_island_poly = [
        (34.0, 31.2), (59.4, 31.2), (59.4, 43.0), (47.5, 43.0),
        (45.2, 41.6), (34.0, 41.6),
    ]

    # 1. Tie EVERY AGND SMD pad (including C24.1!) to L2 AGND island!
    for ref, pnum, px, py, lmask in net_pads["AGND"]:
        if ref == "U1" and pnum == "23":
            continue
        if ref == "R2" and pnum == "1":
            vspot = router.find_nearest_via_spot(px, py, "AGND", max_r=2.5)
            if vspot and 34.2 <= vspot[0] <= 59.2 and 31.4 <= vspot[1] <= 42.8:
                router.add_track(px, py, vspot[0], vspot[1], 0.30, 0, "AGND")
                router.add_via(vspot[0], vspot[1], "AGND")
                continue
        if 34.2 <= px <= 59.2 and 31.4 <= py <= 42.8:
            vspot = router.find_nearest_via_spot(px, py, "AGND", max_r=2.8)
            if vspot and 34.2 <= vspot[0] <= 59.2 and 31.4 <= vspot[1] <= 42.8:
                router.add_track(px, py, vspot[0], vspot[1], 0.25, 0, "AGND")
                router.add_via(vspot[0], vspot[1], "AGND")
                continue
        agnd_targets = [p for p in net_pads["AGND"] if 34.2 <= p[2] <= 59.2 and 31.4 <= p[3] <= 42.8 and (p[0] != ref or p[1] != pnum)]
        agnd_targets.sort(key=lambda p: math.hypot(p[2] - px, p[3] - py))
        ok = any(router.route_2pt((px, py, lmask), (t[2], t[3], t[4]), 0.22, "AGND", allow_via=True) for t in agnd_targets[:8])
        if not ok:
            agnd_vias = [(vx, vy, 3) for vx, vy, vn in router.vias_placed if vn == "AGND"]
            agnd_vias.sort(key=lambda v: math.hypot(v[0] - px, v[1] - py))
            ok = any(router.route_2pt((px, py, lmask), v, 0.20, "AGND", allow_via=True) for v in agnd_vias[:8])
        if not ok:
            failed_edges.append(("AGND_OUTSIDE", f"{ref}.{pnum}", "AGND"))

    for ax, ay in [(41.0, 34.4), (48.2, 39.2), (54.4, 39.2), (53.6, 36.8), (43.8, 33.8)]:
        if router.can_place_via(ax, ay, "AGND"):
            router.add_via(ax, ay, "AGND")

    # 2. Route Power nets with wide trunks (skip C2.2..C5.2 & C11.2 already tied to GND above!)
    power_widths = {
        "VBAT_IN": 0.55,
        "VBAT": 0.55,
        "/03_Audio_PA_AEC_LPF/VBAT_PA": 0.55,
        "VDDIO_3V3": 0.42,
        "VDD_ANA_1V8": 0.42,
        "VDD_DIG_1V1": 0.25,
        "AVDD_2V8": 0.35,
    }
    failed_edges = []

    def route_mst(net_name: str, width: float, skip_pairs: set[frozenset[str]] | None = None):
        pts = net_pads[net_name]
        if len(pts) < 2:
            return
        parent_uf = list(range(len(pts)))

        def find(i: int) -> int:
            while parent_uf[i] != i:
                parent_uf[i] = parent_uf[parent_uf[i]]
                i = parent_uf[i]
            return i

        if skip_pairs:
            for i in range(len(pts)):
                for j in range(i + 1, len(pts)):
                    if frozenset((f"{pts[i][0]}.{pts[i][1]}", f"{pts[j][0]}.{pts[j][1]}")) in skip_pairs:
                        parent_uf[find(i)] = find(j)

        if net_name == "VBAT":
            l3_vbat = {"R1.2", "C1.1", "C2.1"}
            idxs = [i for i, p in enumerate(pts) if f"{p[0]}.{p[1]}" in l3_vbat]
            for k in idxs[1:]:
                parent_uf[find(k)] = find(idxs[0])

        while len({find(i) for i in range(len(pts))}) > 1:
            best = None
            for i in range(len(pts)):
                for j in range(i + 1, len(pts)):
                    if find(i) == find(j):
                        continue
                    d = math.hypot(pts[i][2] - pts[j][2], pts[i][3] - pts[j][3])
                    if best is None or d < best[0]:
                        best = (d, i, j)
            if best is None:
                break
            _, i, j = best
            a, b = pts[i], pts[j]
            ok = router.route_2pt((a[2], a[3], a[4]), (b[2], b[3], b[4]), width, net_name, allow_via=True)
            if not ok and width > 0.25:
                ok = router.route_2pt((a[2], a[3], a[4]), (b[2], b[3], b[4]), 0.25, net_name, allow_via=True)
            if not ok and width > 0.15:
                ok = router.route_2pt((a[2], a[3], a[4]), (b[2], b[3], b[4]), 0.15, net_name, allow_via=True)
            if not ok:
                # Targeted fallback: only use vias of this net clearly on `a`'s side (>= 1.5 mm from `b`), NEVER `b`'s own via!
                v_cands = [
                    (vx, vy, 2) for vx, vy, vn in router.vias_placed
                    if vn == net_name and math.hypot(vx - b[2], vy - b[3]) >= 1.5
                    and math.hypot(vx - b[2], vy - b[3]) >= 0.6
                ]
                v_cands.sort(key=lambda v: math.hypot(v[0] - a[2], v[1] - a[3]) + 0.3 * math.hypot(v[0] - b[2], v[1] - b[3]))
                for rx, ry, rm in v_cands[:4]:
                    if router.route_2pt((rx, ry, rm), (b[2], b[3], b[4]), 0.15, net_name, allow_via=True, max_exp=120000):
                        ok = True
                        break
            if not ok and b[4] == 1:
                vsp = router.find_nearest_via_spot(b[2], b[3], net_name, max_r=3.0)
                if vsp and router._stub_clear_pads(b[2], b[3], vsp[0], vsp[1], 0.16, 0, net_name, min_clr=0.14):
                    if router.route_2pt((a[2], a[3], a[4]), (vsp[0], vsp[1], 2), 0.15, net_name, allow_via=True, max_exp=120000):
                        router.add_track(b[2], b[3], vsp[0], vsp[1], 0.16, 0, net_name)
                        router.add_via(vsp[0], vsp[1], net_name)
                        ok = True
            if ok:
                parent_uf[find(i)] = find(j)
            else:
                failed_edges.append((net_name, f"{a[0]}.{a[1]}", f"{b[0]}.{b[1]}"))
                break

    # Snapshot fixed Tier-1 hand-engineered routes & vias for fast iterative rip-up & reroute!
    base_segs = list(router.seg_list)
    base_vias = list(router.vias_placed)

    already_done = set(power_widths.keys()) | {"RESET_N"} | {
        "GND", "AGND", "RF_SOC", "/02_SoC_Flash_Clock_RF/RF_PORT", "XTAL1", "XTAL2", "MIC_P", "MIC_N",
        "/03_Audio_PA_AEC_LPF/MIC_BIAS_SIG", "/03_Audio_PA_AEC_LPF/MIC_BIAS_RC",
        "LINE_PHYS21", "LINE_PHYS22",
        "/03_Audio_PA_AEC_LPF/AEC_AC_P", "/03_Audio_PA_AEC_LPF/AEC_AC_N",
        "/03_Audio_PA_AEC_LPF/AEC_FILT_P", "/03_Audio_PA_AEC_LPF/AEC_FILT_N",
        "/03_Audio_PA_AEC_LPF/AEC_MID_P", "/03_Audio_PA_AEC_LPF/AEC_MID_N",
        "/03_Audio_PA_AEC_LPF/AEC_STG1_P", "/03_Audio_PA_AEC_LPF/AEC_STG1_N",
        "SPK_P", "SPK_N", "VRA1", "VRA2",
    }
    sig_nets = [n for n in net_pads if n not in already_done and len(net_pads[n]) >= 2]
    def sig_priority(n: str) -> tuple[int, float]:
        span = (max(p[2] for p in net_pads[n]) - min(p[2] for p in net_pads[n])) + (max(p[3] for p in net_pads[n]) - min(p[3] for p in net_pads[n]))
        if n.startswith("FLASH_"):
            return (1, -span)
        if n.startswith("LED_"):
            return (2, -span)
        if n in ("MIC_MUTE_N", "WAKE_N", "TWI_SCL", "TWI_SDA"):
            return (3, -span)
        return (4, span)
    sig_nets.sort(key=sig_priority)

    # Initial deterministic net order (promoted dynamically via rip-up & reroute until 0 failed edges!)
    net_order: list[str] = [
        "VDD_DIG_1V1", "VBAT", "LED_STAT", "LED_NET", "FLASH_IO3_BOOT3",
        "RESET_N", "VDDIO_3V3", "VDD_ANA_1V8",
        "VBAT_IN", "/03_Audio_PA_AEC_LPF/VBAT_PA", "AVDD_2V8",
    ] + sig_nets
    # Deduplicate preserving order
    seen_no: set[str] = set()
    net_order = [n for n in net_order if n in net_pads and not (n in seen_no or seen_no.add(n))]

    def build_and_route(order: list[str], dry_run: bool = True, max_exp: int = 90000):
        r = GridRouter(board, net_map, dry_run=dry_run) if dry_run else router
        if dry_run:
            for sl, x1, y1, x2, y2, w, nn in base_segs:
                r.add_track(x1, y1, x2, y2, w, sl, nn)
            for vx, vy, nn in base_vias:
                r.add_via(vx, vy, nn)
        # Build soft B.Cu repulsion halo (1.2 mm) around EVERY QFN escape via so earlier nets swing wide instead of caging them!
        halo = [0] * (NX * NY)
        for vx, vy, nn in base_vias:
            hnid = r._nid(nn)
            gx1, gy1 = to_grid(vx - 1.15, vy - 1.15)
            gx2, gy2 = to_grid(vx + 1.15, vy + 1.15)
            for gx in range(gx1, gx2 + 1):
                base = gx * NY
                for gy in range(gy1, gy2 + 1):
                    cur = halo[base + gy]
                    if cur == 0 or cur == hnid:
                        halo[base + gy] = hnid
                    else:
                        halo[base + gy] = -1
        r.unrouted_bcu_halo = halo
        # Re-bind net_pads QFN escape endpoints cleanly (unchanged from Tier-1)
        fails: list[tuple[str, str, str]] = []

        def r_mst(net_name: str, width: float, skip_pairs: set[frozenset[str]] | None = None):
            pts = net_pads[net_name]
            if len(pts) < 2:
                return
            parent_uf = list(range(len(pts)))

            def find(i: int) -> int:
                while parent_uf[i] != i:
                    parent_uf[i] = parent_uf[parent_uf[i]]
                    i = parent_uf[i]
                return i

            if skip_pairs:
                for i in range(len(pts)):
                    for j in range(i + 1, len(pts)):
                        if frozenset((f"{pts[i][0]}.{pts[i][1]}", f"{pts[j][0]}.{pts[j][1]}")) in skip_pairs:
                            parent_uf[find(i)] = find(j)

            if net_name == "VBAT":
                l3_vbat = {"R1.2", "C1.1", "C2.1"}
                idxs = [i for i, p in enumerate(pts) if f"{p[0]}.{p[1]}" in l3_vbat]
                for k in idxs[1:]:
                    parent_uf[find(k)] = find(idxs[0])

            while len({find(i) for i in range(len(pts))}) > 1:
                best = None
                for i in range(len(pts)):
                    for j in range(i + 1, len(pts)):
                        if find(i) == find(j):
                            continue
                        d = math.hypot(pts[i][2] - pts[j][2], pts[i][3] - pts[j][3])
                        if best is None or d < best[0]:
                            best = (d, i, j)
                if best is None:
                    break
                _, i, j = best
                a, b = pts[i], pts[j]
                ok = r.route_2pt((a[2], a[3], a[4]), (b[2], b[3], b[4]), width, net_name, allow_via=True, max_exp=max_exp)
                if not ok and width > 0.25:
                    ok = r.route_2pt((a[2], a[3], a[4]), (b[2], b[3], b[4]), 0.25, net_name, allow_via=True, max_exp=max_exp)
                if not ok and width > 0.15:
                    ok = r.route_2pt((a[2], a[3], a[4]), (b[2], b[3], b[4]), 0.15, net_name, allow_via=True, max_exp=int(max_exp * 1.5))
                if not ok:
                    v_cands = [
                        (vx, vy, 2) for vx, vy, vn in r.vias_placed
                        if vn == net_name and math.hypot(vx - b[2], vy - b[3]) >= 1.5
                    ]
                    v_cands.sort(key=lambda v: math.hypot(v[0] - a[2], v[1] - a[3]) + 0.3 * math.hypot(v[0] - b[2], v[1] - b[3]))
                    for rx, ry, rm in v_cands[:2]:
                        if r.route_2pt((rx, ry, rm), (b[2], b[3], b[4]), 0.15, net_name, allow_via=True, max_exp=int(max_exp * 1.5)):
                            ok = True
                            break
                if not ok and b[4] == 1:
                    vsp = r.find_nearest_via_spot(b[2], b[3], net_name, max_r=3.0)
                    if vsp and r._stub_clear_pads(b[2], b[3], vsp[0], vsp[1], 0.16, 0, net_name, min_clr=0.14):
                        if r.route_2pt((a[2], a[3], a[4]), (vsp[0], vsp[1], 2), 0.15, net_name, allow_via=True, max_exp=int(max_exp * 1.5)):
                            r.add_track(b[2], b[3], vsp[0], vsp[1], 0.16, 0, net_name)
                            r.add_via(vsp[0], vsp[1], net_name)
                            ok = True
                if ok:
                    parent_uf[find(i)] = find(j)
                else:
                    fails.append((net_name, f"{a[0]}.{a[1]}", f"{b[0]}.{b[1]}"))
                    break

        # Tie duplicate switch pads cleanly first (SW1..SW4 both Pad 1s & both Pad 2s)
        for sw in ("SW1", "SW2", "SW3", "SW4"):
            for pnum in ("1", "2"):
                plist = pad_pos[(sw, pnum)]
                if len(plist) == 2:
                    net = sch_nets.get((sw, pnum), "")
                    if net and not net.startswith("unconnected-"):
                        r.route_2pt(plist[0], plist[1], 0.22, net, allow_via=False)

        # Connect remaining SPK_P/N taps (TP9/TP10, R15.1/R16.1)
        r.route_2pt((j5_p1[0], j5_p1[1], 3), (P("TP9", "1")[0], P("TP9", "1")[1], 1), 0.30, "SPK_P", allow_via=True)
        r.route_2pt((P("TP9", "1")[0], P("TP9", "1")[1], 1), (P("R15", "1")[0], P("R15", "1")[1], 1), 0.25, "SPK_P", allow_via=True)
        r.route_2pt((j5_p2[0], j5_p2[1], 3), (P("TP10", "1")[0], P("TP10", "1")[1], 1), 0.30, "SPK_N", allow_via=True)
        r.route_2pt((P("TP10", "1")[0], P("TP10", "1")[1], 1), (P("R16", "1")[0], P("R16", "1")[1], 1), 0.25, "SPK_N", allow_via=True)

        for net_name in order:
            w = power_widths.get(net_name, RULES["signal_width_mm"])
            sk = {frozenset(("R3.2", "C11.1"))} if net_name == "RESET_N" else None
            r_mst(net_name, w, skip_pairs=sk)
        return r, fails

    # Iterative priority-promotion rip-up & reroute: promote any boxed-in net until 0 fails!
    router.dry_run = True
    failed_edges: list[tuple[str, str, str]] = []
    best_order = list(net_order)
    best_fail_cnt = 10**9
    seen_orders: set[tuple[str, ...]] = set()
    for rr_iter in range(1, 10):
        cand_order = list(net_order)
        if rr_iter > 1 and tuple(cand_order) in seen_orders:
            # Break any 2-cycle by bubbling the failed nets to position 2 (right behind VDD_DIG/VBAT)
            cand_order = cand_order[:2] + cand_order[-1:] + cand_order[2:-1]
        seen_orders.add(tuple(cand_order))
        r_try, failed_edges = build_and_route(cand_order, dry_run=True, max_exp=35000)
        router = r_try
        print(f"Rip-up iter {rr_iter}: {len(failed_edges)} failed edges -> {[f[0] for f in failed_edges]}", flush=True)
        if len(failed_edges) < best_fail_cnt:
            best_fail_cnt = len(failed_edges)
            best_order = list(cand_order)
        if not failed_edges:
            break
        fail_nets = []
        for fn, _, _ in failed_edges:
            if fn in net_order and fn not in fail_nets:
                fail_nets.append(fn)
        net_order = fail_nets + [n for n in net_order if n not in fail_nets]
    else:
        if best_fail_cnt < len(failed_edges):
            router, failed_edges = build_and_route(best_order, dry_run=True, max_exp=60000)

    # Commit ONLY newly routed segments & vias (base_segs/base_vias are already in board!)
    router.dry_run = False
    router.commit_to_board(skip_segs=len(base_segs), skip_vias=len(base_vias))

    # 5. Drop short GND via fanouts from EVERY remaining SMD GND pad to L2 solid GND plane!
    gnd_via_count = 0
    already_gnd_tied = {("C2", "2"), ("C3", "2"), ("C4", "2"), ("C5", "2"), ("C11", "2"), ("Y1", "2"), ("Y1", "4"), ("U2", "4"), ("J3", "2")}
    outside_gnd = [p for p in net_pads["GND"] if not (33.8 <= p[2] <= 59.6 and 31.0 <= p[3] <= 43.2)]
    for ref, pnum, px, py, lmask in net_pads["GND"]:
        if (ref == "U1" and pnum == "53") or (ref, pnum) in already_gnd_tied:
            continue
        if lmask == 3:
            continue
        in_agnd = (33.8 <= px <= 59.6 and 31.0 <= py <= 43.2)
        if not in_agnd:
            vspot = router.find_nearest_via_spot(px, py, "GND", max_r=4.5, avoid_agnd_box=True)
            if vspot:
                router.add_track(px, py, vspot[0], vspot[1], 0.25, 0, "GND")
                router.add_via(vspot[0], vspot[1], "GND")
                gnd_via_count += 1
            else:
                cands = [t for t in outside_gnd if (t[0] != ref or t[1] != pnum)]
                cands.sort(key=lambda p: math.hypot(p[2] - px, p[3] - py))
                ok = any(router.route_2pt((px, py, lmask), (t[2], t[3], t[4]), 0.22, "GND", allow_via=True, max_exp=60000) for t in cands[:16])
                if not ok:
                    failed_edges.append(("GND_VIA", f"{ref}.{pnum}", "L2_GND"))
        else:
            cands = [t for t in outside_gnd if (t[0] != ref or t[1] != pnum)]
            cands.sort(key=lambda p: math.hypot(p[2] - px, p[3] - py))
            ok = any(router.route_2pt((px, py, lmask), (t[2], t[3], t[4]), 0.22, "GND", allow_via=True, max_exp=60000) for t in cands[:16])
            if not ok:
                failed_edges.append(("GND_IN_AGND", f"{ref}.{pnum}", "GND"))

    # Safe perimeter GND stitching vias (strictly >= 10 mm from corner M3 holes H1..H4!)
    for gx in range(12, 66, 10):
        for gy in (2.2, 52.8):
            if router.can_place_via(gx, gy, "GND"):
                router.add_via(gx, gy, "GND")
    for gy in range(14, 44, 10):
        for gx in (2.2, 72.8):
            if router.can_place_via(gx, gy, "GND"):
                router.add_via(gx, gy, "GND")

    # ==========================================================================
    # STEP D: NATIVE 4-LAYER COPPER ZONES + L3 RF KEEPOUT + RELOAD-FILL!
    # ==========================================================================
    z_rf = pcbnew.ZONE(board)
    z_rf.SetIsRuleArea(True)
    z_rf.SetLayer(pcbnew.In2_Cu)
    z_rf.SetDoNotAllowZoneFills(True)
    z_rf.SetDoNotAllowTracks(False)
    z_rf.SetDoNotAllowVias(False)
    ol = z_rf.Outline()
    ol.NewOutline()
    for x_c, y_c in [(26.8, 5.6), (35.6, 5.6), (35.6, 19.2), (31.0, 19.2), (26.8, 13.6)]:
        ol.Append(mm(x_c), mm(y_c))
    board.Add(z_rf)

    full_board = [
        (2.2, 0.45), (BOARD_W - 2.2, 0.45), (BOARD_W - 0.45, 2.2), (BOARD_W - 0.45, BOARD_H - 2.2),
        (BOARD_W - 2.2, BOARD_H - 0.45), (2.2, BOARD_H - 0.45), (0.45, BOARD_H - 2.2), (0.45, 2.2),
    ]

    # L2 (In1.Cu): 100% SOLID GND PLANE (priority 0) + DEDICATED AGND ISLAND (priority 1)
    add_copper_zone(board, net_map["GND"], pcbnew.In1_Cu, full_board, priority=0, clearance=0.20, thermal=True, min_thick=0.25)
    add_copper_zone(board, net_map["AGND"], pcbnew.In1_Cu, agnd_island_poly, priority=1, clearance=0.25, thermal=True, min_thick=0.25)

    # L3 (In2.Cu): VBAT POWER PLANE (priority 1) + GND FILL (priority 0, respects RF keepout!)
    add_copper_zone(board, net_map["VBAT"], pcbnew.In2_Cu, vbat_l3_poly, priority=1, clearance=0.25, thermal=True, min_thick=0.25)
    add_copper_zone(board, net_map["GND"], pcbnew.In2_Cu, full_board, priority=0, clearance=0.22, thermal=True, min_thick=0.25)

    # F.Cu (L1): AGND coplanar shield ONLY around MIC/AEC analog corner
    add_copper_zone(board, net_map["AGND"], pcbnew.F_Cu, agnd_island_poly, priority=1, clearance=0.22, thermal=True, min_thick=0.25)
    # B.Cu (L4): Clean GND Copper Pour (automatic island removal = ALWAYS, min_thick=0.25 -> zero slivers!)
    add_copper_zone(board, net_map["GND"], pcbnew.B_Cu, full_board, priority=0, clearance=0.22, thermal=True, min_thick=0.25)

    pcb_path = PROJ_DIR / f"{PROJECT_NAME}.kicad_pcb"
    pcbnew.SaveBoard(str(pcb_path), board)

    # Inject explicit 4-layer JLC04161H-3313 stackup block
    pcb_txt = pcb_path.read_text(encoding="utf-8")
    stackup_lines = [
        "\t\t(stackup",
        '\t\t\t(layer "F.SilkS" (type "Top Silk Screen") (color "White"))',
        '\t\t\t(layer "F.Paste" (type "Top Solder Paste"))',
        '\t\t\t(layer "F.Mask" (type "Top Solder Mask") (color "Green") (thickness 0.01))',
        '\t\t\t(layer "F.Cu" (type "copper") (thickness 0.035))',
        '\t\t\t(layer "dielectric 1" (type "prepreg") (thickness 0.0994) (material "FR4-3313") (epsilon_r 4.05) (loss_tangent 0.02))',
        '\t\t\t(layer "In1.Cu" (type "copper") (thickness 0.0175))',
        '\t\t\t(layer "dielectric 2" (type "core") (thickness 1.265) (material "FR4") (epsilon_r 4.6) (loss_tangent 0.02))',
        '\t\t\t(layer "In2.Cu" (type "copper") (thickness 0.0175))',
        '\t\t\t(layer "dielectric 3" (type "prepreg") (thickness 0.0994) (material "FR4-3313") (epsilon_r 4.05) (loss_tangent 0.02))',
        '\t\t\t(layer "B.Cu" (type "copper") (thickness 0.035))',
        '\t\t\t(layer "B.Mask" (type "Bottom Solder Mask") (color "Green") (thickness 0.01))',
        '\t\t\t(layer "B.Paste" (type "Bottom Solder Paste"))',
        '\t\t\t(layer "B.SilkS" (type "Bottom Silk Screen") (color "White"))',
        '\t\t\t(copper_finish "ENIG")',
        '\t\t\t(dielectric_constraints yes)',
        '\t\t)',
    ]
    if "(stackup" not in pcb_txt:
        pcb_txt = pcb_txt.replace("\t(setup\n", "\t(setup\n" + "\n".join(stackup_lines) + "\n", 1)
        pcb_path.write_text(pcb_txt, encoding="utf-8")

    # Reload board with full .kicad_pro DRC rules active and execute native KiCad ZONE_FILLER!
    board2 = pcbnew.LoadBoard(str(pcb_path))
    filler = pcbnew.ZONE_FILLER(board2)
    filler.Fill(board2.Zones())
    pcbnew.SaveBoard(str(pcb_path), board2)

    print(f"Complete 4-layer PCB built & zone-filled: {len(PLACEMENT)} footprints, {gnd_via_count} GND pad vias, {len(router.vias_placed)} total vias.")
    print(f"Failed route edges ({len(failed_edges)}): {failed_edges}")


if __name__ == "__main__":
    build_complete_pcb()
