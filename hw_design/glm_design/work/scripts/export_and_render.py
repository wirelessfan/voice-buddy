#!/usr/bin/env python3
"""Export JLCPCB manufacturing pack, review plots, 3D renders, and self-contained KiCad ZIP.

Run with System Python 3.13 (has matplotlib, Pillow, pymupdf) — calls KiCad 10.0.9 CLI
and KiCad 10 bundled Python 3.11 (for exact pcbnew CPL/zone extraction) automatically.
"""
from __future__ import annotations

import csv
import json
import math
import os
import re
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJ_DIR = ROOT / "design" / "voice-buddy-xr872-v2"
PROJECT = "voice-buddy-xr872-v2"
SCH_PATH = PROJ_DIR / f"{PROJECT}.kicad_sch"
PCB_PATH = PROJ_DIR / f"{PROJECT}.kicad_pcb"

OUT_DIR = ROOT / "output"
FAB_DIR = OUT_DIR / "fab_review"
REV_DIR = OUT_DIR / "review"
WORK_BOM = ROOT / "work" / "bom"
WORK_CHECKS = ROOT / "work" / "checks"

KICAD_CLI = Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\bin\kicad-cli.exe")
KICAD_PY = Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\bin\python.exe")
KICAD_SYM_DIR = Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\share\kicad\symbols")
KICAD_FP_DIR = Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\share\kicad\footprints")


def run(cmd: list[str], cwd: Path | None = None) -> str:
    print("RUN:", " ".join(str(c) for c in cmd), flush=True)
    res = subprocess.run([str(c) for c in cmd], cwd=str(cwd) if cwd else None,
                         capture_output=True, text=True, encoding="utf-8", errors="replace")
    if res.returncode != 0:
        print("STDOUT:", res.stdout)
        print("STDERR:", res.stderr)
        raise RuntimeError(f"Command failed ({res.returncode}): {cmd}")
    return res.stdout


def export_gerbers_and_drill():
    FAB_DIR.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="vb_gerber_") as td:
        tdir = Path(td)
        run([
            KICAD_CLI, "pcb", "export", "gerbers",
            "--output", str(tdir) + os.sep,
            "--layers", "F.Cu,In1.Cu,In2.Cu,B.Cu,F.Paste,B.Paste,F.SilkS,B.SilkS,F.Mask,B.Mask,Edge.Cuts",
            "--use-drill-file-origin",
            "--subtract-soldermask",
            "--no-protel-ext",
            str(PCB_PATH),
        ])
        run([
            KICAD_CLI, "pcb", "export", "drill",
            "--output", str(tdir) + os.sep,
            "--format", "excellon",
            "--drill-origin", "plot",
            "--excellon-units", "mm",
            "--generate-map",
            "--map-format", "gerberx2",
            str(PCB_PATH),
        ])
        files = sorted(p for p in tdir.iterdir() if p.is_file())
        assert files, "No Gerber/Drill files produced!"
        for f in files:
            assert f.stat().st_size > 20, f"Empty Gerber/Drill file: {f.name}"
        zpath = FAB_DIR / "gerbers.zip"
        with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as zf:
            for f in files:
                zf.write(f, f.name)
        print(f"Wrote {zpath} ({len(files)} files, {zpath.stat().st_size} bytes)")


