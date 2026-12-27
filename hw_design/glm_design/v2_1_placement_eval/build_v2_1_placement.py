#!/usr/bin/env python3
"""V2.1 Placement-Only Evaluation Builder for Voice Buddy XR872AT EVT V2.1 (55.0 x 38.0 mm).

STRICTLY PLACEMENT-ONLY (zero routing tracks) per constitutional gate:
  "布局不验收不布线 — Placement must be signed off before routing."

Reuses the exact frozen V2 schematic, canonical schematic.net, and custom/official KiCad 10
libraries, shrinks the board from 75.0 x 55.0 mm (4125 mm^2) to 55.0 x 38.0 mm (2090 mm^2,
-49.3% area), re-architects SoC-Flash-RF-Power-Audio topology around U1's four pin edges,
and enforces strict passive proximity (every R/C/FB hugs its parent IC/peripheral).
"""
from __future__ import annotations

import json
import math
import re
import shutil
import subprocess
from pathlib import Path

import pcbnew

ROOT = Path(__file__).resolve().parents[1]
PROJ_SRC = ROOT / "design" / "voice-buddy-xr872-v2"
EVAL_DIR = Path(__file__).resolve().parent
OUT_DIR = EVAL_DIR / "out"
OUT_DIR.mkdir(parents=True, exist_ok=True)

PROJ_EVAL = EVAL_DIR / "kicad_v2_1"
PROJECT = "voice-buddy-xr872-v2"
V2_PCB = PROJ_SRC / f"{PROJECT}.kicad_pcb"
V2_NET = ROOT / "work" / "checks" / "schematic.net"
KICAD_FP_DIR = Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\share\kicad\footprints")
KICAD_CLI = Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\bin\kicad-cli.exe")

BOARD_W = 55.0
BOARD_H = 38.0
CORNER_R = 2.0


def mm(v: float) -> int:
    return pcbnew.FromMM(float(v))


