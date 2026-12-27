#!/usr/bin/env python3
"""Render V2.1 Placement-Only Evaluation Visuals (1:1 V2 vs V2.1, Flight-Line Topology, 3D Top)."""
from __future__ import annotations

import json
import subprocess
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import Circle, Polygon, Rectangle

ROOT = Path(__file__).resolve().parents[1]
EVAL_DIR = Path(__file__).resolve().parent
OUT_DIR = EVAL_DIR / "out"
V2_GEOM = ROOT / "work" / "checks" / "pcb_geom_dump.json"
V21_GEOM = OUT_DIR / "v2_1_geom.json"
V21_PCB = EVAL_DIR / "kicad_v2_1" / "voice-buddy-xr872-v2.kicad_pcb"
KICAD_CLI = Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\bin\kicad-cli.exe")


def fp_bbox(fp: dict, geom: dict) -> tuple[float, float, float, float]:
    xs, ys = [], []
    if "pads" in fp:
        for p in fp["pads"]:
            xs.append(p["x"])
            ys.append(p["y"])
    else:
        for k, xy in geom["pads"].items():
            if k.startswith(fp["ref"] + "."):
                xs.append(xy[0])
                ys.append(xy[1])
    if not xs:
        return fp["x"] - 0.5, fp["y"] - 0.5, fp["x"] + 0.5, fp["y"] + 0.5
    # Add realistic body half-margin around outer pads
    r = fp["ref"]
    if r == "U1":
        return fp["x"] - 3.0, fp["y"] - 3.0, fp["x"] + 3.0, fp["y"] + 3.0
    if r == "U2":
        return min(xs) - 0.8, min(ys) - 0.6, max(xs) + 0.8, max(ys) + 0.6
    if r == "U3":
        return min(xs) - 0.5, min(ys) - 0.5, max(xs) + 0.5, max(ys) + 0.5
    if r.startswith("SW"):
        return min(xs) - 0.5, min(ys) - 0.5, max(xs) + 0.5, max(ys) + 0.5
    if r.startswith("H"):
        return fp["x"] - 1.6, fp["y"] - 1.6, fp["x"] + 1.6, fp["y"] + 1.6
    if r.startswith("J"):
        return min(xs) - 0.9, min(ys) - 0.9, max(xs) + 0.9, max(ys) + 0.9
    if r == "D3":
        return min(xs) - 1.0, min(ys) - 1.2, max(xs) + 1.0, max(ys) + 1.2
    if r == "J3":
        return fp["x"] - 1.8, fp["y"] - 1.8, fp["x"] + 1.8, fp["y"] + 1.8
    if r == "Y1":
        return fp["x"] - 1.25, fp["y"] - 1.6, fp["x"] + 1.25, fp["y"] + 1.6
    if r.startswith("TP"):
        return fp["x"] - 0.75, fp["y"] - 0.75, fp["x"] + 0.75, fp["y"] + 0.75
    return min(xs) - 0.35, min(ys) - 0.35, max(xs) + 0.35, max(ys) + 0.35