def export_cpl_and_fab_pack():
    """Extract exact CPL coordinates directly from the final KiCad 10 PCB via pcbnew."""
    helper = r'''
import csv, json, sys
from pathlib import Path
import pcbnew

pcb_path = Path(sys.argv[1])
cpl_out = Path(sys.argv[2])
bom_in = Path(sys.argv[3])
dump_json = Path(sys.argv[4])

board = pcbnew.LoadBoard(str(pcb_path))

# Determine DNP designators from BOM
dnp_refs = set()
variant_map = {}
with open(bom_in, encoding="utf-8") as f:
    for row in csv.DictReader(f):
        refs = [r.strip() for r in row["Designator"].split(",") if r.strip()]
        for r in refs:
            variant_map[r] = row.get("Variant", "CORE")
            if row.get("Populate", "").upper() == "DNP":
                dnp_refs.add(r)

rows = []
geom = {"board_w_mm": 75.0, "board_h_mm": 55.0, "footprints": [], "tracks": [], "vias": [], "zones": []}
for fp in sorted(board.GetFootprints(), key=lambda x: x.GetReference()):
    ref = fp.GetReference()
    val = fp.GetValue()
    fpid = str(fp.GetFPID().GetLibItemName())
    pos = fp.GetPosition()
    x = round(pcbnew.ToMM(pos.x), 4)
    y = round(pcbnew.ToMM(pos.y), 4)
    rot = round(fp.GetOrientationDegrees() % 360.0, 2)
    layer = "Top" if fp.GetLayer() == pcbnew.F_Cu else "Bottom"
    geom["footprints"].append({
        "ref": ref, "val": val, "fp": fpid, "x": x, "y": y, "rot": rot, "layer": layer,
        "dnp": ref in dnp_refs, "variant": variant_map.get(ref, "MECH" if ref.startswith(("H", "FID")) else "TP"),
        "pads": [
            {
                "num": p.GetNumber(), "net": p.GetNetname(),
                "x": round(pcbnew.ToMM(p.GetPosition().x), 4),
                "y": round(pcbnew.ToMM(p.GetPosition().y), 4),
                "w": round(pcbnew.ToMM(p.GetSize().x), 4),
                "h": round(pcbnew.ToMM(p.GetSize().y), 4),
                "th": p.GetAttribute() in (pcbnew.PAD_ATTRIB_PTH, pcbnew.PAD_ATTRIB_NPTH),
            }
            for p in fp.Pads()
        ],
    })
    if ref.startswith(("H", "FID", "TP")):
        continue
    if ref in dnp_refs:
        continue
    # JLCPCB CPL convention: Mid X/Y in mm (JLC expects standard KiCad bottom-left or top-left; we export standard KiCad origin with Y-up note in fab README AND exact KiCad Y)
    rows.append({
        "Designator": ref,
        "Mid X": f"{x:.4f}mm",
        "Mid Y": f"{y:.4f}mm",
        "Layer": layer,
        "Rotation": f"{rot:.2f}",
        "Comment": val,
        "Footprint": fpid,
    })

with open(cpl_out, "w", newline="", encoding="utf-8") as f:
    w = csv.DictWriter(f, fieldnames=["Designator", "Mid X", "Mid Y", "Layer", "Rotation", "Comment", "Footprint"])
    w.writeheader()
    w.writerows(rows)

for t in board.GetTracks():
    if t.GetClass() == "PCB_VIA":
        p = t.GetPosition()
        geom["vias"].append({
            "x": round(pcbnew.ToMM(p.x), 3), "y": round(pcbnew.ToMM(p.y), 3),
            "net": t.GetNetname(),
            "drill": round(pcbnew.ToMM(t.GetDrillValue()), 3),
        })
    else:
        s, e = t.GetStart(), t.GetEnd()
        geom["tracks"].append({
            "x1": round(pcbnew.ToMM(s.x), 3), "y1": round(pcbnew.ToMM(s.y), 3),
            "x2": round(pcbnew.ToMM(e.x), 3), "y2": round(pcbnew.ToMM(e.y), 3),
            "w": round(pcbnew.ToMM(t.GetWidth()), 3),
            "layer": t.GetLayerName(), "net": t.GetNetname(),
        })

for z in board.Zones():
    ol = z.Outline()
    pts = []
    if ol.OutlineCount() > 0:
        poly = ol.Outline(0)
        for i in range(poly.PointCount()):
            pt = poly.CPoint(i)
            pts.append([round(pcbnew.ToMM(pt.x), 3), round(pcbnew.ToMM(pt.y), 3)])
    lset = z.GetLayerSet()
    layers = [name for lid, name in [
        (pcbnew.F_Cu, "F.Cu"), (pcbnew.In1_Cu, "In1.Cu"),
        (pcbnew.In2_Cu, "In2.Cu"), (pcbnew.B_Cu, "B.Cu")
    ] if lset.Contains(lid)]
    geom["zones"].append({
        "net": z.GetNetname(), "layers": layers,
        "is_rule_area": bool(z.GetIsRuleArea()),
        "priority": int(z.GetAssignedPriority()),
        "outline": pts,
    })

dump_json.write_text(json.dumps(geom), encoding="utf-8")
print(f"CPL rows: {len(rows)}, footprints: {len(geom['footprints'])}, tracks: {len(geom['tracks'])}, vias: {len(geom['vias'])}, zones: {len(geom['zones'])}")
'''
    FAB_DIR.mkdir(parents=True, exist_ok=True)
    WORK_BOM.mkdir(parents=True, exist_ok=True)
    WORK_CHECKS.mkdir(parents=True, exist_ok=True)
    dump_json = WORK_CHECKS / "pcb_geom_dump.json"
    with tempfile.NamedTemporaryFile("w", suffix=".py", delete=False, encoding="utf-8") as tf:
        tf.write(helper)
        tf_path = Path(tf.name)
    try:
        run([KICAD_PY, str(tf_path), str(PCB_PATH), str(WORK_BOM / "cpl_jlcpcb.csv"),
             str(WORK_BOM / "bom_jlcpcb.csv"), str(dump_json)])
    finally:
        tf_path.unlink(missing_ok=True)

    # Copy BOM/CPL into fab_review
    shutil.copy2(WORK_BOM / "bom_jlcpcb.csv", FAB_DIR / "bom_jlcpcb.csv")
    shutil.copy2(WORK_BOM / "cpl_jlcpcb.csv", FAB_DIR / "cpl_jlcpcb.csv")
    shutil.copy2(WORK_BOM / "bom_prod_delta.csv", FAB_DIR / "bom_prod_delta.csv")

    # Write NOT_RELEASED.txt gate file
    (FAB_DIR / "NOT_RELEASED.txt").write_text(
        "========================================================================\n"
        "VOICE BUDDY XR872AT EVT V2 - MANUFACTURING REVIEW PACK (NOT RELEASED)\n"
        "========================================================================\n\n"
        "Status: REVIEW_ONLY / NOT_RELEASED_FOR_FABRICATION\n\n"
        "This Gerber/Drill/BOM/CPL package is for engineering design review and\n"
        "JLCPCB pre-fab EQ confirmation ONLY. Do NOT submit for mass production\n"
        "until ALL of the following gates are signed off:\n"
        "  1. JLCPCB EQ confirmation of 4-layer JLC04161H-3313 stackup & 50-ohm\n"
        "     CPWG impedance control on F.Cu (0.20 mm trace / 0.15 mm gap over\n"
        "     0.0994 mm 3313 prepreg, er=4.05, L2 solid GND, L3 RF void).\n"
        "  2. User-consigned bare XR872AT QFN52 lot/MSL/bake/attrition check\n"
        "     and official W25Q64JVSSIQ / 40MHz crystal AVL confirmation.\n"
        "  3. EVT first-article bring-up (power domains, 40MHz XTAL startup,\n"
        "     Flash/UART0 boot, PA23=LOW safety, thermal rise, audio/AEC/RF).\n",
        encoding="utf-8",
    )
    return dump_json


