"""Generate clean, ERC-zero 4-sheet hierarchical KiCad 10 schematic & .kicad_pro.

Sheets (A3 420 x 297 mm):
  Root: voice-buddy-xr872-v2.kicad_sch  (System block overview + 4 hierarchical sheets)
  Page 2: 01_power_reset.kicad_sch      (3.6-4.2V input, TVS, IMEAS, grouped decoupling, AGND bridge, reset/TEST_PD, TPs)
  Page 3: 02_soc_flash_rf.kicad_sch     (XR872AT QFN52, 40MHz XTAL, W25Q64JV + local J_BOOT, RF Pi-match + U.FL)
  Page 4: 03_audio_aec.kicad_sch        (Analog MIC, PAM8302A Class-D PA + FB1, 2nd-order diff AEC LPF + polarity swap)
  Page 5: 04_debug_ui_exp.kicad_sch     (J_DBG UART/SWD, J_EXP TWI/GPIO, SW2-4, D1-2, H1-4, FID1-3)
"""

from __future__ import annotations

import json
import math
import pathlib
import re
import uuid

from design_spec import (
    COMPONENTS,
    DESIGN_DATE,
    DESIGN_REV,
    PROJECT_NAME,
    PROJECT_TITLE,
    RULES,
    XR872AT_PINS,
)

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROJ_DIR = ROOT / "design" / PROJECT_NAME
KICAD_SHARE = pathlib.Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\share\kicad")

ROOT_UUID = str(uuid.uuid5(uuid.NAMESPACE_DNS, f"voice-buddy.glm_design.{PROJECT_NAME}.root"))
SHEET_META = [
    ("01_power_reset", "01_Power_Reset_Decoupling", 2),
    ("02_soc_flash_rf", "02_SoC_Flash_Clock_RF", 3),
    ("03_audio_aec", "03_Audio_PA_AEC_LPF", 4),
    ("04_debug_ui_exp", "04_Debug_UI_Expansion_Mech", 5),
]
SHEET_UUIDS = {
    name: str(uuid.uuid5(uuid.NAMESPACE_DNS, f"voice-buddy.glm_design.{PROJECT_NAME}.sheet.{name}"))
    for name, _, _ in SHEET_META
}

SYM_UUIDS: dict[str, str] = {}


def det_uuid(key: str) -> str:
    return str(uuid.uuid5(uuid.NAMESPACE_DNS, f"voice-buddy.glm_design.{key}"))


def get_sym_uuid(ref: str) -> str:
    if ref not in SYM_UUIDS:
        SYM_UUIDS[ref] = det_uuid(f"sym.{ref}")
    return SYM_UUIDS[ref]


def extract_symbol_raw(lib_name: str, sym_name: str, custom_lib: pathlib.Path | None = None) -> str:
    path = custom_lib if custom_lib is not None else (KICAD_SHARE / "symbols" / f"{lib_name}.kicad_sym")
    txt = path.read_text(encoding="utf-8")
    marker = f'\t(symbol "{sym_name}"'
    idx = txt.find(marker)
    if idx < 0:
        raise ValueError(f"Symbol {lib_name}:{sym_name} not found in {path}")
    depth = 0
    for i in range(idx, len(txt)):
        if txt[i] == "(":
            depth += 1
        elif txt[i] == ")":
            depth -= 1
            if depth == 0:
                return txt[idx : i + 1]
    raise ValueError(f"Unclosed symbol {lib_name}:{sym_name}")


def flatten_symbol_for_embed(lib_id: str) -> str:
    """Return a self-contained `(symbol "lib:name" ...)` block for embedding in `.kicad_sch`."""
    lib_name, sym_name = lib_id.split(":", 1)
    if lib_name == "glm_xr872":
        blk = extract_symbol_raw(lib_name, sym_name, PROJ_DIR / "libs" / "glm_xr872.kicad_sym")
    else:
        blk = extract_symbol_raw(lib_name, sym_name)
        # Flatten `(extends "BaseName")` if present (e.g. Amplifier_Audio:PAM8302AAS -> PAM8302AAD)
        m_ext = re.search(r'\(extends "([^"]+)"\)', blk)
        if m_ext:
            base_name = m_ext.group(1)
            base_blk = extract_symbol_raw(lib_name, base_name)
            # Extract sub-symbols (base_name_0_1, base_name_1_1, ...) from base_blk
            sub_blocks = []
            pos = 0
            sub_marker = f'\t\t(symbol "{base_name}_'
            while True:
                sidx = base_blk.find(sub_marker, pos)
                if sidx < 0:
                    break
                depth = 0
                for i in range(sidx, len(base_blk)):
                    if base_blk[i] == "(":
                        depth += 1
                    elif base_blk[i] == ")":
                        depth -= 1
                        if depth == 0:
                            sub_blocks.append(base_blk[sidx : i + 1].replace(f'"{base_name}_', f'"{sym_name}_'))
                            pos = i + 1
                            break
            # Copy pin_numbers / pin_names / in_bom / on_board headers from base if absent
            blk = re.sub(r'\s*\(extends "[^"]+"\)', "", blk)
            insert_pos = blk.rfind(")")
            blk = blk[:insert_pos] + "\n" + "\n".join(sub_blocks) + "\n\t)"

    # Rename top-level symbol header to `"lib:name"` (sub-symbols keep `sym_name_0_1` etc.)
    blk = blk.replace(f'(symbol "{sym_name}"', f'(symbol "{lib_id}"', 1)
    return blk


def parse_symbol_pins(lib_id: str, embedded_blk: str) -> dict[str, tuple[float, float, float]]:
    """Return {pin_number: (px, py, angle)} in symbol-local coordinates (Y-up)."""
    pins: dict[str, tuple[float, float, float]] = {}
    for m in re.finditer(
        r'\(pin\s+\S+\s+\S+\s+\(at\s+([-\d.]+)\s+([-\d.]+)\s+([-\d.]+)\).*?\(number\s+"([^"]+)"',
        embedded_blk,
        re.S,
    ):
        px, py, ang, num = float(m.group(1)), float(m.group(2)), float(m.group(3)), m.group(4)
        pins[num] = (px, py, ang)
    return pins


def pin_world_xy(sx: float, sy: float, rot: int, px: float, py: float) -> tuple[float, float]:
    """Transform symbol-local (Y-up) pin coordinate to KiCad schematic canvas (Y-down)."""
    r = rot % 360
    if r == 0:
        rx, ry = px, py
    elif r == 90:
        rx, ry = -py, px
    elif r == 180:
        rx, ry = -px, -py
    elif r == 270:
        rx, ry = py, -px
    else:
        rad = math.radians(r)
        rx = px * math.cos(rad) - py * math.sin(rad)
        ry = px * math.sin(rad) + py * math.cos(rad)
    return round(sx + rx, 3), round(sy - ry, 3)