def draw_board(ax, geom: dict, title: str, show_ratsnest: bool = False):
    W, H = geom["board_w_mm"], geom["board_h_mm"]
    ax.set_facecolor("#f8fafc")
    ax.set_xlim(-3.0, W + 3.0)
    ax.set_ylim(H + 3.5, -3.5)
    ax.set_aspect("equal")
    ax.set_title(title, fontsize=10.5, fontweight="bold", pad=8)
    ax.set_xlabel("X (mm)", fontsize=8.5)
    ax.set_ylabel("Y (mm)", fontsize=8.5)
    ax.grid(True, linestyle=":", alpha=0.4, color="#94a3b8")
    ax.add_patch(Rectangle((0, 0), W, H, facecolor="#ecfdf5", edgecolor="#064e3b", linewidth=2.0, zorder=1))

    if show_ratsnest:
        # Stepped AGND island on L2: covers U1 audio pins + C8/R2 + U3 PA + AEC Stg2 + J4 MIC + C17/C18/TP8,
        # while NOTCHING OUT digital keys SW3/SW4 (R25/R26) and J7 so digital return currents never cross AGND!
        agnd_poly = [
            (19.4, 17.5), (36.2, 17.5), (36.2, 28.8), (52.8, 28.8),
            (52.8, 36.8), (19.4, 36.8)
        ]
        ax.add_patch(Polygon(agnd_poly, closed=True, facecolor="#bbf7d0", edgecolor="#15803d",
                             linestyle="--", linewidth=1.2, alpha=0.45, zorder=2))
        ax.text(20.0, 36.2, "Stepped AGND Island (L2 — excludes digital SW3/SW4/J7)",
                fontsize=6.8, color="#166534", fontweight="bold", zorder=3)
        # L3 RF Void centered directly under J3 (x=23.2) + RF Pi-match (C15/R9/C16)
        rf_void = [(20.0, 1.0), (26.4, 1.0), (26.4, 10.6), (22.6, 10.6), (20.0, 7.6)]
        ax.add_patch(Polygon(rf_void, closed=True, facecolor="#fecdd3", edgecolor="#e11d48", linestyle="--",
                             linewidth=1.1, hatch="///", alpha=0.35, zorder=2))
        ax.text(23.2, 1.35, "L3 RF VOID", fontsize=6.5, color="#be123c", ha="center", va="top", fontweight="bold", zorder=3)

        # Draw critical signal/power flight-lines (MST / key point-to-point!)
        nets = geom["nets"]
        pads = geom["pads"]
        by_net: dict[str, list[tuple[str, float, float]]] = {}
        for pk, n in nets.items():
            if not n or n.startswith("unconnected-") or pk in geom["pads"] and pk.split(".")[0] in ("H1","H2","H3","H4","FID1","FID2","FID3"):
                continue
            by_net.setdefault(n, []).append((pk, pads[pk][0], pads[pk][1]))

        def draw_chain(net_name: str, chain: list[str], col: str, lw: float = 1.6, ls: str = "-"):
            pts = [pads[p] for p in chain if p in pads]
            if len(pts) >= 2:
                ax.plot([p[0] for p in pts], [p[1] for p in pts], color=col, linewidth=lw, linestyle=ls, alpha=0.88, zorder=5)

        # RF (yellow-gold)
        draw_chain("RF", ["U1.52", "C15.1", "R9.1", "R9.2", "C16.1", "J3.1"], "#d97706", 2.4)
        # XTAL (cyan)
        draw_chain("XTAL", ["U1.1", "Y1.3", "C13.1"], "#0891b2", 2.2)
        draw_chain("XTAL", ["U1.2", "Y1.1", "C12.1"], "#0891b2", 2.2)
        # QSPI Flash (royal blue)
        for n, pair in [
            ("FLASH_CLK_MCU", ["U1.9", "R5.1"]),
            ("FLASH_CLK",     ["R5.2", "U2.6"]),
            ("FLASH_CS_N",    ["U1.14", "U2.1", "R6.2"]),
            ("FLASH_IO0",     ["U1.13", "U2.5"]),
            ("FLASH_IO1",     ["U1.12", "U2.2"]),
            ("FLASH_IO2_BOOT2", ["U1.11", "U2.3", "R7.2", "J2.1"]),
            ("FLASH_IO3_BOOT3", ["U1.10", "U2.7", "R8.2", "J2.2"]),
        ]:
            draw_chain(n, pair, "#2563eb", 1.6)
        # Power entry & PA power (red)
        draw_chain("PWR", ["J1.1", "D3.1", "R1.1", "R1.2", "C1.1", "C2.1", "U1.51"], "#dc2626", 2.0)
        draw_chain("PA_PWR", ["C2.1", "FB1.1", "FB1.2", "C21.1", "C22.1", "U3.6"], "#ef4444", 1.7, "--")
        # DAC -> PA -> SPK -> AEC -> LINEIN (orange -> magenta)
        draw_chain("DAC", ["U1.18", "C23.1", "C23.2", "R12.1", "R12.2", "U3.4"], "#ea580c", 1.9)
        draw_chain("SPK", ["U3.5", "J5.1", "TP9.1", "R15.1"], "#f59e0b", 2.0)
        draw_chain("SPK", ["U3.8", "J5.2", "TP10.1", "R16.1"], "#f59e0b", 2.0)
        draw_chain("AEC", ["R15.2", "C25.1", "C27.1", "R17.1", "R19.1", "C30.1", "R20.1", "R22.1"], "#db2777", 1.7)
        draw_chain("AEC", ["R16.2", "C26.1", "C28.1", "R18.1", "R19.2", "C31.1", "R21.1", "R23.1"], "#ec4899", 1.7)
        draw_chain("LINE", ["R21.2", "U1.21"], "#be185d", 2.0)
        draw_chain("LINE", ["R20.2", "U1.22"], "#be185d", 2.0)
        # MIC (purple)
        draw_chain("MIC", ["U1.24", "C19.1"], "#7c3aed", 2.0)
        draw_chain("MIC", ["U1.25", "C20.1"], "#7c3aed", 2.0)
        draw_chain("MICB", ["R10.1", "R10.2", "R11.1", "C17.1", "C18.1", "J4.1"], "#9333ea", 1.7)
        # Decap star spokes to U1
        for u_pin, c_pin in [("U1.51","C2.1"),("U1.50","C3.1"),("U1.49","C4.1"),("U1.48","C5.1"),
                             ("U1.47","R3.2"),("U1.36","C6.1"),("U1.37","C7.1"),("U1.28","C8.1"),
                             ("U1.27","R4.1"),("U1.19","C9.1"),("U1.20","C10.1")]:
            draw_chain("DEC", [u_pin, c_pin], "#0f766e", 1.4, ":")

    for fp in geom["footprints"]:
        x0, y0, x1, y1 = fp_bbox(fp, geom)
        bw, bh = max(x1 - x0, 0.7), max(y1 - y0, 0.7)
        cx, cy = (x0 + x1) / 2, (y0 + y1) / 2
        r = fp["ref"]
        if r.startswith("FID"):
            ax.add_patch(Circle((fp["x"], fp["y"]), 0.55, facecolor="#f59e0b", edgecolor="#000000", lw=0.7, zorder=6))
            continue
        if r.startswith("H"):
            ax.add_patch(Circle((fp["x"], fp["y"]), 1.6, facecolor="#ffffff", edgecolor="#111827", lw=1.3, zorder=6))
            ax.add_patch(Circle((fp["x"], fp["y"]), 2.8, fill=False, edgecolor="#6b7280", ls=":", lw=0.8, zorder=5))
            continue
        if r == "U1":
            fc, ec = "#1d4ed8", "#0f172a"
        elif r == "U2":
            fc, ec = "#0284c7", "#0f172a"
        elif r == "U3":
            fc, ec = "#0f766e", "#0f172a"
        elif r.startswith("J"):
            fc, ec = "#059669", "#064e3b"
        elif r.startswith("SW"):
            fc, ec = "#ea580c", "#7c2d12"
        elif r == "Y1":
            fc, ec = "#6366f1", "#1e1b4b"
        elif r == "J3":
            fc, ec = "#eab308", "#713f12"
        elif r.startswith("TP"):
            fc, ec = "#facc15", "#854d0e"
        elif r in ("R20", "R21") or r in ("C2","C3","C4","C5","C6","C7","C8","C9","C10","C14","C21","C22"):
            fc, ec = "#0d9488", "#134e4a"
        else:
            fc, ec = "#475569", "#1e293b"
        if r.startswith("TP"):
            ax.add_patch(Circle((fp["x"], fp["y"]), 0.75, facecolor=fc, edgecolor=ec, lw=0.9, zorder=6))
        else:
            ax.add_patch(Rectangle((x0, y0), bw, bh, facecolor=fc, edgecolor=ec, lw=0.75, alpha=0.88, zorder=4))
        fs = 6.8 if r.startswith(("U", "J", "SW", "Y", "D3")) else (5.6 if r.startswith("TP") else 4.6)
        ax.text(cx, cy, r, fontsize=fs, color="#ffffff", ha="center", va="center", fontweight="bold", zorder=7)