def export_schematic_pdf_and_pngs():
    import fitz  # PyMuPDF
    REV_DIR.mkdir(parents=True, exist_ok=True)
    pdf_path = REV_DIR / "schematic.pdf"
    run([KICAD_CLI, "sch", "export", "pdf", "--output", str(pdf_path), str(SCH_PATH)])
    doc = fitz.open(str(pdf_path))
    print(f"Schematic PDF pages: {len(doc)}")
    for idx, page in enumerate(doc, start=1):
        pix = page.get_pixmap(dpi=180)
        out_png = REV_DIR / f"sch_page_{idx}.png"
        pix.save(str(out_png))
        print(f"  Rendered {out_png.name} ({pix.width}x{pix.height})")
    doc.close()


def export_pcb_3d_renders():
    REV_DIR.mkdir(parents=True, exist_ok=True)
    for side in ("top", "bottom"):
        out_png = REV_DIR / f"pcb_{side}_3d.png"
        run([
            KICAD_CLI, "pcb", "render",
            "--output", str(out_png),
            "--side", side,
            "--width", "1600",
            "--height", "1200",
            "--quality", "high",
            "--background", "opaque",
            "--zoom", "1.05",
            str(PCB_PATH),
        ])
        print(f"  Rendered {out_png.name} ({out_png.stat().st_size} bytes)")


