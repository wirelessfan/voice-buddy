"""Generate frozen design tables, BOM/CPL data, and custom KiCad 10 symbol & footprint libraries.

Produces:
- work/design_tables/{pin_assignments.csv, physical_connections.csv, power_tree.csv,
                      checklist_compliance.csv, spec_summary.json}
- work/bom/{lcsc_snapshot_2026-12-27.json, bom_jlcpcb.csv, bom_prod_delta.csv}
- design/voice-buddy-xr872-v2/libs/glm_xr872.kicad_sym
- design/voice-buddy-xr872-v2/libs/glm_xr872.pretty/XR872AT_QFN-52-1EP_6x6mm_P0.4mm_EP4.5x4.5mm.kicad_mod
- design/voice-buddy-xr872-v2/{sym-lib-table, fp-lib-table}
"""

from __future__ import annotations

import csv
import json
import pathlib
import re
import uuid
from datetime import datetime

from design_spec import (
    BOM_SNAPSHOT_DATE,
    BOARD_H,
    BOARD_W,
    CHECKLIST_COMPLIANCE,
    COMPONENTS,
    DESIGN_DATE,
    DESIGN_REV,
    FIDUCIALS,
    LCSC_CATALOG,
    MOUNT_HOLES,
    POWER_TREE,
    PROJECT_NAME,
    PROJECT_TITLE,
    RULES,
    STACKUP,
    XR872AT_PINS,
    validate_spec,
)

ROOT = pathlib.Path(__file__).resolve().parents[2]
PROJ_DIR = ROOT / "design" / PROJECT_NAME
KICAD_SHARE = pathlib.Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\share\kicad")


def det_uuid(key: str) -> str:
    return str(uuid.uuid5(uuid.NAMESPACE_DNS, f"voice-buddy.glm_design.{key}"))