class SheetBuilder:
    def __init__(self, filename: str, title: str, page_num: int, sheet_uuid: str, paper: str = "A3"):
        self.filename = filename
        self.title = title
        self.page_num = page_num
        self.sheet_uuid = sheet_uuid
        self.paper = paper
        self.used_libs: dict[str, str] = {}
        self.pin_cache: dict[str, dict[str, tuple[float, float, float]]] = {}
        self.elements: list[str] = []
        self.pwr_idx = 0
        self.flg_idx = 0
        self.placed_pins: dict[str, dict[str, tuple[float, float, float]]] = {}

    def _ensure_lib(self, lib_id: str):
        if lib_id not in self.used_libs:
            blk = flatten_symbol_for_embed(lib_id)
            self.used_libs[lib_id] = blk
            self.pin_cache[lib_id] = parse_symbol_pins(lib_id, blk)

    def add_box(self, x1: float, y1: float, x2: float, y2: float, heading: str, note: str = ""):
        u = det_uuid(f"{self.filename}.box.{x1}.{y1}.{heading}")
        self.elements.append(
            f'\t(rectangle (start {x1} {y1}) (end {x2} {y2})\n'
            f'\t\t(stroke (width 0.254) (type dash) (color 80 100 130 1))\n'
            f'\t\t(fill (type none))\n'
            f'\t\t(uuid "{u}")\n'
            f'\t)'
        )
        self.add_text(x1 + 2.54, y1 + 3.81, heading, size=2.032, bold=True)
        if note:
            self.add_text(x1 + 2.54, y2 - 2.54, note, size=1.27, bold=False)

    def add_text(self, x: float, y: float, text: str, size: float = 1.524, bold: bool = False):
        u = det_uuid(f"{self.filename}.txt.{x}.{y}.{text[:32]}")
        esc = text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
        bstr = " (bold yes)" if bold else ""
        self.elements.append(
            f'\t(text "{esc}" (exclude_from_sim no)\n'
            f'\t\t(at {x} {y} 0)\n'
            f'\t\t(effects (font (size {size} {size}){bstr}) (justify left))\n'
            f'\t\t(uuid "{u}")\n'
            f'\t)'
        )

    def add_wire(self, x1: float, y1: float, x2: float, y2: float):
        if abs(x1 - x2) < 1e-4 and abs(y1 - y2) < 1e-4:
            return
        u = det_uuid(f"{self.filename}.w.{x1}.{y1}.{x2}.{y2}.{len(self.elements)}")
        self.elements.append(
            f'\t(wire (pts (xy {round(x1,3)} {round(y1,3)}) (xy {round(x2,3)} {round(y2,3)}))\n'
            f'\t\t(stroke (width 0) (type default))\n'
            f'\t\t(uuid "{u}")\n'
            f'\t)'
        )

    def add_junction(self, x: float, y: float):
        u = det_uuid(f"{self.filename}.j.{x}.{y}.{len(self.elements)}")
        self.elements.append(
            f'\t(junction (at {round(x,3)} {round(y,3)}) (diameter 0) (color 0 0 0 0) (uuid "{u}"))'
        )

    def add_no_connect(self, x: float, y: float):
        u = det_uuid(f"{self.filename}.nc.{x}.{y}.{len(self.elements)}")
        self.elements.append(f'\t(no_connect (at {round(x,3)} {round(y,3)}) (uuid "{u}"))')

    def add_label(self, name: str, x: float, y: float, angle: int = 0, global_lbl: bool = True):
        u = det_uuid(f"{self.filename}.lbl.{name}.{x}.{y}.{len(self.elements)}")
        just = "left" if angle == 0 else ("right" if angle == 180 else "left")
        if global_lbl:
            self.elements.append(
                f'\t(global_label "{name}" (shape bidirectional) (at {round(x,3)} {round(y,3)} {angle})\n'
                f'\t\t(effects (font (size 1.143 1.143)) (justify {just}))\n'
                f'\t\t(uuid "{u}")\n'
                f'\t\t(property "Intersheetrefs" "${{INTERSHEET_REFS}}" (at {round(x,3)} {round(y,3)} 0) (effects (font (size 1.0 1.0)) (hide yes)))\n'
                f'\t)'
            )
        else:
            self.elements.append(
                f'\t(label "{name}" (at {round(x,3)} {round(y,3)} {angle})\n'
                f'\t\t(effects (font (size 1.143 1.143)) (justify {just}))\n'
                f'\t\t(uuid "{u}")\n'
                f'\t)'
            )

    def place_power(self, lib_id: str, value: str, x: float, y: float, rot: int = 0):
        """Place power:GND, power:GNDA, or power:PWR_FLAG at exact pin point (x, y)."""
        self._ensure_lib(lib_id)
        if lib_id == "power:PWR_FLAG":
            self.flg_idx += 1
            ref = f"#FLG{self.page_num}{self.flg_idx:02d}"
        else:
            self.pwr_idx += 1
            ref = f"#PWR{self.page_num}{self.pwr_idx:02d}"
        su = det_uuid(f"{self.filename}.pwr.{ref}.{x}.{y}")
        path = f"/{ROOT_UUID}/{self.sheet_uuid}" if self.sheet_uuid != ROOT_UUID else f"/{ROOT_UUID}"
        val_dy = 3.81 if value in ("GND", "GNDA") else -3.81
        if rot == 180:
            val_dy = -val_dy
        self.elements.append(
            f'\t(symbol (lib_id "{lib_id}") (at {round(x,3)} {round(y,3)} {rot}) (unit 1)\n'
            f'\t\t(exclude_from_sim no) (in_bom no) (on_board no) (dnp no)\n'
            f'\t\t(uuid "{su}")\n'
            f'\t\t(property "Reference" "{ref}" (at {round(x,3)} {round(y+val_dy,3)} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'\t\t(property "Value" "{value}" (at {round(x,3)} {round(y+val_dy,3)} 0) (effects (font (size 1.143 1.143))))\n'
            f'\t\t(property "Footprint" "" (at {round(x,3)} {round(y,3)} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'\t\t(property "Datasheet" "" (at {round(x,3)} {round(y,3)} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'\t\t(pin "1" (uuid "{det_uuid(su + ".p1")}"))\n'
            f'\t\t(instances (project "{PROJECT_NAME}" (path "{path}" (reference "{ref}") (unit 1))))\n'
            f'\t)'
        )

    def place_component(self, ref: str, x: float, y: float, rot: int = 0, ref_off: tuple[float, float] = (2.54, -2.54), val_off: tuple[float, float] = (2.54, 0.0), auto_connect_pins: dict[str, str] | None = None):
        """Place a board component from COMPONENTS and return its world pin map."""
        c = next(item for item in COMPONENTS if item["ref"] == ref)
        self._ensure_lib(c["sym"])
        su = get_sym_uuid(ref)
        path = f"/{ROOT_UUID}/{self.sheet_uuid}"
        in_bom = "no" if (c["mount"] == "MECH" or ref.startswith("TP")) else "yes"
        dnp_str = "yes" if c["dnp"] else "no"
        lcsc_prop = ""
        if c["lcsc"]:
            lcsc_prop = f'\t\t(property "LCSC" "{c["lcsc"]}" (at {round(x,3)} {round(y,3)} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'

        pins_local = self.pin_cache[c["sym"]]
        pin_uuid_lines = "\n".join(
            f'\t\t(pin "{pnum}" (uuid "{det_uuid(su + ".p." + pnum)}"))'
            for pnum in pins_local
        )
        self.elements.append(
            f'\t(symbol (lib_id "{c["sym"]}") (at {round(x,3)} {round(y,3)} {rot}) (unit 1)\n'
            f'\t\t(exclude_from_sim no) (in_bom {in_bom}) (on_board yes) (dnp {dnp_str})\n'
            f'\t\t(uuid "{su}")\n'
            f'\t\t(property "Reference" "{ref}" (at {round(x+ref_off[0],3)} {round(y+ref_off[1],3)} 0) (effects (font (size 1.27 1.27)) (justify left)))\n'
            f'\t\t(property "Value" "{c["value"]}" (at {round(x+val_off[0],3)} {round(y+val_off[1],3)} 0) (effects (font (size 1.143 1.143)) (justify left)))\n'
            f'\t\t(property "Footprint" "{c["fp"]}" (at {round(x,3)} {round(y,3)} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'\t\t(property "Datasheet" "" (at {round(x,3)} {round(y,3)} 0) (effects (font (size 1.27 1.27)) (hide yes)))\n'
            f'{lcsc_prop}'
            f'{pin_uuid_lines}\n'
            f'\t\t(instances (project "{PROJECT_NAME}" (path "{path}" (reference "{ref}") (unit 1))))\n'
            f'\t)'
        )

        world: dict[str, tuple[float, float, float]] = {}
        for pnum, (px, py, pang) in pins_local.items():
            wx, wy = pin_world_xy(x, y, rot, px, py)
            # Outward direction angle in canvas degrees (0=right, 180=left, 90=up, 270=down)
            # In symbol Y-up, pin angle points FROM endpoint INTO body; outward is (pang + 180 + rot) % 360
            out_ang = int((pang + 180 + rot) % 360)
            world[pnum] = (wx, wy, out_ang)
        self.placed_pins[ref] = world

        # Auto-connect pins with explicit stub + global_label or power symbol or no_connect
        if auto_connect_pins is not None:
            for pnum, net in c["pins"].items():
                wx, wy, out_ang = world[pnum]
                if not net:
                    self.add_no_connect(wx, wy)
                else:
                    stub = 3.81 if auto_connect_pins.get(pnum) != "short" else 2.54
                    self.stub_net(wx, wy, out_ang, net, length=stub)
        return world

    def stub_net(self, wx: float, wy: float, out_ang: int, net: str, length: float = 3.81):
        rad = math.radians(out_ang)
        ex = round(wx + length * math.cos(rad), 3)
        ey = round(wy - length * math.sin(rad), 3)
        self.add_wire(wx, wy, ex, ey)
        if net in ("GND", "AGND"):
            if out_ang in (0, 180):
                # Drop down 2.54 mm to vertical GND/GNDA symbol
                self.add_wire(ex, ey, ex, round(ey + 2.54, 3))
                self.place_power("power:GND" if net == "GND" else "power:GNDA", net, ex, round(ey + 2.54, 3), rot=0)
            else:
                self.place_power("power:GND" if net == "GND" else "power:GNDA", net, ex, ey, rot=0 if out_ang == 270 else 180)
        else:
            lbl_ang = 0 if out_ang == 0 else (180 if out_ang == 180 else 0)
            self.add_label(net, ex, ey, angle=lbl_ang, global_lbl=True)

    def render(self, is_root: bool = False) -> str:
        libs_str = "\n".join(self.used_libs.values())
        elems_str = "\n".join(self.elements)
        path_str = f"/{ROOT_UUID}" if is_root else f"/{ROOT_UUID}/{self.sheet_uuid}"
        return (
            f'(kicad_sch\n'
            f'\t(version 20260306)\n'
            f'\t(generator "eeschema")\n'
            f'\t(generator_version "10.0")\n'
            f'\t(uuid "{self.sheet_uuid}")\n'
            f'\t(paper "{self.paper}")\n'
            f'\t(title_block\n'
            f'\t\t(title "XR872AT EVT V2 - {self.title}")\n'
            f'\t\t(date "{DESIGN_DATE}")\n'
            f'\t\t(rev "{DESIGN_REV}")\n'
            f'\t\t(company "voice-buddy / glm_design")\n'
            f'\t\t(comment 1 "XR872AT EVT V2 - KiCad 10 Single Source of Truth")\n'
            f'\t\t(comment 2 "NOT MANUFACTURING RELEASED - Pending Factory EQ & Sample Verification")\n'
            f'\t)\n'
            f'\t(lib_symbols\n{libs_str}\n\t)\n'
            f'{elems_str}\n'
            f'\t(sheet_instances\n'
            f'\t\t(path "{path_str}" (page "{self.page_num}"))\n'
            f'\t)\n'
            f'\t(embedded_fonts no)\n'
            f')\n'
        )


def build_root_sheet() -> SheetBuilder:
    sb = SheetBuilder(f"{PROJECT_NAME}.kicad_sch", "Architecture Overview", 1, ROOT_UUID, paper="A3")
    sb.add_text(25.4, 22.86, "VOICE BUDDY XR872AT EVT V2 - HIERARCHICAL SCHEMATIC OVERVIEW", size=3.048, bold=True)
    sb.add_text(
        25.4, 30.48,
        "Pure EVT Audio & RF Validation Platform (3.6-4.2V Regulated External Supply, 4-Layer JLC04161H-3313 Candidate)\n"
        "Key V2 Closures: 4x4 EPAD GND Vias | 100% Solid L2 GND Plane | Top-Layer Paired MIC & 2nd-Order Linear AEC | Local Flash Boot Recovery\n"
        "Firmware Delta Required: PA23 = TEST_PD (10k PD), AMP_EN moved to PA15, HOSC = 40MHz, BOARD_SWD_EN = 0 for QSPI Flash IO2/IO3",
        size=1.397,
    )

    positions = [
        (35.56, 60.96, 152.4, 76.2),
        (215.9, 60.96, 152.4, 76.2),
        (35.56, 157.48, 152.4, 76.2),
        (215.9, 157.48, 152.4, 76.2),
    ]
    summaries = {
        "01_power_reset": "3.6-4.2V Input (J1), SMBJ5.0A TVS, R1 0R IMEAS,\nPer-Pin XR872AT Decoupling Bank (C1-C10),\nSingle-Point AGND-GND Bridge (R2), Reset & PA23 PD,\nPower Rail Test Points (TP1-TP8).",
        "02_soc_flash_rf": "XR872AT QFN52 (U1), 40MHz Crystal (Y1 + C12/C13 DNP),\nW25Q64JVSSIQ 8MB QSPI Flash (U2) + Local J2 Boot Header,\n50ohm RF Pi-Match (C15/R9/C16) -> Hirose U.FL (J3).",
        "03_audio_aec": "Analog Electret MIC Frontend (J4 + RC Bias + Diff AC),\nPAM8302A Class-D PA (U3 + FB1 Isolated VBAT) -> J5 BTL,\n2nd-Order Diff AEC LPF + R20/R21 vs R22/R23 Polarity Swap.",
        "04_debug_ui_exp": "UART0/SWD Debug Header (J6), TWI/GPIO Exp Header (J7),\nTALK/WAKE/MUTE_SW Keys (SW2-SW4), STAT/NET LEDs (D1-D2),\n4x M3 Mounting Holes (H1-H4) & 3x SMT Fiducials (FID1-FID3).",
    }
    for (sname, stitle, pnum), (sx, sy, sw, sh) in zip(SHEET_META, positions):
        su = SHEET_UUIDS[sname]
        sb.elements.append(
            f'\t(sheet (at {sx} {sy}) (size {sw} {sh})\n'
            f'\t\t(exclude_from_sim no) (in_bom yes) (on_board yes) (dnp no)\n'
            f'\t\t(stroke (width 0.254) (type solid))\n'
            f'\t\t(fill (color 245 248 255 1))\n'
            f'\t\t(uuid "{su}")\n'
            f'\t\t(property "Sheetname" "{stitle}" (at {sx} {round(sy-1.5,3)} 0) (effects (font (size 1.778 1.778) (bold yes)) (justify left bottom)))\n'
            f'\t\t(property "Sheetfile" "{sname}.kicad_sch" (at {sx} {round(sy+sh+1.5,3)} 0) (effects (font (size 1.27 1.27)) (justify left top)))\n'
            f'\t\t(instances (project "{PROJECT_NAME}" (path "/{ROOT_UUID}" (page "{pnum}"))))\n'
            f'\t)'
        )
        sb.add_text(sx + 5.08, sy + 15.24, f"Page {pnum}: {sname}.kicad_sch\n\n{summaries[sname]}", size=1.397)
    return sb


def build_sheet_01() -> SheetBuilder:
    sb = SheetBuilder("01_power_reset.kicad_sch", "Power, Decoupling & Reset", 2, SHEET_UUIDS["01_power_reset"])

    # Section A: Input Power & Protection
    sb.add_box(20.32, 20.32, 177.8, 121.92, "1. EXTERNAL 3.6-4.2V REGULATED INPUT & PROTECTION",
               "EVT LAB SUPPLY ONLY: Set 3.6-4.2V w/ current limit. D3 SMBJ5.0A (Vc=9.2V) is ESD/surge only, not 5.5V OVP. Remove R1 to measure current.")

    j1 = sb.place_component("J1", 45.72, 53.34, rot=180, ref_off=(-5.08, -7.62), val_off=(-5.08, 7.62))
    # Pin 1 = VBAT_IN (50.80, 53.34), Pin 2 = GND (50.80, 50.80 -> route UP to avoid crossing VBAT_IN)
    x1, y1, _ = j1["1"]
    x2, y2, _ = j1["2"]
    sb.add_wire(x2, y2, x2 + 7.62, y2)
    sb.add_wire(x2 + 7.62, y2, x2 + 7.62, 40.64)
    sb.place_power("power:GND", "GND", x2 + 7.62, 40.64, rot=180)
    sb.add_wire(x2 + 7.62, 40.64, x2 + 15.24, 40.64)
    sb.add_junction(x2 + 7.62, 40.64)
    sb.place_power("power:PWR_FLAG", "PWR_FLAG", x2 + 15.24, 40.64)

    # VBAT_IN rail across to D3, TP1, R1
    d3 = sb.place_component("D3", 78.74, 68.58, rot=270, ref_off=(3.81, -2.54), val_off=(3.81, 1.27))
    r1 = sb.place_component("R1", 104.14, 53.34, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    c1 = sb.place_component("C1", 124.46, 68.58, rot=0, ref_off=(3.81, -2.54), val_off=(3.81, 1.27))
    tp1 = sb.place_component("TP1", 91.44, 43.18, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.0))
    tp2 = sb.place_component("TP2", 124.46, 43.18, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.0))

    # Connect VBAT_IN bus
    r1_p1 = r1["1"]  # left (rot=90: pin1(-0,2.54)->(-2.54,0))
    r1_p2 = r1["2"]  # right
    sb.add_wire(x1, y1, r1_p1[0], y1)
    sb.add_wire(r1_p1[0], y1, r1_p1[0], r1_p1[1])
    # D3 tap from VBAT_IN (rot=270: Pin 1 is TOP, Pin 2 is BOTTOM)
    sb.add_wire(d3["1"][0], y1, d3["1"][0], d3["1"][1])
    sb.add_junction(d3["1"][0], y1)
    sb.add_wire(d3["2"][0], d3["2"][1], d3["2"][0], 83.82)
    sb.place_power("power:GND", "GND", d3["2"][0], 83.82)
    # TP1 tap
    sb.add_wire(tp1["1"][0], tp1["1"][1], tp1["1"][0], y1)
    sb.add_junction(tp1["1"][0], y1)
    # VBAT_IN global label
    sb.add_label("VBAT_IN", 66.04, y1, angle=0, global_lbl=True)

    # VBAT bus after R1 -> C1, TP2, PWR_FLAG, global label
    sb.add_wire(r1_p2[0], r1_p2[1], 157.48, y1)
    c1_top = c1["1"] if c1["1"][1] < c1["2"][1] else c1["2"]
    c1_bot = c1["2"] if c1["1"][1] < c1["2"][1] else c1["1"]
    sb.add_wire(c1_top[0], y1, c1_top[0], c1_top[1])
    sb.add_junction(c1_top[0], y1)
    sb.add_wire(c1_bot[0], c1_bot[1], c1_bot[0], 83.82)
    sb.place_power("power:GND", "GND", c1_bot[0], 83.82)

    sb.add_wire(tp2["1"][0], tp2["1"][1], tp2["1"][0], y1)
    sb.add_junction(tp2["1"][0], y1)

    # PWR_FLAG for VBAT & GND
    sb.add_wire(147.32, y1, 147.32, 43.18)
    sb.add_junction(147.32, y1)
    sb.place_power("power:PWR_FLAG", "PWR_FLAG", 147.32, 43.18)
    sb.add_label("VBAT", 157.48, y1, angle=0, global_lbl=True)

    # Explicit GND PWR_FLAG block
    sb.place_power("power:GND", "GND", 157.48, 86.36)
    sb.add_wire(157.48, 86.36, 157.48, 78.74)
    sb.place_power("power:PWR_FLAG", "PWR_FLAG", 157.48, 78.74)

    # Section B: XR872AT Per-Pin Decoupling Bank & Single-Point AGND Bridge
    sb.add_box(190.5, 20.32, 398.78, 175.26, "2. XR872AT PER-PIN DECOUPLING BANK & SINGLE-POINT AGND BRIDGE",
               "Place C2-C10 immediately adjacent to their labeled XR872AT pins. AGND connects to GND ONLY via R2 (0R) near U1 Pin 23.")

    decap_specs = [
        # (ref, x, rail, gnd_net, note)
        ("C2",  210.82, "VBAT",        "GND",  "U1.51 VBAT"),
        ("C3",  233.68, "VDD_ANA_1V8", "GND",  "U1.50 VDD_ANA"),
        ("C4",  256.54, "VDDIO_3V3",   "GND",  "U1.49 VDD_EXT"),
        ("C5",  279.40, "VDD_DIG_1V1", "GND",  "U1.48 VDD_DIG"),
        ("C6",  302.26, "VDDIO_3V3",   "GND",  "U1.36 VDD_IO"),
        ("C7",  325.12, "VDD_ANA_1V8", "GND",  "U1.37 VDD_PSM"),
        ("C8",  347.98, "AVDD_2V8",    "AGND", "U1.26 AVDD"),
        ("C9",  365.76, "VRA1",        "AGND", "U1.20 VRA1"),
        ("C10", 383.54, "VRA2",        "AGND", "U1.19 VRA2"),
    ]
    y_cap = 63.50
    for cref, cx, rail, gnet, note in decap_specs:
        cp = sb.place_component(cref, cx, y_cap, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
        p_top = cp["1"]
        p_bot = cp["2"]
        sb.add_wire(p_top[0], p_top[1], p_top[0], 48.26)
        if rail == "VDD_DIG_1V1":
            sb.add_label(rail, p_top[0], 48.26, angle=0, global_lbl=True)
        else:
            sb.add_label(rail, p_top[0], 48.26, angle=0, global_lbl=True)
        sb.add_wire(p_bot[0], p_bot[1], p_bot[0], 78.74)
        sb.place_power("power:GND" if gnet == "GND" else "power:GNDA", gnet, p_bot[0], 78.74)
        sb.add_text(cx - 5.08, 86.36, note, size=1.016)

    # Single-point AGND <-> GND Star Bridge (R2) + AGND PWR_FLAG
    sb.add_text(208.28, 114.30, "SINGLE-POINT ANALOG GROUND STAR BRIDGE (PLACE NEAR U1 PIN 23)", size=1.27, bold=True)
    r2 = sb.place_component("R2", 254.0, 129.54, rot=90, ref_off=(-3.81, -5.08), val_off=(-3.81, 3.81))
    r2_l, r2_r = r2["1"], r2["2"]
    sb.add_wire(r2_l[0], r2_l[1], r2_l[0] - 10.16, r2_l[1])
    sb.add_wire(r2_l[0] - 10.16, r2_l[1], r2_l[0] - 10.16, 139.70)
    sb.place_power("power:GNDA", "AGND", r2_l[0] - 10.16, 139.70)
    sb.add_wire(r2_l[0] - 10.16, 129.54, r2_l[0] - 20.32, 129.54)
    sb.add_junction(r2_l[0] - 10.16, 129.54)
    sb.place_power("power:PWR_FLAG", "PWR_FLAG", r2_l[0] - 20.32, 129.54)

    sb.add_wire(r2_r[0], r2_r[1], r2_r[0] + 10.16, r2_r[1])
    sb.add_wire(r2_r[0] + 10.16, r2_r[1], r2_r[0] + 10.16, 139.70)
    sb.place_power("power:GND", "GND", r2_r[0] + 10.16, 139.70)

    # Section C: Reset & PA23 Test-Mode Strap
    sb.add_box(20.32, 137.16, 177.8, 241.30, "3. HARDWARE RESET (CHIP_PWD) & PA23 TEST-MODE STRAP",
               "CRITICAL: PA23 (Pin 27) MUST remain LOW on power-up/reset. AMP_EN is assigned to PA15 (Pin 43).")

    # CHIP_PWD RC reset + SW1
    r3 = sb.place_component("R3", 48.26, 165.10, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    c11 = sb.place_component("C11", 68.58, 190.50, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    sw1 = sb.place_component("SW1", 93.98, 190.50, rot=270, ref_off=(3.81, -2.54), val_off=(3.81, 1.27))
    sb.add_wire(r3["1"][0], r3["1"][1], r3["1"][0], 152.40)
    sb.add_label("VBAT", r3["1"][0], 152.40, angle=0, global_lbl=True)
    # RESET_N horizontal bus at y=177.80
    y_rst = 177.80
    sb.add_wire(r3["2"][0], r3["2"][1], r3["2"][0], y_rst)
    sb.add_wire(r3["2"][0], y_rst, 114.30, y_rst)
    sb.add_wire(c11["1"][0], y_rst, c11["1"][0], c11["1"][1])
    sb.add_junction(c11["1"][0], y_rst)
    sb.add_wire(c11["2"][0], c11["2"][1], c11["2"][0], 205.74)
    sb.place_power("power:GND", "GND", c11["2"][0], 205.74)
    # SW1 rot=270: Pin 1 is TOP (RESET_N), Pin 2 is BOTTOM (GND)
    sb.add_wire(sw1["1"][0], y_rst, sw1["1"][0], sw1["1"][1])
    sb.add_junction(sw1["1"][0], y_rst)
    sb.add_wire(sw1["2"][0], sw1["2"][1], sw1["2"][0], 205.74)
    sb.place_power("power:GND", "GND", sw1["2"][0], 205.74)
    sb.add_label("RESET_N", 114.30, y_rst, angle=0, global_lbl=True)

    # PA23 TEST_PD pull-down
    r4 = sb.place_component("R4", 147.32, 190.50, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    sb.add_wire(r4["1"][0], r4["1"][1], r4["1"][0], 177.80)
    sb.add_label("TEST_PD", r4["1"][0], 177.80, angle=0, global_lbl=True)
    sb.add_wire(r4["2"][0], r4["2"][1], r4["2"][0], 205.74)
    sb.place_power("power:GND", "GND", r4["2"][0], 205.74)

    # Section D: Power Rail Probe Test Points (TP3..TP8)
    sb.add_box(190.5, 187.96, 398.78, 241.30, "4. POWER RAIL BRING-UP TEST POINTS (PROBE REFERENCE)",
               "Verify all 6 voltage domains before enabling Wi-Fi or PA. See bringup.md for step-by-step sequence.")
    tp_list = [
        ("TP3", 215.90, "VDDIO_3V3",   False),
        ("TP4", 246.38, "VDD_ANA_1V8", False),
        ("TP5", 276.86, "VDD_DIG_1V1", False),
        ("TP6", 307.34, "AVDD_2V8",    False),
        ("TP7", 337.82, "GND",         True),
        ("TP8", 368.30, "AGND",        True),
    ]
    for tref, tx, tnet, is_gnd in tp_list:
        tp = sb.place_component(tref, tx, 215.90, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
        wx, wy, _ = tp["1"]
        sb.add_wire(wx, wy, wx, 223.52)
        if is_gnd:
            sb.place_power("power:GND" if tnet == "GND" else "power:GNDA", tnet, wx, 223.52)
        else:
            sb.add_label(tnet, wx, 223.52, angle=0, global_lbl=True)

    return sb


def build_sheet_02() -> SheetBuilder:
    sb = SheetBuilder("02_soc_flash_rf.kicad_sch", "SoC, XTAL, Flash & RF", 3, SHEET_UUIDS["02_soc_flash_rf"])

    # Section A: XR872AT Main SoC (centered)
    sb.add_box(134.62, 20.32, 261.62, 241.30, "1. XR872AT MAIN SoC (QFN52 + EPAD)",
               "EPAD Pin 53 uses 4x4 (16) thermal vias to L2 GND. Unused pins marked NC.")
    u1 = sb.place_component("U1", 198.12, 134.62, rot=0, ref_off=(-17.78, -40.64), val_off=(17.78, -40.64))

    # Connect every U1 pin cleanly with a 5.08 mm stub + global label or no_connect
    for pnum, net in next(c["pins"] for c in COMPONENTS if c["ref"] == "U1").items():
        wx, wy, out_ang = u1[pnum]
        if not net:
            sb.add_no_connect(wx, wy)
        else:
            ex = round(wx + (5.08 if out_ang == 0 else -5.08), 3)
            ey = wy
            sb.add_wire(wx, wy, ex, ey)
            if net in ("GND", "AGND"):
                # Go outward 5.08 then down 2.54 for clean vertical GND symbol
                gx = round(ex + (2.54 if out_ang == 0 else -2.54), 3)
                sb.add_wire(ex, ey, gx, ey)
                sb.add_wire(gx, ey, gx, ey + 2.54)
                sb.place_power("power:GND" if net == "GND" else "power:GNDA", net, gx, ey + 2.54)
            else:
                sb.add_label(net, ex, ey, angle=(0 if out_ang == 0 else 180), global_lbl=True)

    # Section B: 40MHz Crystal (Top-Left)
    sb.add_box(20.32, 20.32, 124.46, 99.06, "2. 40MHz CRYSTAL (PLACE < 10mm FROM U1)",
               "XTAL1 + XTAL2 < 250mil total. C12/C13 DNP (tune via SDD).")
    y1 = sb.place_component("Y1", 68.58, 53.34, rot=0, ref_off=(-5.08, -7.62), val_off=(5.08, -7.62))
    c12 = sb.place_component("C12", 45.72, 71.12, rot=0, ref_off=(-10.16, -2.54), val_off=(-10.16, 1.27))
    c13 = sb.place_component("C13", 91.44, 71.12, rot=0, ref_off=(5.08, -2.54), val_off=(5.08, 1.27))

    # Wire Y1 Pin 1 -> XTAL1 + C12
    sb.add_wire(y1["1"][0], y1["1"][1], 45.72, y1["1"][1])
    sb.add_wire(45.72, y1["1"][1], 45.72, c12["1"][1])
    sb.add_wire(45.72, y1["1"][1], 35.56, y1["1"][1])
    sb.add_junction(45.72, y1["1"][1])
    sb.add_label("XTAL1", 35.56, y1["1"][1], angle=180, global_lbl=True)
    sb.add_wire(c12["2"][0], c12["2"][1], c12["2"][0], 83.82)
    sb.place_power("power:GND", "GND", c12["2"][0], 83.82)

    # Wire Y1 Pin 3 -> XTAL2 + C13
    sb.add_wire(y1["3"][0], y1["3"][1], 91.44, y1["3"][1])
    sb.add_wire(91.44, y1["3"][1], 91.44, c13["1"][1])
    sb.add_wire(91.44, y1["3"][1], 104.14, y1["3"][1])
    sb.add_junction(91.44, y1["3"][1])
    sb.add_label("XTAL2", 104.14, y1["3"][1], angle=0, global_lbl=True)
    sb.add_wire(c13["2"][0], c13["2"][1], c13["2"][0], 83.82)
    sb.place_power("power:GND", "GND", c13["2"][0], 83.82)

    # Y1 GND pins (2 & 4 share same location in Crystal_GND24)
    yg = y1["2"]
    sb.add_wire(yg[0], yg[1], yg[0], 83.82)
    sb.place_power("power:GND", "GND", yg[0], 83.82)

    # Section C: RF 50ohm Pi-Match + Hirose U.FL (Bottom-Left)
    sb.add_box(20.32, 109.22, 124.46, 241.30, "3. 2.4GHz RF 50-OHM PI-MATCH & U.FL",
               "50ohm CPWG on L1 (0.20mm on JLC04161H-3313), L2 solid GND, L3 voided under RF. C15/C16 DNP.")
    r9 = sb.place_component("R9", 68.58, 139.70, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    c15 = sb.place_component("C15", 50.80, 154.94, rot=0, ref_off=(-8.89, -2.54), val_off=(-8.89, 1.27))
    c16 = sb.place_component("C16", 86.36, 154.94, rot=0, ref_off=(3.81, -2.54), val_off=(3.81, 1.27))
    j3 = sb.place_component("J3", 106.68, 139.70, rot=0, ref_off=(-2.54, -7.62), val_off=(-2.54, 7.62))

    # RF_SOC -> C15 -> R9.1
    sb.add_wire(35.56, 139.70, r9["1"][0], 139.70)
    sb.add_wire(c15["1"][0], 139.70, c15["1"][0], c15["1"][1])
    sb.add_junction(c15["1"][0], 139.70)
    sb.add_label("RF_SOC", 35.56, 139.70, angle=180, global_lbl=True)
    sb.add_wire(c15["2"][0], c15["2"][1], c15["2"][0], 167.64)
    sb.place_power("power:GND", "GND", c15["2"][0], 167.64)
    # R9.2 -> C16 -> J3.1 (RF_PORT)
    sb.add_wire(r9["2"][0], 139.70, j3["1"][0], 139.70)
    sb.add_label("RF_PORT", 93.98, 139.70, angle=0, global_lbl=False)
    sb.add_wire(c16["1"][0], 139.70, c16["1"][0], c16["1"][1])
    sb.add_junction(c16["1"][0], 139.70)
    sb.add_wire(c16["2"][0], c16["2"][1], c16["2"][0], 167.64)
    sb.place_power("power:GND", "GND", c16["2"][0], 167.64)
    sb.add_wire(j3["2"][0], j3["2"][1], j3["2"][0], 167.64)
    sb.place_power("power:GND", "GND", j3["2"][0], 167.64)

    # Section D: QSPI Flash (W25Q64JVSSIQ) + Local Boot Recovery (Right)
    sb.add_box(271.78, 20.32, 398.78, 241.30, "4. QSPI NOR FLASH (8MB WHITELIST) & LOCAL BOOT RECOVERY",
               "U2 placed <15mm from U1. Short J2 pins (1-3)&(2-4) during reset for UART download; remove before boot.")
    u2 = sb.place_component("U2", 332.74, 83.82, rot=0, ref_off=(12.70, -10.16), val_off=(12.70, -6.35))
    # Wire U2 pins (out_ang: 0=right, 90=UP, 180=left, 270=DOWN)
    u2_nets = next(c["pins"] for c in COMPONENTS if c["ref"] == "U2")
    for pnum, net in u2_nets.items():
        wx, wy, out_ang = u2[pnum]
        if out_ang == 180:  # left pins 1,6,5,2,3,7
            sb.add_wire(wx, wy, wx - 7.62, wy)
            sb.add_label(net, wx - 7.62, wy, angle=180, global_lbl=True)
        elif out_ang == 90:  # top pin 8 VCC (points UP)
            sb.add_wire(wx, wy, wx, wy - 5.08)
            sb.add_label(net, wx, wy - 5.08, angle=0, global_lbl=True)
        elif out_ang == 270:  # bottom pin 4 GND (points DOWN)
            sb.add_wire(wx, wy, wx, wy + 5.08)
            sb.place_power("power:GND", "GND", wx, wy + 5.08)

    # Flash decap C14 + CLK damping R5 + pull-ups R6, R7, R8
    c14 = sb.place_component("C14", 373.38, 76.20, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    sb.add_wire(c14["1"][0], c14["1"][1], c14["1"][0], 63.50)
    sb.add_label("VDDIO_3V3", c14["1"][0], 63.50, angle=0, global_lbl=True)
    sb.add_wire(c14["2"][0], c14["2"][1], c14["2"][0], 88.90)
    sb.place_power("power:GND", "GND", c14["2"][0], 88.90)

    r5 = sb.place_component("R5", 314.96, 134.62, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    sb.add_wire(r5["1"][0], r5["1"][1], r5["1"][0] - 7.62, r5["1"][1])
    sb.add_label("FLASH_CLK_MCU", r5["1"][0] - 7.62, r5["1"][1], angle=180, global_lbl=True)
    sb.add_wire(r5["2"][0], r5["2"][1], r5["2"][0] + 7.62, r5["2"][1])
    sb.add_label("FLASH_CLK", r5["2"][0] + 7.62, r5["2"][1], angle=0, global_lbl=True)

    for rref, rx, rnet in [
        ("R6", 347.98, "FLASH_CS_N"),
        ("R7", 365.76, "FLASH_IO2_BOOT2"),
        ("R8", 383.54, "FLASH_IO3_BOOT3"),
    ]:
        rp = sb.place_component(rref, rx, 134.62, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
        sb.add_wire(rp["1"][0], rp["1"][1], rp["1"][0], 121.92)
        sb.add_label("VDDIO_3V3", rp["1"][0], 121.92, angle=0, global_lbl=True)
        sb.add_wire(rp["2"][0], rp["2"][1], rp["2"][0], 147.32)
        sb.add_label(rnet, rp["2"][0], 147.32, angle=0, global_lbl=True)

    # Local Boot Recovery Header J2 (1x4P)
    j2 = sb.place_component("J2", 342.90, 193.04, rot=0, ref_off=(3.81, -7.62), val_off=(3.81, 7.62))
    j2_nets = next(c["pins"] for c in COMPONENTS if c["ref"] == "J2")
    for pnum, net in j2_nets.items():
        wx, wy, _ = j2[pnum]
        sb.add_wire(wx, wy, wx - 7.62, wy)
        if net == "GND":
            sb.add_wire(wx - 7.62, wy, wx - 15.24, wy)
            if pnum == "3":
                sb.add_wire(wx - 15.24, wy, wx - 15.24, j2["4"][1])
                sb.add_junction(wx - 15.24, j2["4"][1])
                sb.add_wire(wx - 15.24, j2["4"][1], wx - 15.24, j2["4"][1] + 7.62)
                sb.place_power("power:GND", "GND", wx - 15.24, j2["4"][1] + 7.62)
        else:
            sb.add_label(net, wx - 7.62, wy, angle=180, global_lbl=True)

    return sb


def build_sheet_03() -> SheetBuilder:
    sb = SheetBuilder("03_audio_aec.kicad_sch", "MIC, PA & AEC Filter", 4, SHEET_UUIDS["03_audio_aec"])

    # Band 1: Analog Electret MIC Frontend
    sb.add_box(20.32, 17.78, 398.78, 93.98, "1. ANALOG ELECTRET MICROPHONE FRONTEND (TOP-LAYER PAIRED OVER AGND)",
               "AVDD_2V8 -> R10(2.2k)/C17(1uF) -> R11(1.1k)/C18(100pF) -> J4 Electret MIC -> Diff AC C19/C20 -> MIC_P / MIC_N.")
    j4 = sb.place_component("J4", 45.72, 60.96, rot=180, ref_off=(-5.08, -7.62), val_off=(-5.08, 7.62))
    r11 = sb.place_component("R11", 91.44, 53.34, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    c18 = sb.place_component("C18", 114.30, 66.04, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    r10 = sb.place_component("R10", 142.24, 38.10, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    c17 = sb.place_component("C17", 160.02, 55.88, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    c19 = sb.place_component("C19", 215.90, 45.72, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    c20 = sb.place_component("C20", 215.90, 68.58, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))

    # J4.1 -> MIC_BIAS_SIG bus (y_mic = 60.96) -> R11.2, C18.1, C19.1
    y_mic = 60.96
    sb.add_wire(j4["1"][0], j4["1"][1], j4["1"][0], y_mic)
    sb.add_wire(j4["1"][0], y_mic, 195.58, y_mic)
    sb.add_wire(195.58, y_mic, 195.58, c19["1"][1])
    sb.add_wire(195.58, c19["1"][1], c19["1"][0], c19["1"][1])
    sb.add_label("MIC_BIAS_SIG", 177.80, y_mic, angle=0, global_lbl=False)
    sb.add_wire(r11["2"][0], r11["2"][1], r11["2"][0], y_mic)
    sb.add_junction(r11["2"][0], y_mic)
    sb.add_wire(c18["1"][0], y_mic, c18["1"][0], c18["1"][1])
    sb.add_junction(c18["1"][0], y_mic)
    sb.add_wire(c18["2"][0], c18["2"][1], c18["2"][0], 78.74)
    sb.place_power("power:GNDA", "AGND", c18["2"][0], 78.74)
    # J4.2 -> AGND (route UP to 58.42 then LEFT to 58.42? Wait: J4 rot=180 Pin 2 is at (50.80, 58.42), Pin 1 is at (50.80, 60.96)!
    # Route J4.2 UP to 53.34 and LEFT-DOWN to 53.34, x=35.56 so it NEVER crosses y_mic=60.96!)
    sb.add_wire(j4["2"][0], j4["2"][1], 68.58, j4["2"][1])
    sb.add_wire(68.58, j4["2"][1], 68.58, 53.34)
    sb.place_power("power:GNDA", "AGND", 68.58, 53.34, rot=180)
    # R10.2 (y=40.64) -> y_rc=43.18 -> R11.1 (y=50.80) & C17.1 (y=53.34)
    y_rc = 43.18
    sb.add_wire(r11["1"][0], r11["1"][1], r11["1"][0], y_rc)
    sb.add_wire(r11["1"][0], y_rc, c17["1"][0], y_rc)
    sb.add_label("MIC_BIAS_RC", 114.30, y_rc, angle=0, global_lbl=False)
    sb.add_wire(r10["2"][0], r10["2"][1], r10["2"][0], y_rc)
    sb.add_junction(r10["2"][0], y_rc)
    sb.add_wire(c17["1"][0], y_rc, c17["1"][0], c17["1"][1])
    sb.add_wire(c17["2"][0], c17["2"][1], c17["2"][0], 78.74)
    sb.place_power("power:GNDA", "AGND", c17["2"][0], 78.74)
    # R10.1 (y=35.56) -> UP to 30.48 -> AVDD_2V8 (never crosses y_rc=45.72!)
    sb.add_wire(r10["1"][0], r10["1"][1], r10["1"][0], 30.48)
    sb.add_label("AVDD_2V8", r10["1"][0], 30.48, angle=0, global_lbl=True)
    # C19.2 -> MIC_P
    sb.add_wire(c19["2"][0], c19["2"][1], 241.30, c19["2"][1])
    sb.add_label("MIC_P", 241.30, c19["2"][1], angle=0, global_lbl=True)
    # C20.1 -> AGND, C20.2 -> MIC_N
    sb.add_wire(c20["1"][0], c20["1"][1], 195.58, c20["1"][1])
    sb.add_wire(195.58, c20["1"][1], 195.58, 78.74)
    sb.place_power("power:GNDA", "AGND", 195.58, 78.74)
    sb.add_wire(c20["2"][0], c20["2"][1], 241.30, c20["2"][1])
    sb.add_label("MIC_N", 241.30, c20["2"][1], angle=0, global_lbl=True)

    # Band 2: Class-D Speaker PA (PAM8302A) with Ferrite-Isolated VBAT
    sb.add_box(20.32, 99.06, 398.78, 175.26, "2. CLASS-D SPEAKER AMPLIFIER (PAM8302A, PSEUDO-DIFF INPUT, FERRITE-ISOLATED VBAT)",
               "AMP_EN (PA15) pulled LOW 100k at boot. BTL OUTPUT J5: DO NOT GROUND SPK_P or SPK_N.")
    c23 = sb.place_component("C23", 66.04, 121.92, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    r12 = sb.place_component("R12", 96.52, 121.92, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    c24 = sb.place_component("C24", 66.04, 139.70, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    r13 = sb.place_component("R13", 96.52, 139.70, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    r14 = sb.place_component("R14", 137.16, 152.40, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    u3 = sb.place_component("U3", 180.34, 132.08, rot=0, ref_off=(10.16, -12.70), val_off=(10.16, -8.89))
    fb1 = sb.place_component("FB1", 271.78, 114.30, rot=270, ref_off=(-10.16, -2.54), val_off=(-10.16, 2.54))
    # C21/C22 decouple VBAT_PA (PA side of FB1); SPK_P/SPK_N drop down immediately right of U3 so zero wire crosses C21/C22!
    c21 = sb.place_component("C21", 226.06, 127.00, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    c22 = sb.place_component("C22", 243.84, 127.00, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    j5 = sb.place_component("J5", 243.84, 152.40, rot=0, ref_off=(3.81, -6.35), val_off=(3.81, 6.35))
    tp9 = sb.place_component("TP9", 218.44, 165.10, rot=180, ref_off=(-12.70, -2.54), val_off=(-12.70, 0.5))
    tp10 = sb.place_component("TP10", 226.06, 167.64, rot=180, ref_off=(-15.24, -2.54), val_off=(-15.24, 0.5))

    # Wire DAC_OUT -> C23 -> R12 -> U3.3 (IN+)
    sb.add_wire(45.72, 121.92, c23["1"][0], 121.92)
    sb.add_label("DAC_OUT", 45.72, 121.92, angle=180, global_lbl=True)
    sb.add_wire(c23["2"][0], 121.92, r12["1"][0], 121.92)
    sb.add_label("DAC_AC", 78.74, 121.92, angle=0, global_lbl=False)
    sb.add_wire(r12["2"][0], 121.92, u3["3"][0], 121.92)
    sb.add_wire(u3["3"][0], 121.92, u3["3"][0], u3["3"][1])
    sb.add_label("AMP_IN_P", 137.16, 121.92, angle=0, global_lbl=False)
    # Wire AGND -> C24 -> R13 -> U3.4 (IN-)
    sb.add_wire(50.80, 139.70, c24["1"][0], 139.70)
    sb.add_wire(50.80, 139.70, 50.80, 149.86)
    sb.place_power("power:GNDA", "AGND", 50.80, 149.86)
    sb.add_wire(c24["2"][0], 139.70, r13["1"][0], 139.70)
    sb.add_label("AMP_AC_N", 78.74, 139.70, angle=0, global_lbl=False)
    sb.add_wire(r13["2"][0], 139.70, u3["4"][0], 139.70)
    sb.add_wire(u3["4"][0], 139.70, u3["4"][0], u3["4"][1])
    sb.add_label("AMP_IN_N", 121.92, 139.70, angle=0, global_lbl=False)
    # Wire AMP_EN -> R14 -> U3.1 (~SD)
    sb.add_wire(121.92, u3["1"][1], u3["1"][0], u3["1"][1])
    sb.add_label("AMP_EN", 121.92, u3["1"][1], angle=180, global_lbl=True)
    sb.add_wire(r14["1"][0], u3["1"][1], r14["1"][0], r14["1"][1])
    sb.add_junction(r14["1"][0], u3["1"][1])
    sb.add_wire(r14["2"][0], r14["2"][1], r14["2"][0], 165.10)
    sb.place_power("power:GND", "GND", r14["2"][0], 165.10)
    # U3.2 NC
    sb.add_no_connect(u3["2"][0], u3["2"][1])
    # U3.6 VBAT_PA (left of FB1, FB1 rot=270: Pin 2 LEFT=VBAT_PA, Pin 1 RIGHT=VBAT) + PWR_FLAG + C21/C22
    sb.add_wire(u3["6"][0], u3["6"][1], u3["6"][0], 114.30)
    sb.add_wire(u3["6"][0], 114.30, fb1["2"][0], 114.30)
    sb.add_label("VBAT_PA", 254.00, 114.30, angle=0, global_lbl=False)
    sb.add_wire(fb1["1"][0], 114.30, 302.26, 114.30)
    sb.add_label("VBAT", 302.26, 114.30, angle=0, global_lbl=True)
    sb.add_wire(c21["1"][0], 114.30, c21["1"][0], c21["1"][1])
    sb.add_junction(c21["1"][0], 114.30)
    sb.add_wire(c21["2"][0], c21["2"][1], c21["2"][0], 139.70)
    sb.place_power("power:GND", "GND", c21["2"][0], 139.70)
    sb.add_wire(c22["1"][0], 114.30, c22["1"][0], c22["1"][1])
    sb.add_junction(c22["1"][0], 114.30)
    sb.add_wire(c22["2"][0], c22["2"][1], c22["2"][0], 139.70)
    sb.place_power("power:GND", "GND", c22["2"][0], 139.70)
    # PWR_FLAG on VBAT_PA (driven via passive FB1)
    sb.add_wire(203.20, 114.30, 203.20, 109.22)
    sb.add_junction(203.20, 114.30)
    sb.place_power("power:PWR_FLAG", "PWR_FLAG", 203.20, 109.22)
    # U3.7 GND
    sb.add_wire(u3["7"][0], u3["7"][1], u3["7"][0], 165.10)
    sb.place_power("power:GND", "GND", u3["7"][0], 165.10)
    # U3.5 SPK_P -> J5.1 & TP9; U3.8 SPK_N -> J5.2 & TP10 (drop down at x=213.36/208.28, well left of C21/C22)
    sb.add_wire(u3["5"][0], u3["5"][1], 213.36, u3["5"][1])
    sb.add_wire(213.36, u3["5"][1], 213.36, j5["1"][1])
    sb.add_wire(213.36, j5["1"][1], j5["1"][0], j5["1"][1])
    sb.add_label("SPK_P", 213.36, j5["1"][1], angle=0, global_lbl=True)
    sb.add_wire(tp9["1"][0], tp9["1"][1], tp9["1"][0], j5["1"][1])
    sb.add_junction(tp9["1"][0], j5["1"][1])

    sb.add_wire(u3["8"][0], u3["8"][1], 208.28, u3["8"][1])
    sb.add_wire(208.28, u3["8"][1], 208.28, j5["2"][1])
    sb.add_wire(208.28, j5["2"][1], 226.06, j5["2"][1])
    sb.add_wire(226.06, j5["2"][1], 226.06, j5["2"][1] + 5.08)
    sb.add_wire(226.06, j5["2"][1] + 5.08, j5["2"][0], j5["2"][1] + 5.08)
    sb.add_wire(j5["2"][0], j5["2"][1] + 5.08, j5["2"][0], j5["2"][1])
    sb.add_label("SPK_N", 213.36, j5["2"][1], angle=0, global_lbl=True)
    sb.add_wire(tp10["1"][0], tp10["1"][1], tp10["1"][0], j5["2"][1])
    sb.add_junction(tp10["1"][0], j5["2"][1])

    # Band 3: 2nd-Order Differential AEC LPF + Polarity Swap Matrix (ends left of A3 title block at x=289.56)
    sb.add_box(20.32, 180.34, 289.56, 271.78, "3. 2ND-ORDER DIFFERENTIAL AEC LPF (-20.8dB, fc~39.8kHz) & LINEIN POLARITY SWAP",
               "MUTUALLY EXCLUSIVE: Default FIT R20/R21 (Datasheet Pin22=LINEP, Pin21=LINEN). Remove R20/R21 before fitting R22/R23.")
    r15 = sb.place_component("R15", 53.34, 200.66, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    r16 = sb.place_component("R16", 53.34, 241.30, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    c25 = sb.place_component("C25", 73.66, 213.36, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    c26 = sb.place_component("C26", 73.66, 251.46, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    c27 = sb.place_component("C27", 96.52, 200.66, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    c28 = sb.place_component("C28", 96.52, 241.30, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    r17 = sb.place_component("R17", 129.54, 200.66, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    r18 = sb.place_component("R18", 129.54, 241.30, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    r19 = sb.place_component("R19", 160.02, 220.98, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    c29 = sb.place_component("C29", 182.88, 220.98, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
    tp11 = sb.place_component("TP11", 160.02, 193.04, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.0))
    tp12 = sb.place_component("TP12", 160.02, 248.92, rot=180, ref_off=(-10.16, -2.54), val_off=(-10.16, 0.5))
    c30 = sb.place_component("C30", 215.90, 200.66, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    c31 = sb.place_component("C31", 215.90, 241.30, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
    # Polarity swap resistors (R20/R21 FIT, R22/R23 DNP)
    r20 = sb.place_component("R20", 269.24, 200.66, rot=90, ref_off=(0.0, -3.81), val_off=(0.0, 3.81))
    r21 = sb.place_component("R21", 269.24, 241.30, rot=90, ref_off=(0.0, -3.81), val_off=(0.0, 3.81))
    r22 = sb.place_component("R22", 269.24, 213.36, rot=90, ref_off=(0.0, -3.81), val_off=(0.0, 3.81))
    r23 = sb.place_component("R23", 269.24, 228.60, rot=90, ref_off=(0.0, -3.81), val_off=(0.0, 3.81))

    # Wire Stage 1: SPK_P -> R15 -> AEC_STG1_P -> C25 & C27
    sb.add_wire(35.56, 200.66, r15["1"][0], 200.66)
    sb.add_label("SPK_P", 35.56, 200.66, angle=180, global_lbl=True)
    sb.add_wire(r15["2"][0], 200.66, c27["1"][0], 200.66)
    sb.add_label("AEC_STG1_P", 76.20, 200.66, angle=0, global_lbl=False)
    sb.add_wire(c25["1"][0], 200.66, c25["1"][0], c25["1"][1])
    sb.add_junction(c25["1"][0], 200.66)
    sb.add_wire(c25["2"][0], c25["2"][1], c25["2"][0], 223.52)
    sb.place_power("power:GND", "GND", c25["2"][0], 223.52)

    sb.add_wire(35.56, 241.30, r16["1"][0], 241.30)
    sb.add_label("SPK_N", 35.56, 241.30, angle=180, global_lbl=True)
    sb.add_wire(r16["2"][0], 241.30, c28["1"][0], 241.30)
    sb.add_label("AEC_STG1_N", 76.20, 241.30, angle=0, global_lbl=False)
    sb.add_wire(c26["1"][0], 241.30, c26["1"][0], c26["1"][1])
    sb.add_junction(c26["1"][0], 241.30)
    sb.add_wire(c26["2"][0], c26["2"][1], c26["2"][0], 259.08)
    sb.place_power("power:GND", "GND", c26["2"][0], 259.08)

    # Wire Stage 2: C27 -> R17 -> AEC_FILT_P (R19.1, C29.1, TP11, C30.1)
    sb.add_wire(c27["2"][0], 200.66, r17["1"][0], 200.66)
    sb.add_label("AEC_MID_P", 106.68, 200.66, angle=0, global_lbl=False)
    sb.add_wire(r17["2"][0], 200.66, c30["1"][0], 200.66)
    sb.add_label("AEC_FILT_P", 190.50, 200.66, angle=0, global_lbl=False)
    sb.add_wire(r19["1"][0], 200.66, r19["1"][0], r19["1"][1])
    sb.add_junction(r19["1"][0], 200.66)
    sb.add_wire(c29["1"][0], 200.66, c29["1"][0], c29["1"][1])
    sb.add_junction(c29["1"][0], 200.66)
    sb.add_wire(tp11["1"][0], tp11["1"][1], tp11["1"][0], 200.66)

    sb.add_wire(c28["2"][0], 241.30, r18["1"][0], 241.30)
    sb.add_label("AEC_MID_N", 106.68, 241.30, angle=0, global_lbl=False)
    sb.add_wire(r18["2"][0], 241.30, c31["1"][0], 241.30)
    sb.add_label("AEC_FILT_N", 190.50, 241.30, angle=0, global_lbl=False)
    sb.add_wire(r19["2"][0], r19["2"][1], r19["2"][0], 241.30)
    sb.add_junction(r19["2"][0], 241.30)
    sb.add_wire(c29["2"][0], c29["2"][1], c29["2"][0], 241.30)
    sb.add_junction(c29["2"][0], 241.30)
    sb.add_wire(tp12["1"][0], tp12["1"][1], tp12["1"][0], 241.30)

    # Wire C30/C31 -> Polarity Swap Matrix -> LINE_PHYS22 / LINE_PHYS21
    sb.add_wire(c30["2"][0], 200.66, r20["1"][0], 200.66)
    sb.add_label("AEC_AC_P", 236.22, 200.66, angle=0, global_lbl=False)
    sb.add_wire(251.46, 200.66, 251.46, 213.36)
    sb.add_junction(251.46, 200.66)
    sb.add_wire(251.46, 213.36, r22["1"][0], 213.36)

    sb.add_wire(c31["2"][0], 241.30, r21["1"][0], 241.30)
    sb.add_label("AEC_AC_N", 236.22, 241.30, angle=0, global_lbl=False)
    sb.add_wire(251.46, 241.30, 251.46, 228.60)
    sb.add_junction(251.46, 241.30)
    sb.add_wire(251.46, 228.60, r23["1"][0], 228.60)

    # Outputs: R20.2 -> LINE_PHYS22, R23.2 -> LINE_PHYS22; R21.2 -> LINE_PHYS21, R22.2 -> LINE_PHYS21
    sb.add_wire(r20["2"][0], 200.66, 309.88, 200.66)
    sb.add_label("LINE_PHYS22", 309.88, 200.66, angle=0, global_lbl=True)
    sb.add_wire(r22["2"][0], 213.36, 309.88, 213.36)
    sb.add_label("LINE_PHYS21", 309.88, 213.36, angle=0, global_lbl=True)

    sb.add_wire(r23["2"][0], 228.60, 309.88, 228.60)
    sb.add_label("LINE_PHYS22", 309.88, 228.60, angle=0, global_lbl=True)
    sb.add_wire(r21["2"][0], 241.30, 309.88, 241.30)
    sb.add_label("LINE_PHYS21", 309.88, 241.30, angle=0, global_lbl=True)

    return sb


def build_sheet_04() -> SheetBuilder:
    sb = SheetBuilder("04_debug_ui_exp.kicad_sch", "Debug, UI & Mechanical", 5, SHEET_UUIDS["04_debug_ui_exp"])

    # Section 1: Debug & Expansion Headers
    sb.add_box(20.32, 20.32, 152.40, 200.66, "1. DEBUG (UART0/SWD) & EXPANSION HEADERS",
               "J6 Pin 2 VDDIO is reference only (NO back-powering). SDK confirms XR872 has no HW DMIC (pinmux PDF legacy label).")
    j6 = sb.place_component("J6", 66.04, 60.96, rot=0, ref_off=(3.81, -10.16), val_off=(3.81, 12.70))
    j7 = sb.place_component("J7", 66.04, 144.78, rot=0, ref_off=(3.81, -10.16), val_off=(3.81, 12.70))

    for jref, jp in [("J6", j6), ("J7", j7)]:
        nets = next(c["pins"] for c in COMPONENTS if c["ref"] == jref)
        for pnum, net in nets.items():
            wx, wy, _ = jp[pnum]
            sb.add_wire(wx, wy, wx - 7.62, wy)
            if net == "GND":
                sb.add_wire(wx - 7.62, wy, wx - 17.78, wy)
                if pnum == "1":
                    sb.add_wire(wx - 17.78, wy, wx - 17.78, wy - 5.08)
                    sb.place_power("power:GND", "GND", wx - 17.78, wy - 5.08, rot=180)
                else:
                    sb.add_wire(wx - 17.78, wy, wx - 17.78, wy + 5.08)
                    sb.place_power("power:GND", "GND", wx - 17.78, wy + 5.08, rot=0)
            else:
                sb.add_label(net, wx - 7.62, wy, angle=180, global_lbl=True)

    # Section 2: Tactile Keys (SW2 TALK, SW3 WAKE, SW4 MUTE_SW)
    sb.add_box(162.56, 20.32, 276.86, 200.66, "2. USER INTERACTION KEYS (ACTIVE LOW)",
               "SW4 MUTE_SW is software-only in EVT (NOT hardware mic disconnect).")
    for sref, rref, sy, net in [
        ("SW2", "R24", 55.88, "TALK_N"),
        ("SW3", "R25", 109.22, "WAKE_N"),
        ("SW4", "R26", 162.56, "MIC_MUTE_N"),
    ]:
        rp = sb.place_component(rref, 195.58, sy - 10.16, rot=0, ref_off=(2.54, -2.54), val_off=(2.54, 0.5))
        sw = sb.place_component(sref, 226.06, sy, rot=0, ref_off=(-5.08, -6.35), val_off=(-5.08, 6.35))
        sb.add_wire(rp["1"][0], rp["1"][1], rp["1"][0], sy - 20.32)
        sb.add_label("VDDIO_3V3", rp["1"][0], sy - 20.32, angle=0, global_lbl=True)
        sb.add_wire(rp["2"][0], rp["2"][1], rp["2"][0], sy)
        sb.add_wire(rp["2"][0], sy, sw["1"][0], sy)
        sb.add_label(net, rp["2"][0], sy, angle=180, global_lbl=True)
        sb.add_wire(sw["2"][0], sy, sw["2"][0] + 7.62, sy)
        sb.add_wire(sw["2"][0] + 7.62, sy, sw["2"][0] + 7.62, sy + 7.62)
        sb.place_power("power:GND", "GND", sw["2"][0] + 7.62, sy + 7.62)

    # Section 3: Status LEDs
    sb.add_box(287.02, 20.32, 398.78, 134.62, "3. STATUS LEDs (ACTIVE HIGH)",
               "D1 Green = System state, D2 Red = Wi-Fi/Cloud link.")
    for rref, dref, ly, net in [
        ("R27", "D1", 55.88, "LED_STAT"),
        ("R28", "D2", 99.06, "LED_NET"),
    ]:
        rp = sb.place_component(rref, 322.58, ly, rot=90, ref_off=(-2.54, -5.08), val_off=(-2.54, 3.81))
        dp = sb.place_component(dref, 355.60, ly, rot=180, ref_off=(-3.81, -5.08), val_off=(-3.81, 5.08))
        # LED_Small at rot=180: Pin 2 (A) is LEFT (-2.54,0), Pin 1 (K) is RIGHT (+2.54,0)
        sb.add_wire(rp["1"][0], ly, rp["1"][0] - 10.16, ly)
        sb.add_label(net, rp["1"][0] - 10.16, ly, angle=180, global_lbl=True)
        sb.add_wire(rp["2"][0], ly, dp["2"][0], ly)
        sb.add_label("LED_STAT_A" if dref == "D1" else "LED_NET_A", 337.82, ly, angle=0, global_lbl=False)
        sb.add_wire(dp["1"][0], ly, dp["1"][0] + 7.62, ly)
        sb.add_wire(dp["1"][0] + 7.62, ly, dp["1"][0] + 7.62, ly + 7.62)
        sb.place_power("power:GND", "GND", dp["1"][0] + 7.62, ly + 7.62)

    # Section 4: Mounting Holes & SMT Fiducials
    sb.add_box(287.02, 144.78, 398.78, 200.66, "4. MECHANICAL & SMT FIDUCIALS",
               "4x M3 (3.2mm NPTH) corners + 3x 1.0mm optical fiducials.")
    for idx, href in enumerate(["H1", "H2", "H3", "H4"]):
        sb.place_component(href, 304.80 + idx * 22.86, 165.10, rot=0, ref_off=(-2.54, -5.08), val_off=(-5.08, 5.08))
    for idx, fref in enumerate(["FID1", "FID2", "FID3"]):
        sb.place_component(fref, 314.96 + idx * 25.40, 185.42, rot=0, ref_off=(-2.54, -5.08), val_off=(-5.08, 5.08))

    return sb


def write_kicad_pro():
    """Generate a clean KiCad 10 .kicad_pro derived from the official demo template."""
    demo_pro = json.loads(
        (KICAD_SHARE / "demos" / "royalblue54L_feather" / "RoyalBlue54L-Feather.kicad_pro").read_text(encoding="utf-8")
    )
    demo_pro["meta"]["filename"] = f"{PROJECT_NAME}.kicad_pro"
    rules = demo_pro["board"]["design_settings"]["rules"]
    rules["min_track_width"] = RULES["min_track_width_mm"]
    rules["min_clearance"] = RULES["min_clearance_mm"]
    rules["min_connection"] = 0.127
    rules["min_copper_edge_clearance"] = RULES["min_copper_edge_clearance_mm"]
    rules["min_hole_clearance"] = RULES["min_hole_clearance_mm"]
    rules["min_hole_to_hole"] = RULES["min_hole_to_hole_mm"]
    rules["min_through_hole_diameter"] = RULES["via_drill_mm"]
    rules["min_via_diameter"] = RULES["via_diameter_mm"]
    rules["min_via_annular_width"] = RULES["min_via_annular_mm"]
    rules["min_silk_clearance"] = 0.10

    # Keep strict DRC severities (never relax or silence checks!)
    sev = demo_pro["board"]["design_settings"]["rule_severities"]
    sev["unconnected_items"] = "error"
    sev["clearance"] = "error"
    sev["shorting_items"] = "error"
    sev["courtyards_overlap"] = "error"
    sev["isolated_copper"] = "error"
    sev["track_dangling"] = "error"
    sev["via_dangling"] = "error"
    sev["silk_over_copper"] = "warning"
    sev["silk_edge_clearance"] = "warning"

    demo_pro["net_settings"]["classes"] = [
        {
            "bus_width": 12,
            "clearance": RULES["min_clearance_mm"],
            "diff_pair_gap": 0.2,
            "diff_pair_via_gap": 0.25,
            "diff_pair_width": 0.2,
            "line_style": 0,
            "microvia_diameter": 0.3,
            "microvia_drill": 0.1,
            "name": "Default",
            "pcb_color": "rgba(0, 0, 0, 0.000)",
            "schematic_color": "rgba(0, 0, 0, 0.000)",
            "track_width": RULES["signal_width_mm"],
            "via_diameter": RULES["via_diameter_mm"],
            "via_drill": RULES["via_drill_mm"],
            "wire_width": 6,
        },
        {
            "bus_width": 12,
            "clearance": 0.15,
            "diff_pair_gap": 0.2,
            "diff_pair_via_gap": 0.25,
            "diff_pair_width": 0.2,
            "line_style": 0,
            "microvia_diameter": 0.3,
            "microvia_drill": 0.1,
            "name": "Power_VBAT",
            "pcb_color": "rgba(220, 60, 60, 1.000)",
            "schematic_color": "rgba(0, 0, 0, 0.000)",
            "track_width": RULES["power_vbat_width_mm"],
            "via_diameter": RULES["via_diameter_mm"],
            "via_drill": RULES["via_drill_mm"],
            "wire_width": 6,
        },
        {
            "bus_width": 12,
            "clearance": 0.15,
            "diff_pair_gap": 0.2,
            "diff_pair_via_gap": 0.25,
            "diff_pair_width": 0.2,
            "line_style": 0,
            "microvia_diameter": 0.3,
            "microvia_drill": 0.1,
            "name": "Power_VDD",
            "pcb_color": "rgba(240, 140, 40, 1.000)",
            "schematic_color": "rgba(0, 0, 0, 0.000)",
            "track_width": RULES["power_vddio_width_mm"],
            "via_diameter": RULES["via_diameter_mm"],
            "via_drill": RULES["via_drill_mm"],
            "wire_width": 6,
        },
        {
            "bus_width": 12,
            "clearance": 0.20,
            "diff_pair_gap": 0.2,
            "diff_pair_via_gap": 0.25,
            "diff_pair_width": 0.2,
            "line_style": 0,
            "microvia_diameter": 0.3,
            "microvia_drill": 0.1,
            "name": "RF_50R",
            "pcb_color": "rgba(200, 40, 200, 1.000)",
            "schematic_color": "rgba(0, 0, 0, 0.000)",
            "track_width": RULES["rf_width_mm"],
            "via_diameter": RULES["via_diameter_mm"],
            "via_drill": RULES["via_drill_mm"],
            "wire_width": 6,
        },
    ]
    demo_pro["net_settings"]["netclass_assignments"] = {
        "VBAT_IN": ["Power_VBAT"],
        "VBAT": ["Power_VBAT"],
        "VBAT_PA": ["Power_VBAT"],
        "VDDIO_3V3": ["Power_VDD"],
        "VDD_ANA_1V8": ["Power_VDD"],
        "VDD_DIG_1V1": ["Power_VDD"],
        "AVDD_2V8": ["Power_VDD"],
        "AGND": ["Power_VDD"],
        "RF_SOC": ["RF_50R"],
        "RF_PORT": ["RF_50R"],
    }
    (PROJ_DIR / f"{PROJECT_NAME}.kicad_pro").write_text(json.dumps(demo_pro, indent=2), encoding="utf-8")


def main():
    write_kicad_pro()
    root_sb = build_root_sheet()
    (PROJ_DIR / root_sb.filename).write_text(root_sb.render(is_root=True), encoding="utf-8")

    builders = [build_sheet_01(), build_sheet_02(), build_sheet_03(), build_sheet_04()]
    for sb in builders:
        (PROJ_DIR / sb.filename).write_text(sb.render(is_root=False), encoding="utf-8")

    # Verify every component in design_spec was placed on its assigned sheet
    expected_refs = {c["ref"] for c in COMPONENTS}
    placed_refs = set(SYM_UUIDS.keys())
    missing = expected_refs - placed_refs
    extra = placed_refs - expected_refs
    assert not missing and not extra, f"Schematic placement mismatch! missing={missing} extra={extra}"
    print(f"Generated {PROJECT_NAME}.kicad_pro + root + 4 hierarchical sheets ({len(placed_refs)} components placed).")


if __name__ == "__main__":
    main()