# ============================================================================
# V2.1 COMPACT PIN-DRIVEN PLACEMENT (55.0 x 38.0 mm, ALL 97 FOOTPRINTS!)
# Format: Ref -> (x_mm, y_mm, rot_deg, parent_ref, parent_desc)
# ============================================================================
PLACEMENT_V2_1: dict[str, tuple[float, float, float, str, str]] = {
    # --- 0. Mechanical: 4x M3 (49.0 x 32.0 mm pitch) + 3x Optical Fiducials ---
    "H1":   (3.0,  3.0,  0,   "H1",   "Corner M3 TL"),
    "H2":   (52.0, 3.0,  0,   "H2",   "Corner M3 TR"),
    "H3":   (52.0, 35.0, 0,   "H3",   "Corner M3 BR"),
    "H4":   (3.0,  35.0, 0,   "H4",   "Corner M3 BL"),
    "FID1": (8.0,  3.0,  0,   "FID1", "SMT Fiducial TL"),
    "FID2": (32.8, 2.4,  0,   "FID2", "SMT Fiducial Top-Mid-Right"),
    "FID3": (8.0,  35.0, 0,   "FID3", "SMT Fiducial BL"),

    # --- 1. CORE SoC (Anchor Center-Upper: 27.2, 15.2) ---
    "U1":   (27.2, 15.2, 0,   "U1",   "XR872AT SoC Anchor"),

    # --- 2. U1 TOP-FACE DECOUPLING BANK (hugging directly above U1 Pins 51..47!) ---
    "C2":   (25.2, 10.0, 90,  "U1",   "U1.51 VBAT 1uF"),
    "C3":   (26.6, 10.0, 90,  "U1",   "U1.50 VDD_ANA 1uF"),
    "C4":   (28.0, 10.0, 90,  "U1",   "U1.49 VDDIO 1uF"),
    "C5":   (29.4, 10.0, 90,  "U1",   "U1.48 VDD_DIG 1uF"),
    "R3":   (30.8, 10.0, 90,  "U1",   "U1.47 RESET_N 100k PU"),
    "C11":  (32.2, 10.0, 270, "R3",   "U1.47 RESET_N 100nF beside R3"),

    # --- 3. U1 RIGHT-FACE DECOUPLING & STRAP (hugging directly right of U1 Pins 36/37/27/28!) ---
    "C6":   (32.4, 12.0, 0,   "U1",   "U1.36 VDDIO 1uF"),
    "C7":   (32.4, 13.4, 0,   "U1",   "U1.37 VDD_ANA 1uF"),
    "R4":   (32.4, 16.6, 0,   "U1",   "U1.27 PA23 TEST_PD 10k PD"),
    "C8":   (32.4, 18.0, 0,   "U1",   "U1.28 AVDD_2V8 1uF"),
    "R2":   (35.6, 18.0, 0,   "C8",   "Single-point AGND-GND bridge beside C8"),

    # --- 4. 2.4GHz RF CHAIN (Straight UP from U1 Pin 52 @ 25.0, 12.24 -> J3 U.FL!) ---
    "C15":  (23.2, 9.2,  0,   "J3",   "RF Pi shunt1 DNP inline U1.52->J3"),
    "R9":   (23.2, 7.0,  90,  "J3",   "RF Pi series 0R inline U1.52->J3"),
    "C16":  (20.4, 5.4,  90,  "J3",   "RF Pi shunt2 DNP beside J3"),
    "J3":   (23.2, 3.0,  0,   "J3",   "Hirose U.FL 50R coaxial port"),

    # --- 5. 40MHz CRYSTAL (Hugging directly left of U1 Pins 1/2!) ---
    "Y1":   (20.4, 12.8, 90,  "U1",   "40MHz XTAL hugging U1.1/2"),
    "C13":  (20.4, 10.0, 0,   "Y1",   "Y1 XTAL2 10pF DNP"),
    "C12":  (20.4, 15.6, 0,   "Y1",   "Y1 XTAL1 10pF DNP"),

    # --- 6. POWER ENTRY (Top-Left -> J1 -> D3 / R1 -> C1 -> C2 -> U1.51 VBAT!) ---
    "J1":   (12.4, 2.6,  90,  "J1",   "3.6-4.2V Lab Power Input"),
    "D3":   (14.4, 6.8,  0,   "J1",   "SMBJ5.0A TVS right below J1"),
    "R1":   (9.2,  6.8,  90,  "J1",   "0R_IMEAS current jumper right beside J1.1"),
    "C1":   (9.2,  9.6,  0,   "R1",   "10uF VBAT bulk right below R1"),

    # --- 7. QSPI FLASH (U2 hugging U1 bottom-left QSPI pins 9..14 + Local Boot J2!) ---
    "U2":   (13.8, 18.6, 0,   "U1",   "W25Q64JVSSIQ facing U1 QSPI pins 9..14"),
    "C14":  (16.0, 13.8, 0,   "U2",   "U2.8 VDDIO 100nF decap"),
    "R5":   (19.6, 17.6, 90,  "U2",   "U1.9->U2.6 22R QSPI CLK inline"),
    "R6":   (11.0, 23.2, 90,  "U2",   "U2.1 FLASH_CS_N 10k PU"),
    "R7":   (12.4, 23.2, 90,  "U2",   "U2.3 FLASH_IO2 10k PU"),
    "R8":   (13.8, 23.2, 90,  "U2",   "U2.7 FLASH_IO3 10k PU"),
    "J2":   (8.0,  28.0, 90,  "U2",   "Local 4P Boot Recovery right below U2"),

    # --- 8. LEFT DEBUG HEADER (UART0/SWD on U1 Pins 3/4) ---
    "J6":   (2.6,  15.0, 0,   "J6",   "1x6P UART0/SWD Debug on left edge"),

    # --- 9. ANALOG CODEC REF & AUDIO SUBSYSTEM (Directly under U1 Bottom Face!) ---
    # 9A. VRA1/VRA2 Codec Ref (hugging U1 Pins 19/20!)
    "C9":   (27.2, 20.2, 90,  "U1",   "U1.19 VRA1 470nF"),
    "C10":  (28.6, 20.2, 90,  "U1",   "U1.20 VRA2 470nF"),

    # 9B. Class-D PA (U3) + BTL Speaker (J5) + Ferrite Power Isolation (FB1/C21/C22)
    "C23":  (22.4, 21.4, 90,  "U3",   "DAC_OUT 100nF AC couple into U3"),
    "C24":  (21.0, 21.4, 90,  "U3",   "PAM8302A IN- 100nF to AGND"),
    "R12":  (24.0, 23.6, 90,  "U3",   "PA IN+ 51k into U3"),
    "R13":  (22.6, 23.6, 90,  "U3",   "PA IN- 51k into U3"),
    "R14":  (25.6, 25.6, 0,   "U3",   "U3.1 AMP_EN 100k PD"),
    "U3":   (23.4, 29.8, 270, "U1",   "PAM8302A Class-D PA directly under U1.18"),
    "FB1":  (19.0, 28.8, 90,  "U3",   "U3.6 VBAT 120R 2A Murata bead beside U3"),
    "C21":  (18.8, 32.0, 0,   "U3",   "U3.6 VBAT_PA 10uF bulk beside U3"),
    "C22":  (18.0, 33.4, 0,   "U3",   "U3.6 VBAT_PA 1uF decap beside U3"),
    "J5":   (21.4, 34.8, 90,  "U3",   "8R BTL Speaker right below U3"),
    "TP9":  (17.6, 35.8, 0,   "J5",   "SPK_P test point beside J5.1"),
    "TP10": (29.4, 35.6, 0,   "J5",   "SPK_N test point beside J5.2"),

    # 9C. Compact Linear 2nd-Order Differential AEC LPF (tight hairpin U-turn J5 -> U1.21/22!)
    "R15":  (30.2, 32.8, 90,  "J5",   "AEC Stg1 SPK_P 510R right off J5"),
    "R16":  (31.8, 32.8, 90,  "J5",   "AEC Stg1 SPK_N 510R right off J5"),
    "C25":  (30.2, 30.2, 90,  "R15",  "AEC Stg1 10nF to main GND beside R15"),
    "C26":  (31.8, 30.2, 90,  "R16",  "AEC Stg1 10nF to main GND beside R16"),
    "C27":  (33.4, 30.2, 90,  "C25",  "AEC Stg1->2 1uF P"),
    "C28":  (35.0, 30.2, 90,  "C26",  "AEC Stg1->2 1uF N"),
    "R17":  (33.4, 27.4, 90,  "C27",  "AEC Stg2 10k P"),
    "R18":  (35.0, 27.4, 90,  "C28",  "AEC Stg2 10k N"),
    "R19":  (37.4, 27.4, 0,   "R17",  "AEC Stg2 diff 2k across P/N"),
    "C29":  (37.4, 29.4, 0,   "R19",  "AEC Stg2 diff 2.2nF parallel R19"),
    "C30":  (37.4, 24.6, 0,   "R20",  "AEC AC couple 100nF P"),
    "C31":  (37.4, 22.6, 0,   "R21",  "AEC AC couple 100nF N"),
    "TP11": (38.0, 16.4, 0,   "C30",  "AEC_FILT_P probe"),
    "TP12": (37.8, 32.0, 0,   "C29",  "AEC_FILT_N probe"),
    "R23":  (28.4, 23.4, 90,  "R21",  "0R DNP swap LINE_PHYS22 beside R21"),
    "R21":  (30.0, 23.4, 90,  "U1",   "0R FIT LINE_PHYS21 -> U1.21"),
    "R20":  (31.6, 23.4, 90,  "U1",   "0R FIT LINE_PHYS22 -> U1.22"),
    "R22":  (33.2, 23.4, 90,  "R20",  "0R DNP swap LINE_PHYS21 beside R20"),

    # 9D. Analog Electret MIC Frontend (Hugging U1.24/25 -> C19/C20 -> Bias -> J4!)
    "C19":  (30.2, 20.2, 90,  "U1",   "U1.24 MIC_N 100pF"),
    "C20":  (31.6, 20.2, 90,  "U1",   "U1.25 MIC_P 100pF"),
    "R10":  (42.2, 31.8, 0,   "J4",   "AVDD_2V8 MIC RC 2.2k above J4"),
    "R11":  (45.2, 31.8, 0,   "J4",   "J4 MIC bias 1.1k above J4"),
    "C17":  (48.2, 31.8, 0,   "J4",   "J4 MIC bias 1uF to AGND above J4"),
    "C18":  (48.2, 29.8, 0,   "C17",  "J4 MIC bias 100pF RF bypass beside C17"),
    "J4":   (42.2, 35.2, 90,  "J4",   "Analog Electret MIC 2P header"),
    "TP6":  (51.4, 27.6, 0,   "TP6",  "AVDD_2V8 test point"),
    "TP8":  (51.4, 30.2, 0,   "TP8",  "AGND test point"),

    # --- 10. RIGHT-SIDE UI (Reset/Talk/Wake/Mute + LEDs) & EXPANSION J7 ---
    "D1":   (35.6, 3.0,  0,   "D1",   "GREEN_STAT LED"),
    "R27":  (35.6, 5.0,  0,   "D1",   "D1 2.2k limit right below D1"),
    "D2":   (35.6, 7.0,  0,   "D2",   "RED_NET LED"),
    "R28":  (35.6, 9.0,  0,   "D2",   "D2 2.2k limit right below D2"),
    "SW1":  (42.4, 4.6,  0,   "SW1",  "RESET tactile key top-right (horizontal)"),
    "J7":   (52.4, 11.4, 0,   "J7",   "1x6P TWI/GPIO Expansion on right edge"),
    "SW2":  (46.2, 11.6, 0,   "SW2",  "TALK tactile key (horizontal)"),
    "R24":  (40.4, 11.6, 90,  "SW2",  "SW2 TALK 10k PU beside SW2"),
    "SW3":  (46.2, 18.8, 0,   "SW3",  "WAKE tactile key (horizontal)"),
    "R25":  (40.4, 18.8, 90,  "SW3",  "SW3 WAKE 10k PU beside SW3"),
    "SW4":  (46.2, 26.0, 0,   "SW4",  "MUTE tactile key (horizontal)"),
    "R26":  (40.4, 26.0, 90,  "SW4",  "SW4 MUTE 10k PU beside SW4"),

    # --- 11. POWER RAIL TEST POINTS (Accessible row right above U1 decap bank!) ---
    "TP1":  (6.8,  7.6,  0,   "J1",   "VBAT_IN test point"),
    "TP2":  (12.2, 11.4, 0,   "C1",   "VBAT test point beside C1"),
    "TP3":  (6.8,  11.4, 0,   "TP3",  "VDDIO_3V3 test point"),
    "TP4":  (26.2, 6.4,  0,   "C3",   "VDD_ANA_1V8 test point"),
    "TP5":  (29.0, 6.4,  0,   "C5",   "VDD_DIG_1V1 test point"),
    "TP7":  (31.8, 6.4,  0,   "TP7",  "GND probe reference"),
}