def write_design_tables():
    dt_dir = ROOT / "work" / "design_tables"
    dt_dir.mkdir(parents=True, exist_ok=True)

    # 1. XR872AT pin assignment table
    with (dt_dir / "pin_assignments.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["physical_pin", "official_pin_name", "assigned_net", "pin_type", "mux_and_notes"])
        for pin_num, sym_name, net, ptype, note in XR872AT_PINS:
            w.writerow([pin_num, sym_name, net or "NC", ptype, note])

    # 2. Full physical pin connection contract (all components)
    with (dt_dir / "physical_connections.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["ref", "value", "lcsc", "sheet", "pin", "net", "dnp", "variant", "mount", "role"])
        for c in COMPONENTS:
            if not c["pins"]:
                w.writerow([c["ref"], c["value"], c["lcsc"], c["sheet"], "", "", c["dnp"], c["variant"], c["mount"], c["role"]])
            else:
                for p, net in c["pins"].items():
                    w.writerow([c["ref"], c["value"], c["lcsc"], c["sheet"], p, net or "NC", c["dnp"], c["variant"], c["mount"], c["role"]])

    # 3. Power tree
    with (dt_dir / "power_tree.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=["rail", "source", "nominal_v", "max_ma", "trace_mm", "return_plane", "notes"])
        w.writeheader()
        w.writerows(POWER_TREE)

    # 4. Xradio official checklist compliance
    with (dt_dir / "checklist_compliance.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["id", "official_source", "requirement", "v2_implementation", "status"])
        w.writerows(CHECKLIST_COMPLIANCE)

    summary = validate_spec()
    summary.update({
        "project": PROJECT_NAME,
        "title": PROJECT_TITLE,
        "rev": DESIGN_REV,
        "date": DESIGN_DATE,
        "board_mm": [BOARD_W, BOARD_H],
        "stackup": STACKUP["name"],
        "mount_holes": MOUNT_HOLES,
        "fiducials": FIDUCIALS,
    })
    (dt_dir / "spec_summary.json").write_text(json.dumps(summary, indent=2, ensure_ascii=False), encoding="utf-8")
    return summary


def write_bom_tables():
    bom_dir = ROOT / "work" / "bom"
    bom_dir.mkdir(parents=True, exist_ok=True)

    # Save raw LCSC snapshot used for this design
    snap = {
        "snapshot_date": BOM_SNAPSHOT_DATE,
        "price_currency_note": "International LCSC USD 1+ reference only; NOT domestic RMB tax-inclusive quote or binding stock lock.",
        "items": {
            code: {
                "mpn": v[0],
                "package": v[1],
                "stock_snapshot": v[2],
                "intl_usd_1plus": v[3],
                "notes": v[4],
            }
            for code, v in LCSC_CATALOG.items()
        },
    }
    (bom_dir / f"lcsc_snapshot_{BOM_SNAPSHOT_DATE}.json").write_text(json.dumps(snap, indent=2, ensure_ascii=False), encoding="utf-8")

    # Grouped JLCPCB BOM (Comment, Designator, Footprint, LCSC Part #, plus full traceability)
    groups: dict[tuple, list[dict]] = {}
    for c in COMPONENTS:
        if c["mount"] == "MECH" or c["ref"].startswith("TP"):
            continue
        key = (c["value"], c["fp"].split(":")[-1], c["lcsc"], c["dnp"], c["variant"], c["mount"])
        groups.setdefault(key, []).append(c)

    with (bom_dir / "bom_jlcpcb.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow([
            "Comment", "Designator", "Footprint", "LCSC Part #", "MPN",
            "Qty", "Populate", "Variant", "Mount", "Stock_Snapshot",
            "Intl_USD_1plus", "Snapshot_Date", "Notes",
        ])
        for (val, fp_short, lcsc, dnp, variant, mount), items in sorted(groups.items(), key=lambda kv: kv[1][0]["ref"]):
            refs = ",".join(i["ref"] for i in items)
            mpn, _, stk, usd, note = LCSC_CATALOG.get(lcsc, ("", "", 0, 0.0, ""))
            w.writerow([
                val, refs, fp_short, lcsc, mpn, len(items),
                "DNP" if dnp else "FIT", variant, mount, stk, usd,
                BOM_SNAPSHOT_DATE, note,
            ])

    # DBG vs PROD trim delta (per 07_xr_buddy_two_versions.md)
    with (bom_dir / "bom_prod_delta.csv").open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["Ref", "Value", "LCSC", "EVT_DBG_State", "PROD_Action", "Reason"])
        for c in COMPONENTS:
            if c["mount"] == "MECH" or c["ref"].startswith("TP"):
                continue
            if c["variant"] == "DBG":
                w.writerow([
                    c["ref"], c["value"], c["lcsc"],
                    "DNP_PAD" if c["dnp"] else "FIT",
                    "REMOVE_IN_PROD",
                    c["role"],
                ])
            elif c["ref"] == "J1":
                w.writerow([c["ref"], c["value"], c["lcsc"], "FIT", "REPLACE_WITH_BATTERY_CHARGER", "Add LiPo charger + protection + NTC in PROD"])
            elif c["ref"] in ("J4", "J5"):
                w.writerow([c["ref"], c["value"], c["lcsc"], "FIT", "DIRECT_SOLDER_OR_ZH1.5", "Use low-profile acoustic harness in toy enclosure"])


def extract_kicad_symbol_block(lib_name: str, sym_name: str) -> str:
    txt = (KICAD_SHARE / "symbols" / f"{lib_name}.kicad_sym").read_text(encoding="utf-8")
    marker = f'\t(symbol "{sym_name}"'
    idx = txt.find(marker)
    if idx < 0:
        raise ValueError(f"Symbol {lib_name}:{sym_name} not found")
    depth = 0
    for i in range(idx, len(txt)):
        if txt[i] == "(":
            depth += 1
        elif txt[i] == ")":
            depth -= 1
            if depth == 0:
                return txt[idx : i + 1]
    raise ValueError(f"Unclosed symbol {lib_name}:{sym_name}")


def build_xr872at_symbol() -> str:
    """Build a clean, readable, functionally grouped 53-pin XR872AT schematic symbol.

    Box spans X = [-25.4, +25.4] (width 50.8 mm), Y = [-43.18, +43.18] (height 86.36 mm).
    Left side (27 pins top-to-bottom):
      - Power & Reset (VBAT, VDD_EXT, VDD_IO, VDD_ANA, VDD_PSM, VDD_DIG, CHIP_PWD, EPAD)
      - RF & 40MHz XTAL (ANT, HXTAL1, HXTAL2)
      - QSPI Flash & Boot (PB04..PB06)
      - UART0 / SWD (PB00, PB01)
    Right side (26 pins top-to-bottom):
      - Audio Codec / AEC / MIC (AVDD, MICP, MICN, AGND, LINEP, LINEN, VRA1, VRA2, LOUTP)
      - System Control & UI (PA23/TEST_PD, PA15/AMP_EN, PA00/TALK, PA01/LED_STAT, PA02/LED_NET,
                             PA04/WAKE, PA05/MUTE, PA19/SCL, PA20/SDA, PA21, PA22)
      - Spare NC GPIOs (explicitly exposed for no_connect markers)
    """
    left_pins = [
        (51, "VBAT",           "power_in"),
        (49, "VDD_EXT",        "power_out"),
        (36, "VDD_IO",         "power_in"),
        (50, "VDD_ANA",        "power_out"),
        (37, "VDD_PSM",        "power_in"),
        (48, "VDD_DIG",        "power_out"),
        (47, "CHIP_PWD",       "input"),
        (52, "ANT",            "passive"),
        (2,  "HXTAL1",         "passive"),
        (1,  "HXTAL2",         "passive"),
        (9,  "PB04/IO0",       "bidirectional"),
        (12, "PB05/IO1",       "bidirectional"),
        (13, "PB02/IO2/BOOT2", "bidirectional"),
        (11, "PB03/IO3/BOOT3", "bidirectional"),
        (14, "PB06/CS0",       "bidirectional"),
        (10, "PB07/CLK",       "bidirectional"),
        (3,  "PB00/TX0/SWDIO", "bidirectional"),
        (4,  "PB01/RX0/SWCLK", "bidirectional"),
        (53, "EPAD",           "power_in"),
    ]
    right_pins = [
        (26, "AVDD",           "power_out"),
        (25, "MICP",           "input"),
        (24, "MICN",           "input"),
        (23, "AGND",           "power_in"),
        (22, "LINEP",          "input"),
        (21, "LINEN",          "input"),
        (20, "VRA1",           "passive"),
        (19, "VRA2",           "passive"),
        (18, "LOUTP",          "output"),
        (27, "PA23/TEST_PD",   "input"),
        (43, "PA15/AMP_EN",    "output"),
        (5,  "PA00/TALK_N",    "bidirectional"),
        (6,  "PA01/LED_STAT",  "bidirectional"),
        (7,  "PA02/LED_NET",   "bidirectional"),
        (35, "PA04/WAKE_N",    "bidirectional"),
        (34, "PA05/MUTE_N",    "bidirectional"),
        (31, "PA19/SCL",       "bidirectional"),
        (30, "PA20/SDA",       "bidirectional"),
        (29, "PA21/EXP",       "bidirectional"),
        (28, "PA22/EXP",       "bidirectional"),
        (8,  "PA18/PA03",      "bidirectional"),
        (15, "PB16",           "bidirectional"),
        (16, "PB17",           "bidirectional"),
        (17, "PB18",           "bidirectional"),
        (32, "PA07",           "bidirectional"),
        (33, "PA06",           "bidirectional"),
        (38, "PA11",           "bidirectional"),
        (39, "PA10",           "bidirectional"),
        (40, "PA09",           "bidirectional"),
        (41, "PA08",           "bidirectional"),
        (42, "PA16",           "bidirectional"),
        (44, "PA14",           "bidirectional"),
        (45, "LXTAL2/PA13",    "bidirectional"),
        (46, "LXTAL1/PA12",    "bidirectional"),
    ]
    assert len(left_pins) + len(right_pins) == 53

    # Box Y from +35.56 down to -50.80 (extra 2.54mm bottom margin below pin 45/46)
    box_top = 35.56
    box_bot = -50.80
    box_half_w = 20.32
    pin_len = 5.08
    pin_x_left = -(box_half_w + pin_len)   # -25.40
    pin_x_right = (box_half_w + pin_len)   # +25.40

    lines = [
        '\t(symbol "XR872AT"',
        '\t\t(pin_names (offset 1.016))',
        '\t\t(exclude_from_sim no)',
        '\t\t(in_bom yes)',
        '\t\t(on_board yes)',
        '\t\t(property "Reference" "U" (at -20.32 38.1 0) (effects (font (size 1.27 1.27)) (justify left)))',
        '\t\t(property "Value" "XR872AT" (at 20.32 38.1 0) (effects (font (size 1.27 1.27)) (justify right)))',
        '\t\t(property "Footprint" "glm_xr872:XR872AT_QFN-52-1EP_6x6mm_P0.4mm_EP4.5x4.5mm" (at 0 -50.8 0) (effects (font (size 1.27 1.27)) (hide yes)))',
        '\t\t(property "Datasheet" "XR872_Datasheet.pdf" (at 0 -53.34 0) (effects (font (size 1.27 1.27)) (hide yes)))',
        '\t\t(property "Description" "Xradio XR872AT WiFi+Audio SoC, QFN52+EPAD" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))',
        f'\t\t(symbol "XR872AT_0_1"',
        f'\t\t\t(rectangle (start {-box_half_w} {box_top}) (end {box_half_w} {box_bot}) (stroke (width 0.254) (type default)) (fill (type background)))',
        '\t\t)',
        f'\t\t(symbol "XR872AT_1_1"',
    ]

    for i, (pnum, pname, ptype) in enumerate(left_pins):
        y = round(box_top - 2.54 * (i + 1), 2)
        lines.append(
            f'\t\t\t(pin {ptype} line (at {pin_x_left} {y} 0) (length {pin_len}) '
            f'(name "{pname}" (effects (font (size 1.143 1.143)))) '
            f'(number "{pnum}" (effects (font (size 1.143 1.143)))))'
        )
    for i, (pnum, pname, ptype) in enumerate(right_pins):
        y = round(box_top - 2.54 * (i + 1), 2)
        lines.append(
            f'\t\t\t(pin {ptype} line (at {pin_x_right} {y} 180) (length {pin_len}) '
            f'(name "{pname}" (effects (font (size 1.143 1.143)))) '
            f'(number "{pnum}" (effects (font (size 1.143 1.143)))))'
        )

    lines.append('\t\t)')
    lines.append('\t)')
    return "\n".join(lines)


def build_w25q64_symbol() -> str:
    """Clone official Memory_Flash:W25Q32JVSS (identical SOIC-8 208mil pinout) as W25Q64JVSSIQ."""
    blk = extract_kicad_symbol_block("Memory_Flash", "W25Q32JVSS")
    blk = blk.replace('"W25Q32JVSS"', '"W25Q64JVSSIQ"')
    blk = blk.replace('"W25Q32JVSS_0_1"', '"W25Q64JVSSIQ_0_1"')
    blk = blk.replace('"W25Q32JVSS_1_1"', '"W25Q64JVSSIQ_1_1"')
    blk = re.sub(
        r'\(property "Datasheet" "[^"]*"',
        '(property "Datasheet" "https://www.winbond.com/resource-files/W25Q64JV%20RevK%2005162022%20Plus.pdf"',
        blk,
        count=1,
    )
    blk = re.sub(
        r'\(property "Description" "[^"]*"',
        '(property "Description" "64Mbit / 8MiB Serial Flash Memory, Standard/Dual/Quad SPI, 2.7-3.6V, SOIC-8 (208 mil)"',
        blk,
        count=1,
    )
    return blk


def write_custom_libraries():
    libs_dir = PROJ_DIR / "libs"
    pretty_dir = libs_dir / "glm_xr872.pretty"
    pretty_dir.mkdir(parents=True, exist_ok=True)

    # 1. Custom symbol library glm_xr872.kicad_sym
    sym_content = "\n".join([
        "(kicad_symbol_lib",
        "\t(version 20241209)",
        '\t(generator "glm_design")',
        '\t(generator_version "10.0")',
        build_xr872at_symbol(),
        build_w25q64_symbol(),
        ")",
        "",
    ])
    (libs_dir / "glm_xr872.kicad_sym").write_text(sym_content, encoding="utf-8")

    # 2. Custom datasheet-exact XR872AT QFN-52-1EP 6x6mm P0.4mm EP4.5x4.5mm footprint
    # Derived from KiCad 10 VQFN-52-1EP_6x6mm_P0.4mm_EP4.7x4.7mm with:
    # - EPAD resized to 4.50 x 4.50 mm (Xradio Datasheet Table 4-2 nom 4.50 mm, clearance 0.325 mm >= 0.25 mm)
    # - 4x4 segmented paste mask array (16 pads of 0.76 x 0.76 mm at +-0.57, +-1.65 mm):
    #   45.6% area coverage (40-60% Checklist rule), 0.22 mm inward from EPAD edge (>= 0.20 mm Checklist rule)
    # - Keeps KiCad 10 official 3D STEP model for realistic 3D rendering
    src_fp = (KICAD_SHARE / "footprints" / "Package_DFN_QFN.pretty" / "VQFN-52-1EP_6x6mm_P0.4mm_EP4.7x4.7mm.kicad_mod").read_text(encoding="utf-8")
    fp = src_fp.replace('"VQFN-52-1EP_6x6mm_P0.4mm_EP4.7x4.7mm"', '"XR872AT_QFN-52-1EP_6x6mm_P0.4mm_EP4.5x4.5mm"')
    fp = re.sub(r'\(descr "[^"]*"\)', '(descr "Xradio XR872AT QFN-52-1EP 6x6mm P0.4mm EP4.5x4.5mm with 4x4 segmented paste (45.6% area, 0.22mm inset)")', fp)

    # Replace the 16 unnamed paste pads + EPAD 53 block cleanly
    # First remove existing unnamed paste pads
    fp = re.sub(r'\n\t\(pad "" smd roundrect\n(?:\t\t[^\n]+\n)+\t\)', "", fp)
    # Replace pad 53 size 4.7 4.7 -> 4.5 4.5
    fp = fp.replace("(size 4.7 4.7)", "(size 4.5 4.5)")
    # Insert 4x4 segmented paste pads right before pad 53
    paste_coords = [-1.65, -0.57, 0.57, 1.65]
    paste_blocks = []
    for px in paste_coords:
        for py in paste_coords:
            paste_blocks.append(
                f'\t(pad "" smd roundrect\n'
                f'\t\t(at {px} {py})\n'
                f'\t\t(size 0.76 0.76)\n'
                f'\t\t(layers "F.Paste")\n'
                f'\t\t(roundrect_rratio 0.15)\n'
                f'\t\t(uuid "{det_uuid(f"xr872_paste_{px}_{py}")}")\n'
                f'\t)'
            )
    paste_text = "\n".join(paste_blocks) + "\n"
    anchor = '\t(pad "53" smd rect'
    assert anchor in fp, "Pad 53 anchor not found in QFN-52 footprint"
    fp = fp.replace(anchor, paste_text + anchor, 1)

    out_fp = pretty_dir / "XR872AT_QFN-52-1EP_6x6mm_P0.4mm_EP4.5x4.5mm.kicad_mod"
    out_fp.write_text(fp, encoding="utf-8")

    # 3. Project-local sym-lib-table and fp-lib-table
    (PROJ_DIR / "sym-lib-table").write_text(
        '(sym_lib_table\n'
        '  (version 7)\n'
        '  (lib (name "glm_xr872")(type "KiCad")(uri "${KIPRJMOD}/libs/glm_xr872.kicad_sym")(options "")(descr "Custom XR872AT EVT V2 symbols"))\n'
        ')\n',
        encoding="utf-8",
    )
    (PROJ_DIR / "fp-lib-table").write_text(
        '(fp_lib_table\n'
        '  (version 7)\n'
        '  (lib (name "glm_xr872")(type "KiCad")(uri "${KIPRJMOD}/libs/glm_xr872.pretty")(options "")(descr "Custom XR872AT EVT V2 footprints"))\n'
        ')\n',
        encoding="utf-8",
    )


def main():
    summary = write_design_tables()
    write_bom_tables()
    write_custom_libraries()
    print(json.dumps(summary, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