def render_4layer_copper_and_floorplan(dump_json: Path):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.patches import Rectangle, Circle, Polygon

    geom = json.loads(dump_json.read_text(encoding="utf-8"))
    W, H = geom["board_w_mm"], geom["board_h_mm"]

    # --- 1. 4-Layer Copper Composite (2x2: L1 F.Cu, L2 In1.Cu, L3 In2.Cu, L4 B.Cu) ---
    fig, axes = plt.subplots(2, 2, figsize=(16, 11.8), dpi=180)
    fig.patch.set_facecolor("#11161d")
    panels = [
        ("F.Cu",   "L1 (F.Cu): Critical Top Routes, RF 50Ω, XTAL, MIC/AEC/SPK + AGND Shield", "#e05252", "#2d6a4f"),
        ("In1.Cu", "L2 (In1.Cu): 100% Solid Unbroken GND Plane + Single-Point AGND Island (0 Tracks)", "#52b788", "#74c69d"),
        ("In2.Cu", "L3 (In2.Cu): VBAT Power Plane + GND Fill + RF Antenna Keepout Void (0 Tracks)", "#f4a261", "#457b9d"),
        ("B.Cu",   "L4 (B.Cu): Secondary Signal Routing + GND Copper Pour", "#4ea8de", "#2b5f8a"),
    ]
    for ax, (lname, title, trk_col, zone_col) in zip(axes.flat, panels):
        ax.set_facecolor("#18202a")
        ax.set_xlim(-2, W + 2)
        ax.set_ylim(H + 2, -2)
        ax.set_aspect("equal")
        ax.set_title(title, color="#f0f4f8", fontsize=10.5, fontweight="bold", pad=8)
        ax.tick_params(colors="#9fb0c0", labelsize=8)
        ax.set_xlabel("X (mm)", color="#9fb0c0", fontsize=8)
        ax.set_ylabel("Y (mm)", color="#9fb0c0", fontsize=8)
        # Board outline
        ax.add_patch(Rectangle((0, 0), W, H, fill=True, facecolor="#141b23", edgecolor="#f0d95c", linewidth=1.6, zorder=1))
        # Zones
        for z in geom["zones"]:
            if not z["outline"]:
                continue
            if z["is_rule_area"] and lname in z["layers"]:
                ax.add_patch(Polygon(z["outline"], closed=True, facecolor="#ff006e", alpha=0.22,
                                     edgecolor="#ff4d94", linestyle="--", linewidth=1.3, hatch="///", zorder=2))
                cx = sum(p[0] for p in z["outline"]) / len(z["outline"])
                cy = sum(p[1] for p in z["outline"]) / len(z["outline"])
                ax.text(cx, cy, "RF L3\nVOID", color="#ff8fab", fontsize=7.5, ha="center", va="center", fontweight="bold", zorder=6)
            elif (not z["is_rule_area"]) and lname in z["layers"]:
                alpha = 0.42 if lname in ("In1.Cu", "In2.Cu") else 0.25
                ec = "#95d5b2" if z["net"] == "AGND" else ("#f9c74f" if z["net"] == "VBAT" else zone_col)
                fc = "#40916c" if z["net"] == "AGND" else ("#e76f51" if z["net"] == "VBAT" else zone_col)
                ax.add_patch(Polygon(z["outline"], closed=True, facecolor=fc, alpha=alpha,
                                     edgecolor=ec, linewidth=1.0, zorder=2))
                if lname in ("In1.Cu", "In2.Cu"):
                    cx = sum(p[0] for p in z["outline"]) / len(z["outline"])
                    cy = sum(p[1] for p in z["outline"]) / len(z["outline"])
                    ax.text(cx, cy, z["net"], color="#ffffff", fontsize=9, ha="center", va="center",
                            fontweight="bold", alpha=0.85, zorder=6)
        # Pads (F.Cu or THT)
        for fp in geom["footprints"]:
            for p in fp["pads"]:
                if lname == "F.Cu" or p["th"]:
                    pw, ph = max(p["w"], 0.18), max(p["h"], 0.18)
                    ax.add_patch(Rectangle((p["x"] - pw/2, p["y"] - ph/2), pw, ph,
                                           facecolor="#d4af37" if p["th"] else "#c8d6e5",
                                           edgecolor="none", alpha=0.85, zorder=3))
        # Tracks on this layer
        for t in geom["tracks"]:
            if t["layer"] != lname:
                continue
            col = trk_col
            if "RF" in t["net"]:
                col = "#ffea00"
            elif t["net"] in ("XTAL1", "XTAL2"):
                col = "#00f5d4"
            elif t["net"] in ("MIC_P", "MIC_N", "LINE_PHYS21", "LINE_PHYS22") or "AEC_" in t["net"]:
                col = "#ff99c8"
            elif t["net"] in ("SPK_P", "SPK_N"):
                col = "#ff9f1c"
            elif t["net"] in ("VBAT", "VBAT_IN", "VDDIO_3V3", "VDD_ANA_1V8", "VDD_DIG_1V1", "AVDD_2V8"):
                col = "#ff595e"
            lw = max(0.6, t["w"] * 4.0)
            ax.plot([t["x1"], t["x2"]], [t["y1"], t["y2"]], color=col, linewidth=lw,
                    solid_capstyle="round", alpha=0.92, zorder=4)
        # Vias
        for v in geom["vias"]:
            is_ep = (34.9 <= v["x"] <= 39.3 and 24.4 <= v["y"] <= 28.8)
            ax.add_patch(Circle((v["x"], v["y"]), 0.24 if is_ep else 0.27,
                                facecolor="#ffffff" if is_ep else "#e2e8f0",
                                edgecolor="#000000", linewidth=0.3, zorder=5))
            ax.add_patch(Circle((v["x"], v["y"]), 0.10, facecolor="#11161d", edgecolor="none", zorder=6))
        # Key component refs on F.Cu
        if lname == "F.Cu":
            for fp in geom["footprints"]:
                if fp["ref"].startswith(("U", "J", "Y", "SW", "D", "H")):
                    ax.text(fp["x"], fp["y"], fp["ref"], color="#ffffff", fontsize=6.8, ha="center", va="center",
                            fontweight="bold", bbox=dict(boxstyle="round,pad=0.12", facecolor="#000000", alpha=0.55, edgecolor="none"), zorder=7)

    fig.suptitle("Voice Buddy XR872AT EVT V2 — 4-Layer Copper Stackup (JLC04161H-3313, 75.0 x 55.0 mm)",
                 color="#ffffff", fontsize=13, fontweight="bold", y=0.985)
    plt.tight_layout(rect=[0, 0, 1, 0.96])
    out_cu = REV_DIR / "pcb_4layer_copper.png"
    fig.savefig(str(out_cu), dpi=180, facecolor=fig.get_facecolor())
    plt.close(fig)
    print(f"  Rendered {out_cu.name}")

    # --- 2. Floorplan & Functional Zoning Diagram ---
    fig, ax = plt.subplots(figsize=(13.5, 10.0), dpi=180)
    fig.patch.set_facecolor("#ffffff")
    ax.set_facecolor("#f7f9fb")
    ax.set_xlim(-4, W + 4)
    ax.set_ylim(H + 4, -4)
    ax.set_aspect("equal")
    ax.set_title("Voice Buddy XR872AT EVT V2 — Top Assembly Floorplan & Functional Zoning (75.0 x 55.0 mm)",
                 fontsize=12.5, fontweight="bold", pad=10)
    ax.set_xlabel("X (mm)", fontsize=9)
    ax.set_ylabel("Y (mm)", fontsize=9)
    ax.grid(True, linestyle=":", alpha=0.45, color="#94a3b8")
    ax.add_patch(Rectangle((0, 0), W, H, fill=True, facecolor="#e8f5e9", edgecolor="#1b4332", linewidth=2.0, zorder=1))

    # Functional zone overlays (label positions chosen to avoid component overlap!)
    zone_boxes = [
        (2.0,  2.0, 21.0, 20.0, "#fff3cd", "#b45309", "ZONE 1: Power Input & Protection (3.6-4.2V)", (11.5, 21.1, "center", "top")),
        (24.0, 1.5, 13.0, 17.5, "#fee2e2", "#dc2626", "ZONE 2: 2.4GHz RF\n(Pi-Match, U.FL, L3 Void)", (30.5, 2.3, "center", "top")),
        (38.0, 2.0, 34.5, 18.0, "#ede9fe", "#7c3aed", "ZONE 4: Debug UI, Keys (SW1-SW4), LEDs, Expansion J7", (52.5, 2.3, "center", "top")),
        (2.0, 23.0, 30.0, 29.5, "#dbeafe", "#1d4ed8", "ZONE 3A: QSPI Flash (U2) & Boot J2", (15.5, 51.6, "center", "bottom")),
        (31.5, 30.0, 29.5, 23.0, "#dcfce7", "#15803d", "ZONE 3B: Analog MIC, PA & 2nd-Order AEC (AGND Island)", (46.5, 52.3, "center", "bottom")),
    ]
    for x0, y0, bw, bh, fc, ec, label, (lx, ly, ha, va) in zone_boxes:
        ax.add_patch(Rectangle((x0, y0), bw, bh, facecolor=fc, edgecolor=ec, linestyle="--", linewidth=1.2, alpha=0.50, zorder=2))
        ax.text(lx, ly, label, fontsize=7.5, fontweight="bold", color=ec, ha=ha, va=va,
                bbox=dict(boxstyle="round,pad=0.18", facecolor="#ffffff", alpha=0.88, edgecolor=ec, lw=0.6), zorder=7)

    # Footprints
    for fp in geom["footprints"]:
        xs = [p["x"] - p["w"]/2 for p in fp["pads"]] + [p["x"] + p["w"]/2 for p in fp["pads"]]
        ys = [p["y"] - p["h"]/2 for p in fp["pads"]] + [p["y"] + p["h"]/2 for p in fp["pads"]]
        if not xs:
            continue
        x0, x1 = min(xs), max(xs)
        y0, y1 = min(ys), max(ys)
        bw, bh = max(x1 - x0, 0.8), max(y1 - y0, 0.8)
        cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
        if fp["ref"].startswith("FID"):
            ax.add_patch(Circle((fp["x"], fp["y"]), 0.6, facecolor="#f59e0b", edgecolor="#000000", linewidth=0.8, zorder=5))
            ax.text(fp["x"] + 1.0, fp["y"], fp["ref"], fontsize=6.5, color="#92400e", va="center", zorder=6)
            continue
        if fp["ref"].startswith("H"):
            ax.add_patch(Circle((fp["x"], fp["y"]), 1.6, facecolor="#ffffff", edgecolor="#111827", linewidth=1.4, zorder=5))
            ax.add_patch(Circle((fp["x"], fp["y"]), 3.0, fill=False, edgecolor="#6b7280", linestyle=":", linewidth=0.9, zorder=4))
            ax.text(fp["x"], fp["y"] + 3.6, fp["ref"], fontsize=6.8, ha="center", color="#374151", fontweight="bold", zorder=6)
            continue
        fc = "#d1d5db" if fp["dnp"] else ("#1d4ed8" if fp["ref"].startswith("U") else ("#059669" if fp["ref"].startswith("J") else ("#ea580c" if fp["ref"].startswith("SW") else "#334155")))
        ax.add_patch(Rectangle((x0, y0), bw, bh, facecolor=fc, edgecolor="#0f172a", linewidth=0.8, alpha=0.85, zorder=4))
        if not fp["ref"].startswith(("C", "R", "FB")):
            ax.text(cx, cy, fp["ref"], fontsize=7.0 if fp["ref"].startswith(("U", "J", "SW")) else 6.0,
                    color="#ffffff", ha="center", va="center", fontweight="bold", zorder=6)
        else:
            ax.text(cx, cy, fp["ref"], fontsize=4.8, color="#f8fafc", ha="center", va="center", zorder=6)

    # Dimension arrows
    ax.annotate("", xy=(0, -2.0), xytext=(W, -2.0), arrowprops=dict(arrowstyle="<->", color="#111827", lw=1.2))
    ax.text(W / 2, -2.5, "75.0 mm (4x M3 @ 69.0 x 49.0 mm)", ha="center", va="bottom", fontsize=8.5, fontweight="bold")
    ax.annotate("", xy=(-2.0, 0), xytext=(-2.0, H), arrowprops=dict(arrowstyle="<->", color="#111827", lw=1.2))
    ax.text(-2.6, H / 2, "55.0 mm", ha="right", va="center", rotation=90, fontsize=8.5, fontweight="bold")

    plt.tight_layout()
    out_fp = REV_DIR / "pcb_floorplan.png"
    fig.savefig(str(out_fp), dpi=180)
    plt.close(fig)
    print(f"  Rendered {out_fp.name}")