def parse_kicad_netlist(text: str) -> dict[tuple[str, str], str]:
    tokens = re.findall(r'"(?:\\.|[^"\\])*"|\(|\)|[^\s()]+', text)
    pos, n = 0, len(tokens)

    def parse_expr():
        nonlocal pos
        tok = tokens[pos]
        pos += 1
        if tok == "(":
            lst = []
            while pos < n and tokens[pos] != ")":
                lst.append(parse_expr())
            pos += 1
            return lst
        if tok.startswith('"') and tok.endswith('"'):
            return tok[1:-1]
        return tok

    out = {}
    def walk(node):
        if not isinstance(node, list) or not node:
            return
        if node[0] == "nets":
            for item in node[1:]:
                if isinstance(item, list) and item and item[0] == "net":
                    name, nodes = "", []
                    for sub in item[1:]:
                        if isinstance(sub, list) and sub:
                            if sub[0] == "name" and len(sub) > 1:
                                name = sub[1]
                            elif sub[0] == "node":
                                r, p = "", ""
                                for ns in sub[1:]:
                                    if isinstance(ns, list) and len(ns) > 1:
                                        if ns[0] == "ref": r = ns[1]
                                        elif ns[0] == "pin": p = ns[1]
                                if r and p:
                                    nodes.append((r, p))
                    for r, p in nodes:
                        out[(r, p)] = name
        else:
            for ch in node[1:]:
                walk(ch)

    while pos < n:
        if tokens[pos] == "(":
            walk(parse_expr())
        else:
            pos += 1
    return out