def main():
    v2 = json.loads(V2_GEOM.read_text(encoding="utf-8"))
    v21 = json.loads(V21_GEOM.read_text(encoding="utf-8"))

    # 1. Exact 1:1 Scale Side-by-Side Comparison (V2 75x55mm vs V2.1 55x38mm)
    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(16.5, 7.6), dpi=180, gridspec_kw={"width_ratios": [75, 55]})
    draw_board(ax1, v2, "V2 Baseline: 75.0 x 55.0 mm (4,125 mm², loose & long audio/decap loops)", show_ratsnest=False)
    draw_board(ax2, v21, "V2.1 Placement Eval: 55.0 x 38.0 mm (2,090 mm², -49.3% area, pin-driven)", show_ratsnest=False)
    ax2.set_xlim(-20.0, 58.0)
    ax2.set_ylim(58.5, -3.5)
    fig.suptitle("1:1 True Physical Scale Comparison — V2 (75×55 mm) vs V2.1 Placement-Only (55×38 mm, -49.3% Area)",
                 fontsize=12.5, fontweight="bold", y=0.98)
    plt.tight_layout(rect=[0, 0, 1, 0.95])
    fig.savefig(str(OUT_DIR / "v2_1_vs_v2_comparison.png"), dpi=180)
    plt.close(fig)
    print("Rendered v2_1_vs_v2_comparison.png")

    # 2. High-Res V2.1 Placement + Critical Flight-Lines & Proximity Map
    fig, ax = plt.subplots(figsize=(13.5, 9.6), dpi=190)
    draw_board(ax, v21, "V2.1 Placement-Only Topology & Critical Flight-Lines (55.0 x 38.0 mm, UNROUTED — Sign-Off Gate)", show_ratsnest=True)
    # Legend
    from matplotlib.lines import Line2D
    handles = [
        Line2D([0], [0], color="#d97706", lw=2.4, label="2.4GHz RF 50Ω (U1.52→Pi→J3)"),
        Line2D([0], [0], color="#0891b2", lw=2.2, label="40MHz XTAL (U1.1/2→Y1)"),
        Line2D([0], [0], color="#2563eb", lw=1.8, label="QSPI Flash + Local Boot (U1↔U2↔J2)"),
        Line2D([0], [0], color="#dc2626", lw=2.0, label="Power VBAT / VBAT_PA"),
        Line2D([0], [0], color="#ea580c", lw=2.0, label="DAC→U3 PA & BTL SPK→J5"),
        Line2D([0], [0], color="#db2777", lw=1.8, label="2nd-Order Diff AEC LPF→U1.21/22"),
        Line2D([0], [0], color="#7c3aed", lw=2.0, label="Analog MIC Frontend→J4"),
        Line2D([0], [0], color="#0f766e", lw=1.5, ls=":", label="U1 Per-Pin Decap Spokes"),
    ]
    ax.legend(handles=handles, loc="lower left", bbox_to_anchor=(0.0, -0.15), ncol=4, fontsize=8.0, frameon=True)
    plt.tight_layout()
    fig.savefig(str(OUT_DIR / "v2_1_floorplan_ratsnest.png"), dpi=190, bbox_inches="tight")
    plt.close(fig)
    print("Rendered v2_1_floorplan_ratsnest.png")

    # 3. Native KiCad 10 3D Top Render
    out_3d = OUT_DIR / "v2_1_top_3d.png"
    subprocess.run([
        str(KICAD_CLI), "pcb", "render",
        "--output", str(out_3d),
        "--side", "top", "--width", "1600", "--height", "1200",
        "--quality", "high", "--background", "opaque", "--zoom", "1.08",
        str(V21_PCB),
    ], check=True)
    print(f"Rendered {out_3d.name}")


if __name__ == "__main__":
    main()