def package_self_contained_kicad_zip():
    """Package self-contained KiCad 10 project ZIP embedding all used official libraries locally."""
    # Discover referenced official symbol & footprint libraries from schematic & PCB
    sym_libs = set()
    fp_libs = set()
    for sch in PROJ_DIR.glob("*.kicad_sch"):
        txt = sch.read_text(encoding="utf-8")
        for m in re.finditer(r'\(lib_id "([^:"]+):', txt):
            if m.group(1) != "glm_xr872":
                sym_libs.add(m.group(1))
    pcb_txt = PCB_PATH.read_text(encoding="utf-8")
    for m in re.finditer(r'\(footprint "([^:"]+):', pcb_txt):
        if m.group(1) != "glm_xr872":
            fp_libs.add(m.group(1))

    # Also include power.kicad_sym if power symbols exist
    if "power" in sym_libs:
        pass
    print("Self-contained ZIP official sym libs:", sorted(sym_libs))
    print("Self-contained ZIP official fp libs:", sorted(fp_libs))

    zpath = OUT_DIR / f"{PROJECT}-kicad.zip"
    with tempfile.TemporaryDirectory(prefix="vb_kicad_zip_") as td:
        stage = Path(td) / PROJECT
        shutil.copytree(PROJ_DIR, stage, ignore=shutil.ignore_patterns("*.lck", "*-backups", "*.kicad_prl"))
        off_dir = stage / "libs" / "kicad_official"
        off_dir.mkdir(parents=True, exist_ok=True)

        sym_entries = [
            '\t(lib (name "glm_xr872")(type "KiCad")(uri "${KIPRJMOD}/libs/glm_xr872.kicad_sym")(options "")(descr "Custom XR872AT EVT V2 symbols"))'
        ]
        for sl in sorted(sym_libs):
            src = KICAD_SYM_DIR / f"{sl}.kicad_sym"
            if src.exists():
                shutil.copy2(src, off_dir / src.name)
                sym_entries.append(
                    f'\t(lib (name "{sl}")(type "KiCad")(uri "${{KIPRJMOD}}/libs/kicad_official/{sl}.kicad_sym")(options "")(descr "Bundled KiCad 10 official {sl}"))'
                )
        (stage / "sym-lib-table").write_text(
            "(sym_lib_table\n\t(version 7)\n" + "\n".join(sym_entries) + "\n)\n",
            encoding="utf-8",
        )

        fp_entries = [
            '\t(lib (name "glm_xr872")(type "KiCad")(uri "${KIPRJMOD}/libs/glm_xr872.pretty")(options "")(descr "Custom XR872AT EVT V2 footprints"))'
        ]
        for fl in sorted(fp_libs):
            src = KICAD_FP_DIR / f"{fl}.pretty"
            if src.exists():
                shutil.copytree(src, off_dir / f"{fl}.pretty")
                fp_entries.append(
                    f'\t(lib (name "{fl}")(type "KiCad")(uri "${{KIPRJMOD}}/libs/kicad_official/{fl}.pretty")(options "")(descr "Bundled KiCad 10 official {fl}"))'
                )
        (stage / "fp-lib-table").write_text(
            "(fp_lib_table\n\t(version 7)\n" + "\n".join(fp_entries) + "\n)\n",
            encoding="utf-8",
        )

        with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as zf:
            for p in sorted(stage.rglob("*")):
                if p.is_file():
                    zf.write(p, p.relative_to(Path(td)).as_posix())
    print(f"Wrote self-contained KiCad ZIP: {zpath} ({zpath.stat().st_size} bytes)")


def main():
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    export_gerbers_and_drill()
    dump_json = export_cpl_and_fab_pack()
    export_schematic_pdf_and_pngs()
    export_pcb_3d_renders()
    render_4layer_copper_and_floorplan(dump_json)
    package_self_contained_kicad_zip()
    print("ALL EXPORTS & RENDERS COMPLETED SUCCESSFULLY.")


if __name__ == "__main__":
    main()