def add_rounded_outline(board: pcbnew.BOARD, w: float, h: float, r: float):
    def seg(x1, y1, x2, y2):
        s = pcbnew.PCB_SHAPE(board)
        s.SetShape(pcbnew.SHAPE_T_SEGMENT)
        s.SetLayer(pcbnew.Edge_Cuts)
        s.SetWidth(mm(0.15))
        s.SetStart(pcbnew.VECTOR2I(mm(x1), mm(y1)))
        s.SetEnd(pcbnew.VECTOR2I(mm(x2), mm(y2)))
        board.Add(s)

    def arc(cx, cy, a1, a2):
        s = pcbnew.PCB_SHAPE(board)
        s.SetShape(pcbnew.SHAPE_T_ARC)
        s.SetLayer(pcbnew.Edge_Cuts)
        s.SetWidth(mm(0.15))
        s.SetArcGeometry(
            pcbnew.VECTOR2I(mm(cx + r * math.cos(a1)), mm(cy + r * math.sin(a1))),
            pcbnew.VECTOR2I(mm(cx + r * math.cos((a1 + a2) / 2)), mm(cy + r * math.sin((a1 + a2) / 2))),
            pcbnew.VECTOR2I(mm(cx + r * math.cos(a2)), mm(cy + r * math.sin(a2))),
        )
        board.Add(s)

    seg(r, 0, w - r, 0)
    arc(w - r, r, -math.pi / 2, 0)
    seg(w, r, w, h - r)
    arc(w - r, h - r, 0, math.pi / 2)
    seg(w - r, h, r, h)
    arc(r, h - r, math.pi / 2, math.pi)
    seg(0, h - r, 0, r)
    arc(r, r, math.pi, 1.5 * math.pi)


def add_silk(board: pcbnew.BOARD, text: str, x: float, y: float, size: float = 0.85, layer=pcbnew.F_SilkS):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(text)
    t.SetLayer(layer)
    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
    t.SetTextThickness(mm(0.15))
    if layer == pcbnew.B_SilkS:
        t.SetMirrored(True)
    board.Add(t)


def load_footprint(fp_lib: str, fp_name: str) -> pcbnew.FOOTPRINT:
    if fp_lib == "glm_xr872":
        lib_dir = str(PROJ_SRC / "libs" / "glm_xr872.pretty")
    else:
        lib_dir = str(KICAD_FP_DIR / f"{fp_lib}.pretty")
    fp = pcbnew.FootprintLoad(lib_dir, fp_name)
    if fp is None:
        raise RuntimeError(f"Failed to load footprint {fp_lib}:{fp_name}")
    fp.SetFPID(pcbnew.LIB_ID(fp_lib, fp_name))
    return fp


def build_v2_1_board() -> tuple[Path, dict]:
    if PROJ_EVAL.exists():
        shutil.rmtree(PROJ_EVAL)
    PROJ_EVAL.mkdir(parents=True)
    shutil.copy2(PROJ_SRC / f"{PROJECT}.kicad_pro", PROJ_EVAL / f"{PROJECT}.kicad_pro")
    shutil.copy2(PROJ_SRC / "sym-lib-table", PROJ_EVAL / "sym-lib-table")
    shutil.copy2(PROJ_SRC / "fp-lib-table", PROJ_EVAL / "fp-lib-table")
    shutil.copytree(PROJ_SRC / "libs", PROJ_EVAL / "libs")
    for f in PROJ_SRC.glob("*.kicad_sch"):
        shutil.copy2(f, PROJ_EVAL / f.name)

    v2_b = pcbnew.LoadBoard(str(V2_PCB))
    comp_meta = {}
    for fp in v2_b.GetFootprints():
        ref = fp.GetReference()
        fpid = str(fp.GetFPID().GetUniStringLibId())
        lcsc = ""
        for fld in fp.GetFields():
            if fld.GetName() == "LCSC":
                lcsc = fld.GetText()
        comp_meta[ref] = {
            "val": fp.GetValue(),
            "fpid": fpid,
            "lcsc": lcsc,
            "dnp": bool(fp.IsDNP()),
            "ex_bom": bool(fp.IsExcludedFromBOM()),
            "ex_pos": bool(fp.IsExcludedFromPosFiles()),
        }

    assert set(comp_meta.keys()) == set(PLACEMENT_V2_1.keys())

    sch_nets = parse_kicad_netlist(V2_NET.read_text(encoding="utf-8", errors="replace"))
    board = pcbnew.NewBoard(str(PROJ_EVAL / f"{PROJECT}.kicad_pcb"))
    ds = board.GetDesignSettings()
    ds.SetCopperLayerCount(4)
    add_rounded_outline(board, BOARD_W, BOARD_H, CORNER_R)

    add_silk(board, "3.6-4.2V", 7.8,  1.2, size=0.8)
    add_silk(board, "BTL NO GND", 35.8, 36.4, size=0.8)
    add_silk(board, "BOOT 1-3 2-4", 11.8, 30.8, size=0.8)
    add_silk(board, "VOICE BUDDY XR872AT EVT V2.1 PLACEMENT EVAL (55x38mm UNROUTED)", 27.5, 9.0, size=0.85, layer=pcbnew.B_SilkS)

    net_map = {}
    def get_net(name: str):
        if name not in net_map:
            ni = pcbnew.NETINFO_ITEM(board, name)
            board.Add(ni)
            net_map[name] = ni
        return net_map[name]

    # Clean non-overlapping silkscreen reference positions for every visible ref
    ref_pos_override: dict[str, tuple[float, float]] = {
        "J1":  (17.2, 2.6),
        "J3":  (20.4, 3.0),
        "D3":  (18.8, 6.8),
        "U1":  (31.8, 15.0),
        "U2":  (13.8, 15.0),
        "U3":  (23.4, 29.8),
        "Y1":  (17.6, 12.8),
        "J6":  (5.2,  15.0),
        "J2":  (11.8, 25.2),
        "J5":  (23.9, 37.1),
        "J4":  (43.5, 32.8),
        "J7":  (50.6, 8.4),
        "SW1": (42.4, 1.0),
        "SW2": (46.2, 8.1),
        "SW3": (46.2, 15.2),
        "SW4": (46.2, 22.4),
        "D1":  (35.6, 1.3),
        "D2":  (38.4, 7.4),
        "TP1": (6.8,  5.7),
        "TP2": (12.2, 13.3),
        "TP3": (6.8,  13.3),
        "TP4": (26.2, 4.5),
        "TP5": (29.0, 4.5),
        "TP7": (31.8, 4.5),
        "TP6": (53.65, 27.6),
        "TP8": (53.65, 30.2),
        "TP9": (15.4, 35.8),
        "TP10": (29.4, 37.3),
        "TP11": (38.0, 14.5),
        "TP12": (37.8, 33.9),
    }
    for r, deg in (("J7", 90),):
        pass

    for ref, (x, y, rot, _, _) in PLACEMENT_V2_1.items():
        meta = comp_meta[ref]
        fp_lib, fp_name = meta["fpid"].split(":", 1)
        fp = load_footprint(fp_lib, fp_name)
        fp.SetReference(ref)
        fp.SetValue(meta["val"])
        fp.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
        fp.SetOrientationDegrees(rot)
        if meta["dnp"]:
            fp.SetDNP(True)
        if meta["ex_bom"]:
            fp.SetExcludedFromBOM(True)
        if meta["ex_pos"]:
            fp.SetExcludedFromPosFiles(True)
        if meta["lcsc"]:
            fp.SetField("LCSC", meta["lcsc"])
            for fld in fp.GetFields():
                if fld.GetName() == "LCSC":
                    fld.SetVisible(False)
        ref_field = fp.Reference()
        ref_field.SetTextSize(pcbnew.VECTOR2I(mm(0.8), mm(0.8)))
        ref_field.SetTextThickness(mm(0.15))
        if ref.startswith(("C", "R", "FB", "H", "FID")):
            ref_field.SetLayer(pcbnew.F_Fab)
        elif ref in ref_pos_override:
            rx, ry = ref_pos_override[ref]
            ref_field.SetPosition(pcbnew.VECTOR2I(mm(rx), mm(ry)))
            ref_field.SetTextAngleDegrees(0)

        for pad in fp.Pads():
            pnum = pad.GetNumber()
            if pnum and (ref, pnum) in sch_nets:
                pad.SetNet(get_net(sch_nets[(ref, pnum)]))
        board.Add(fp)

    pcb_path = PROJ_EVAL / f"{PROJECT}.kicad_pcb"
    pcbnew.SaveBoard(str(pcb_path), board)

    pad_xy: dict[tuple[str, str], tuple[float, float]] = {}
    fp_xy: dict[str, tuple[float, float]] = {}
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        fp_xy[ref] = (round(pcbnew.ToMM(fp.GetPosition().x), 3), round(pcbnew.ToMM(fp.GetPosition().y), 3))
        for p in fp.Pads():
            if p.GetNumber():
                k = (ref, p.GetNumber())
                if k not in pad_xy:
                    pad_xy[k] = (round(pcbnew.ToMM(p.GetPosition().x), 3), round(pcbnew.ToMM(p.GetPosition().y), 3))

    dump = {
        "board_w_mm": BOARD_W, "board_h_mm": BOARD_H,
        "footprints": [
            {"ref": r, "x": fp_xy[r][0], "y": fp_xy[r][1], "rot": PLACEMENT_V2_1[r][2],
             "val": comp_meta[r]["val"], "parent_ref": PLACEMENT_V2_1[r][3], "parent": PLACEMENT_V2_1[r][4]}
            for r in sorted(fp_xy)
        ],
        "pads": {f"{r}.{p}": [xy[0], xy[1]] for (r, p), xy in pad_xy.items()},
        "nets": {f"{r}.{p}": n for (r, p), n in sch_nets.items()},
    }
    (OUT_DIR / "v2_1_geom.json").write_text(json.dumps(dump, indent=2), encoding="utf-8")
    print(f"Built V2.1 placement-only PCB ({BOARD_W}x{BOARD_H} mm, {len(fp_xy)} footprints): {pcb_path}")
    return pcb_path, dump


def run_placement_drc_and_audit(pcb_path: Path, dump: dict):
    drc_rpt = OUT_DIR / "v2_1_placement_drc.rpt"
    if drc_rpt.exists():
        drc_rpt.unlink()
    subprocess.run([
        str(KICAD_CLI), "pcb", "drc", "--schematic-parity", "--severity-all", "--units", "mm",
        "--output", str(drc_rpt), str(pcb_path),
    ], capture_output=True, text=True)
    txt = drc_rpt.read_text(encoding="utf-8", errors="replace")
    viol_lines = re.findall(r"^\[([a-z_]+)\]:", txt, re.M)
    by_type: dict[str, int] = {}
    for vt in viol_lines:
        if vt == "unconnected_items":
            continue
        by_type[vt] = by_type.get(vt, 0) + 1
    print("V2.1 Placement DRC (non-unconnected):", by_type if by_type else "0 VIOLATIONS (100% CLEAN!)")

    v2_b = pcbnew.LoadBoard(str(V2_PCB))
    v2_pad: dict[str, tuple[float, float]] = {}
    for fp in v2_b.GetFootprints():
        r = fp.GetReference()
        for p in fp.Pads():
            if p.GetNumber():
                k = f"{r}.{p.GetNumber()}"
                if k not in v2_pad:
                    v2_pad[k] = (round(pcbnew.ToMM(p.GetPosition().x), 3), round(pcbnew.ToMM(p.GetPosition().y), 3))
    v2_fp = {fp.GetReference(): (round(pcbnew.ToMM(fp.GetPosition().x), 3), round(pcbnew.ToMM(fp.GetPosition().y), 3)) for fp in v2_b.GetFootprints()}
    v21_pad = dump["pads"]
    v21_fp = {f["ref"]: (f["x"], f["y"]) for f in dump["footprints"]}

    def dist(a: tuple[float, float], b: tuple[float, float]) -> float:
        return round(math.hypot(a[0] - b[0], a[1] - b[1]), 2)

    crit_pairs = [
        ("U1.52 -> J3.1 (RF 50R total)",        "U1.52", "J3.1"),
        ("U1.1  -> Y1.3 (XTAL2)",               "U1.1",  "Y1.3"),
        ("U1.2  -> Y1.1 (XTAL1)",               "U1.2",  "Y1.1"),
        ("U1    -> U2   (SoC-Flash center)",    None,    None),
        ("U2    -> J2   (Flash-Boot center)",   None,    None),
        ("J1.1  -> U1.51(VBAT entry)",          "J1.1",  "U1.51"),
        ("U1.51 -> C2.1 (VBAT decap)",          "U1.51", "C2.1"),
        ("U1.50 -> C3.1 (VDD_ANA decap)",       "U1.50", "C3.1"),
        ("U1.49 -> C4.1 (VDDIO decap)",         "U1.49", "C4.1"),
        ("U1.48 -> C5.1 (VDD_DIG decap)",       "U1.48", "C5.1"),
        ("U1.36 -> C6.1 (VDDIO decap)",         "U1.36", "C6.1"),
        ("U1.37 -> C7.1 (VDD_ANA decap)",       "U1.37", "C7.1"),
        ("U1.28 -> C8.1 (AVDD decap)",          "U1.28", "C8.1"),
        ("U1.19 -> C9.1 (VRA1 ref)",            "U1.19", "C9.1"),
        ("U1.20 -> C10.1(VRA2 ref)",            "U1.20", "C10.1"),
        ("U1.18 -> U3.4 (DAC -> PA)",           "U1.18", "U3.4"),
        ("U3.5/8-> J5    (PA -> SPK BTL)",      "U3.5",  "J5.1"),
        ("U1.21 -> R21.2 (LINEIN -> AEC)",      "U1.21", "R21.2"),
        ("U1.22 -> R20.2 (LINEIN -> AEC)",      "U1.22", "R20.2"),
        ("J5.1  -> R15.1 (SPK -> AEC loop)",    "J5.1",  "R15.1"),
        ("U1.24 -> C19.1 (MIC_N couple)",       "U1.24", "C19.1"),
        ("U1.25 -> C20.1 (MIC_P couple)",       "U1.25", "C20.1"),
        ("U1.27 -> R4.1  (PA23 TEST_PD)",       "U1.27", "R4.1"),
    ]
    print("\n=== CRITICAL DISTANCE COMPARISON (V2 75x55mm vs V2.1 55x38mm) ===")
    comp = []
    for label, p1, p2 in crit_pairs:
        if label.startswith("U1    -> U2"):
            d2, d21 = dist(v2_fp["U1"], v2_fp["U2"]), dist(v21_fp["U1"], v21_fp["U2"])
        elif label.startswith("U2    -> J2"):
            d2, d21 = dist(v2_fp["U2"], v2_fp["J2"]), dist(v21_fp["U2"], v21_fp["J2"])
        else:
            d2, d21 = dist(v2_pad[p1], v2_pad[p2]), dist(v21_pad[p1], v21_pad[p2])
        delta = round((d21 - d2) / d2 * 100.0, 1) if d2 > 0 else 0.0
        print(f"  {label:34s}: V2={d2:5.2f} mm -> V2.1={d21:5.2f} mm ({delta:+5.1f}%)")
        comp.append({"metric": label, "v2_mm": d2, "v2_1_mm": d21, "delta_pct": delta})

    # Exact parent-child passive proximity audit (every C/R/FB to its TRUE parent device!)
    passive_dists = []
    decap_dists = []
    over_5mm = []
    for f in dump["footprints"]:
        ref = f["ref"]
        if not ref.startswith(("C", "R", "FB")):
            continue
        pref = f["parent_ref"]
        d_c = dist((f["x"], f["y"]), v21_fp[pref])
        half_a = 3.0 if pref == "U1" else (2.8 if pref == "U2" else (1.8 if pref == "U3" else (1.6 if pref.startswith(("J", "D", "Y")) else 0.7)))
        half_b = 1.2 if ref in ("C1", "C21", "FB1") else 0.75
        d_edge = round(max(0.0, d_c - half_a - half_b), 2)
        rec = {"ref": ref, "parent_ref": pref, "desc": f["parent"], "center_dist_mm": d_c, "est_edge_gap_mm": d_edge}
        passive_dists.append(rec)
        if ref in ("C2", "C3", "C4", "C5", "C6", "C7", "C8", "C9", "C10", "C14", "C21", "C22"):
            decap_dists.append(rec)
        if d_edge > 5.0:
            over_5mm.append(rec)

    print(f"\nPassive proximity audit (60 passives vs true parent): max_edge_gap={max(x['est_edge_gap_mm'] for x in passive_dists):.2f} mm, >5mm={len(over_5mm)}")
    print(f"Decoupling caps (12 caps): max_center_dist={max(x['center_dist_mm'] for x in decap_dists):.2f} mm, max_edge_gap={max(x['est_edge_gap_mm'] for x in decap_dists):.2f} mm")
    for x in over_5mm:
        print("  >5mm:", x)

    (OUT_DIR / "v2_1_metrics.json").write_text(json.dumps({
        "v2_dims_mm": [75.0, 55.0], "v2_area_mm2": 4125.0,
        "v2_1_dims_mm": [BOARD_W, BOARD_H], "v2_1_area_mm2": BOARD_W * BOARD_H,
        "area_reduction_pct": round((1.0 - (BOARD_W * BOARD_H) / 4125.0) * 100.0, 1),
        "placement_drc_non_unconnected": by_type,
        "critical_distances": comp,
        "passive_proximity": passive_dists,
    }, indent=2), encoding="utf-8")
    return by_type


def main():
    pcb_path, dump = build_v2_1_board()
    run_placement_drc_and_audit(pcb_path, dump)


if __name__ == "__main__":
    main()
