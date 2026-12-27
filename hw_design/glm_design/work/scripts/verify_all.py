#!/usr/bin/env python3
"""End-to-end verification suite for Voice Buddy XR872AT EVT V2 (KiCad 10 Single Source of Truth).

Runs:
  1. Native KiCad 10 ERC (--severity-all --exit-code-violations)
  2. Native KiCad 10 DRC (--schematic-parity --severity-all --exit-code-violations)
  3. 3-way pin-by-pin netlist parity (physical_connections.csv vs schematic.net vs pcbnew)
  4. P0/P1 hardware geometric metrics & stackup verification
  5. Third-party kicad-happy cross-audit (analyze_schematic, analyze_pcb, cross_verify)
  6. Manufacturing pack check + isolated clean-temp-dir self-contained ZIP reopen ERC+DRC

Writes honest JSON/rpt artifacts into work/checks/ and exits non-zero if any mandatory gate fails.
"""
from __future__ import annotations

import csv
import json
import math
import os
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REPO_ROOT = ROOT.parents[1]
PROJ_DIR = ROOT / "design" / "voice-buddy-xr872-v2"
PROJECT = "voice-buddy-xr872-v2"
SCH_PATH = PROJ_DIR / f"{PROJECT}.kicad_sch"
PCB_PATH = PROJ_DIR / f"{PROJECT}.kicad_pcb"

WORK_TABLES = ROOT / "work" / "design_tables"
WORK_BOM = ROOT / "work" / "bom"
CHECKS_DIR = ROOT / "work" / "checks"
OUT_DIR = ROOT / "output"
FAB_DIR = OUT_DIR / "fab_review"

KICAD_CLI = Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\bin\kicad-cli.exe")
KICAD_PY = Path(r"C:\Users\a\AppData\Local\Programs\KiCad\10.0\bin\python.exe")
KH_SCRIPTS = REPO_ROOT / "hw_design" / "skills" / "community" / "kicad-happy" / "skills" / "kicad" / "scripts"


def run_cmd(cmd: list[str], timeout: int = 120) -> tuple[int, str, str]:
    res = subprocess.run([str(c) for c in cmd], capture_output=True, text=True,
                         encoding="utf-8", errors="replace", timeout=timeout)
    return res.returncode, res.stdout, res.stderr


def gate_erc(sch_path: Path = SCH_PATH, rpt_path: Path | None = None) -> dict:
    rpt = rpt_path or (CHECKS_DIR / "erc.rpt")
    if rpt.exists():
        rpt.unlink()
    rc, out, err = run_cmd([
        KICAD_CLI, "sch", "erc",
        "--severity-all", "--exit-code-violations", "--units", "mm",
        "--output", str(rpt), str(sch_path),
    ])
    if rc != 0 and rc != 5 and not rpt.exists():
        rc, out, err = run_cmd([
            KICAD_CLI, "sch", "erc",
            "--severity-all", "--exit-code-violations", "--units", "mm",
            "--output", str(rpt), str(sch_path),
        ])
    txt = rpt.read_text(encoding="utf-8", errors="replace") if rpt.exists() else ""
    m_err = re.search(r"Errors\s*:?\s*(\d+)", txt)
    m_wrn = re.search(r"Warnings\s*:?\s*(\d+)", txt)
    errs = int(m_err.group(1)) if m_err else (-1 if rc != 0 else 0)
    wrns = int(m_wrn.group(1)) if m_wrn else 0
    return {
        "passed": rc == 0 and errs == 0 and wrns == 0,
        "exit_code": rc,
        "errors": errs,
        "warnings": wrns,
        "report": str(rpt),
        "stdout": out.strip(),
        "stderr": err.strip(),
    }


def gate_drc(pcb_path: Path = PCB_PATH, rpt_path: Path | None = None) -> dict:
    rpt = rpt_path or (CHECKS_DIR / "drc.rpt")
    if rpt.exists():
        rpt.unlink()
    rc, out, err = run_cmd([
        KICAD_CLI, "pcb", "drc",
        "--schematic-parity", "--severity-all", "--exit-code-violations", "--units", "mm",
        "--output", str(rpt), str(pcb_path),
    ])
    txt = rpt.read_text(encoding="utf-8", errors="replace") if rpt.exists() else ""
    def grab(pat: str) -> int:
        m = re.search(pat, txt)
        return int(m.group(1)) if m else -1
    viols = grab(r"Found\s+(\d+)\s+DRC violations")
    unconn = grab(r"Found\s+(\d+)\s+unconnected pads")
    parity = grab(r"Found\s+(\d+)\s+Footprint errors")
    return {
        "passed": rc == 0 and viols == 0 and unconn == 0 and parity == 0,
        "exit_code": rc,
        "violations": viols,
        "unconnected_pads": unconn,
        "footprint_parity_errors": parity,
        "report": str(rpt),
        "stdout": out.strip(),
    }


def gate_parity_and_metrics() -> tuple[dict, dict]:
    """Use KiCad 10 pcbnew to verify 243/243 pin parity AND P0/P1 hardware metrics."""
    helper = r'''
import csv, json, math, re, sys
from pathlib import Path
import pcbnew

pcb_path = Path(sys.argv[1])
net_path = Path(sys.argv[2])
csv_path = Path(sys.argv[3])
bom_path = Path(sys.argv[4])
parity_out = Path(sys.argv[5])
metrics_out = Path(sys.argv[6])

board = pcbnew.LoadBoard(str(pcb_path))

# 1. Parse canonical schematic.net (KiCad 10 multi-line S-expression) via balanced-paren tokenizer
def parse_kicad_netlist(text: str) -> dict[tuple[str, str], str]:
    tokens = re.findall(r'"(?:\\.|[^"\\])*"|\(|\)|[^\s()]+', text)
    pos = 0
    n = len(tokens)

    def parse_expr():
        nonlocal pos
        tok = tokens[pos]
        pos += 1
        if tok == "(":
            lst = []
            while pos < n and tokens[pos] != ")":
                lst.append(parse_expr())
            pos += 1  # consume ')'
            return lst
        if tok.startswith('"') and tok.endswith('"'):
            return tok[1:-1]
        return tok

    out = {}
    def walk_nets(node):
        if not isinstance(node, list) or not node:
            return
        if node[0] == "nets":
            for item in node[1:]:
                if isinstance(item, list) and item and item[0] == "net":
                    net_name = ""
                    nodes = []
                    for sub in item[1:]:
                        if isinstance(sub, list) and sub:
                            if sub[0] == "name" and len(sub) > 1:
                                net_name = sub[1].rsplit("/", 1)[-1]
                            elif sub[0] == "node":
                                ref, pin = "", ""
                                for ns in sub[1:]:
                                    if isinstance(ns, list) and len(ns) > 1:
                                        if ns[0] == "ref":
                                            ref = ns[1]
                                        elif ns[0] == "pin":
                                            pin = ns[1]
                                if ref and pin:
                                    nodes.append((ref, pin))
                    for r, p in nodes:
                        out[(r, p)] = net_name
        else:
            for child in node[1:]:
                walk_nets(child)

    while pos < n:
        if tokens[pos] == "(":
            walk_nets(parse_expr())
        else:
            pos += 1
    return out

sch_nets = parse_kicad_netlist(net_path.read_text(encoding="utf-8", errors="replace"))

# 2. Load physical_connections.csv (verify every row AND unique (ref, pin) keys)
csv_nets = {}
csv_rows = []
with open(csv_path, encoding="utf-8") as f:
    for row in csv.DictReader(f):
        ref = row["ref"].strip()
        pin = row["pin"].strip()
        net = row["net"].strip().rsplit("/", 1)[-1]
        csv_rows.append((ref, pin, net))
        if (ref, pin) in csv_nets and csv_nets[(ref, pin)] != net:
            raise AssertionError(f"Conflicting duplicate pin in CSV: {ref}.{pin}")
        csv_nets[(ref, pin)] = net

# 3. Extract live pcbnew pad nets
pcb_nets = {}
fp_map = {}
for fp in board.GetFootprints():
    ref = fp.GetReference()
    fp_map[ref] = fp
    for pad in fp.Pads():
        pnum = pad.GetNumber()
        if not pnum:
            continue
        net = pad.GetNetname().rsplit("/", 1)[-1]
        pcb_nets[(ref, pnum)] = net

all_keys = sorted(set(csv_nets.keys()) | set(sch_nets.keys()) | set(pcb_nets.keys()))
elec_keys = [k for k in all_keys if k[1] != ""]
mech_keys = [k for k in all_keys if k[1] == ""]
mismatches = []
def norm_net(v: str) -> str:
    if v == "NC" or v.startswith("unconnected-"):
        return "<NC>"
    return v
for k in elec_keys:
    v_csv = norm_net(csv_nets.get(k, "<MISSING>"))
    v_sch = norm_net(sch_nets.get(k, "<MISSING>"))
    v_pcb = norm_net(pcb_nets.get(k, "<MISSING>"))
    if not (v_csv == v_sch == v_pcb):
        mismatches.append({"ref": k[0], "pin": k[1], "csv": v_csv, "sch_net": v_sch, "pcb": v_pcb})
for k in mech_keys:
    v_csv = csv_nets.get(k, "")
    if v_csv != "" or k in sch_nets or k in pcb_nets:
        mismatches.append({"ref": k[0], "pin": k[1], "csv": v_csv, "sch_net": sch_nets.get(k, ""), "pcb": pcb_nets.get(k, "")})

parity_report = {
    "passed": len(mismatches) == 0 and len(elec_keys) == 243 and len(mech_keys) == 7 and len(csv_rows) == 250,
    "total_electrical_pins": len(elec_keys),
    "mechanical_fiducial_items": len(mech_keys),
    "csv_total_rows": len(csv_rows),
    "sch_netlist_pins": len(sch_nets),
    "pcb_unique_pins": len(pcb_nets),
    "mismatch_count": len(mismatches),
    "mismatches": mismatches[:50],
}
parity_out.write_text(json.dumps(parity_report, indent=2), encoding="utf-8")

# 4. Geometric & P0/P1 Engineering Metrics
tracks = [t for t in board.GetTracks() if t.GetClass() != "PCB_VIA"]
vias = [t for t in board.GetTracks() if t.GetClass() == "PCB_VIA"]

l2_tracks = [t for t in tracks if t.GetLayerName() == "In1.Cu"]
l3_tracks = [t for t in tracks if t.GetLayerName() == "In2.Cu"]

# U1 EP 4x4 thermal vias (U1 EP is centered at 37.1, 26.6, size 4.5x4.5 -> 34.85..39.35, 24.35..28.85)
u1 = fp_map["U1"]
u1_ep = [p for p in u1.Pads() if p.GetNumber() == "53"][0]
u1_cx, u1_cy = pcbnew.ToMM(u1_ep.GetPosition().x), pcbnew.ToMM(u1_ep.GetPosition().y)
u1_ep_w, u1_ep_h = round(pcbnew.ToMM(u1_ep.GetSize().x), 3), round(pcbnew.ToMM(u1_ep.GetSize().y), 3)
ep_vias = [v for v in vias if v.GetNetname() == "GND"
           and abs(pcbnew.ToMM(v.GetPosition().x) - u1_cx) <= u1_ep_w / 2.0
           and abs(pcbnew.ToMM(v.GetPosition().y) - u1_cy) <= u1_ep_h / 2.0]
u1_sig_pads = [p for p in u1.Pads() if p.GetNumber() not in ("", "53")]

# Helper for net stats
def net_stats(net_name):
    segs = [t for t in tracks if t.GetNetname() == net_name]
    layers = sorted(set(t.GetLayerName() for t in segs))
    widths = sorted(set(round(pcbnew.ToMM(t.GetWidth()), 3) for t in segs))
    total_len = round(sum(math.hypot(pcbnew.ToMM(t.GetEnd().x - t.GetStart().x),
                                     pcbnew.ToMM(t.GetEnd().y - t.GetStart().y)) for t in segs), 3)
    max_w = max(widths) if widths else 0.0
    return {"segments": len(segs), "layers": layers, "widths_mm": widths, "max_width_mm": max_w, "total_len_mm": total_len}

# Board bounding box from Edge.Cuts
bbox = board.GetBoardEdgesBoundingBox()
board_w = round(pcbnew.ToMM(bbox.GetWidth()), 2)
board_h = round(pcbnew.ToMM(bbox.GetHeight()), 2)

# Stackup check from raw .kicad_pcb
pcb_txt = pcb_path.read_text(encoding="utf-8", errors="replace")
has_jlc3313_stackup = "(stackup" in pcb_txt and "FR4-3313" in pcb_txt and "0.0994" in pcb_txt and "epsilon_r 4.05" in pcb_txt
rf_keepouts = [z for z in board.Zones() if z.GetIsRuleArea() and z.GetLayerSet().Contains(pcbnew.In2_Cu)]
l2_gnd_zones = [z for z in board.Zones() if (not z.GetIsRuleArea()) and z.GetLayerSet().Contains(pcbnew.In1_Cu) and z.GetNetname() == "GND"]
l2_agnd_zones = [z for z in board.Zones() if (not z.GetIsRuleArea()) and z.GetLayerSet().Contains(pcbnew.In1_Cu) and z.GetNetname() == "AGND"]
l3_vbat_zones = [z for z in board.Zones() if (not z.GetIsRuleArea()) and z.GetLayerSet().Contains(pcbnew.In2_Cu) and z.GetNetname() == "VBAT"]

# Audio top-layer-only verification (MIC + entire 2nd-order AEC LPF 100% F.Cu;
# LINE_PHYS21/22 main U1.21/22 -> R21.2/R20.2 is F.Cu, while DNP swap pads R22.2/R23.2 use B.Cu crossover bridge!)
audio_strict_top_nets = [
    "MIC_P", "MIC_N",
    "/03_Audio_PA_AEC_LPF/AEC_AC_P", "/03_Audio_PA_AEC_LPF/AEC_AC_N",
    "/03_Audio_PA_AEC_LPF/AEC_MID_P", "/03_Audio_PA_AEC_LPF/AEC_MID_N",
    "/03_Audio_PA_AEC_LPF/AEC_STG1_P", "/03_Audio_PA_AEC_LPF/AEC_STG1_N",
    "/03_Audio_PA_AEC_LPF/AEC_FILT_P", "/03_Audio_PA_AEC_LPF/AEC_FILT_N",
]
audio_stats = {n: net_stats(n) for n in audio_strict_top_nets + ["LINE_PHYS21", "LINE_PHYS22"]}
audio_all_top_only = all(audio_stats[n]["layers"] == ["F.Cu"] for n in audio_strict_top_nets)

# Flash U2 & J2 proximity to U1
u2 = fp_map["U2"]
j2 = fp_map["J2"]
u1_u2_dist = round(math.hypot(pcbnew.ToMM(u1.GetPosition().x - u2.GetPosition().x),
                              pcbnew.ToMM(u1.GetPosition().y - u2.GetPosition().y)), 2)
u2_j2_dist = round(math.hypot(pcbnew.ToMM(u2.GetPosition().x - j2.GetPosition().x),
                              pcbnew.ToMM(u2.GetPosition().y - j2.GetPosition().y)), 2)

# Pin conflict closures
pa23_net = pcb_nets.get(("U1", "27"), "")
pa15_net = pcb_nets.get(("U1", "43"), "")
pb00_net = pcb_nets.get(("U1", "3"), "")
pb01_net = pcb_nets.get(("U1", "4"), "")
c25_p2 = pcb_nets.get(("C25", "2"), "")
c26_p2 = pcb_nets.get(("C26", "2"), "")
agnd_pins = [
    ("TP8", "1"), ("C8", "2"), ("C9", "2"), ("C10", "2"),
    ("C17", "2"), ("C18", "2"), ("C24", "1"), ("R2", "1"), ("J4", "2"),
]
agnd_all_ok = all(pcb_nets.get(k, "") == "AGND" for k in agnd_pins)
r19_diff_ok = {pcb_nets.get(("R19", "1"), ""), pcb_nets.get(("R19", "2"), "")} == {"AEC_FILT_P", "AEC_FILT_N"}
c29_diff_ok = {pcb_nets.get(("C29", "1"), ""), pcb_nets.get(("C29", "2"), "")} == {"AEC_FILT_P", "AEC_FILT_N"}

# BOM LCSC check
bom_rows = list(csv.DictReader(open(bom_path, encoding="utf-8")))
bom_missing_lcsc = [r["Designator"] for r in bom_rows if not re.match(r"^C\d+$", r.get("LCSC Part #", "").strip())]

# Test points count
tp_refs = sorted(r for r in fp_map if r.startswith("TP"))

metrics = {
    "passed": True,
    "board_mm": {"width": board_w, "height": board_h, "target": "75.0 x 55.0"},
    "footprint_count": len(fp_map),
    "via_count": len(vias),
    "track_count": len(tracks),
    "bom_line_items": len(bom_rows),
    "bom_missing_lcsc": bom_missing_lcsc,
    "p0_01_epad": {
        "passed": len(ep_vias) == 16 and u1_ep_w == 4.5 and u1_ep_h == 4.5 and len(u1_sig_pads) == 52,
        "perimeter_pads": len(u1_sig_pads),
        "epad_size_mm": [u1_ep_w, u1_ep_h],
        "thermal_via_count": len(ep_vias),
        "via_drills_mm": sorted(set(round(pcbnew.ToMM(v.GetDrillValue()), 3) for v in ep_vias)),
    },
    "p0_02_power": {
        "passed": net_stats("VBAT_IN")["max_width_mm"] >= 0.50 and len(l3_vbat_zones) >= 1 and net_stats("VDDIO_3V3")["max_width_mm"] >= 0.40 and net_stats("VDD_ANA_1V8")["max_width_mm"] >= 0.40,
        "VBAT_IN": net_stats("VBAT_IN"),
        "VBAT": net_stats("VBAT"),
        "VBAT_PA": net_stats("/03_Audio_PA_AEC_LPF/VBAT_PA"),
        "VDDIO_3V3": net_stats("VDDIO_3V3"),
        "VDD_ANA_1V8": net_stats("VDD_ANA_1V8"),
        "VDD_DIG_1V1": net_stats("VDD_DIG_1V1"),
        "AVDD_2V8": net_stats("AVDD_2V8"),
        "L3_VBAT_zones": len(l3_vbat_zones),
        "test_points": tp_refs,
    },
    "p0_03_l2_gnd_and_xtal": {
        "passed": len(l2_tracks) == 0 and len(l3_tracks) == 0 and len(l2_gnd_zones) == 1 and len(l2_agnd_zones) == 1 and net_stats("XTAL1")["layers"] == ["F.Cu"] and net_stats("XTAL2")["layers"] == ["F.Cu"],
        "L2_signal_tracks": len(l2_tracks),
        "L3_signal_tracks": len(l3_tracks),
        "L2_GND_zones": len(l2_gnd_zones),
        "L2_AGND_zones": len(l2_agnd_zones),
        "XTAL1": net_stats("XTAL1"),
        "XTAL2": net_stats("XTAL2"),
        "xtal_total_len_mm": round(net_stats("XTAL1")["total_len_mm"] + net_stats("XTAL2")["total_len_mm"], 2),
        "xtal_note": "Both XTAL1/XTAL2 100% F.Cu over solid L2 GND; U1<->Y1 direct trace ~14.3 mm + load-cap stubs (C12/C13 DNP 10pF) = 24.2 mm; verify startup & SDD trim on EVT sample.",
    },
    "p0_04_audio_and_aec": {
        "passed": audio_all_top_only and c25_p2 == "GND" and c26_p2 == "GND" and agnd_all_ok and r19_diff_ok and c29_diff_ok,
        "all_mic_linein_aec_top_only": audio_all_top_only,
        "C25_pin2_gnd": c25_p2,
        "C26_pin2_gnd": c26_p2,
        "all_9_agnd_returns_verified": agnd_all_ok,
        "R19_C29_differential_verified": r19_diff_ok and c29_diff_ok,
        "SPK_P": net_stats("SPK_P"),
        "SPK_N": net_stats("SPK_N"),
        "audio_nets": audio_stats,
    },
    "p0_05_rf_and_stackup": {
        "passed": has_jlc3313_stackup and len(rf_keepouts) == 1 and net_stats("RF_SOC")["layers"] == ["F.Cu"] and net_stats("RF_SOC")["widths_mm"] == [0.2] and net_stats("/02_SoC_Flash_Clock_RF/RF_PORT")["layers"] == ["F.Cu"] and net_stats("/02_SoC_Flash_Clock_RF/RF_PORT")["widths_mm"] == [0.2],
        "has_jlc04161h_3313_stackup": has_jlc3313_stackup,
        "L3_rf_keepout_zones": len(rf_keepouts),
        "RF_SOC": net_stats("RF_SOC"),
        "RF_PORT": net_stats("/02_SoC_Flash_Clock_RF/RF_PORT"),
        "eq_note": "Exact 50-ohm CPWG trace width and annular ring require JLCPCB fab EQ confirmation before fabrication.",
    },
    "p1_closures": {
        "passed": pa23_net == "TEST_PD" and pa15_net == "AMP_EN" and pb00_net == "UART0_TX_SWDIO" and pb01_net == "UART0_RX_SWCLK" and u1_u2_dist < 20.0 and u2_j2_dist < 15.0 and len(bom_missing_lcsc) == 0,
        "U1_pin27_PA23": pa23_net,
        "U1_pin43_PA15": pa15_net,
        "U1_pin3_PB00": pb00_net,
        "U1_pin4_PB01": pb01_net,
        "U1_to_U2_flash_center_mm": u1_u2_dist,
        "U2_to_J2_boot_center_mm": u2_j2_dist,
    },
}

checks_ok = all([
    metrics["p0_01_epad"]["passed"],
    metrics["p0_02_power"]["passed"],
    metrics["p0_03_l2_gnd_and_xtal"]["passed"],
    metrics["p0_04_audio_and_aec"]["passed"],
    metrics["p0_05_rf_and_stackup"]["passed"],
    metrics["p1_closures"]["passed"],
])
metrics["passed"] = checks_ok
metrics_out.write_text(json.dumps(metrics, indent=2), encoding="utf-8")
print(f"PARITY_OK={parity_report['passed']} ({parity_report['total_electrical_pins']} electrical pins + {parity_report['mechanical_fiducial_items']} mech, {parity_report['csv_total_rows']} CSV rows) METRICS_OK={metrics['passed']}")
'''
    CHECKS_DIR.mkdir(parents=True, exist_ok=True)
    # Export fresh schematic.net first
    net_path = CHECKS_DIR / "schematic.net"
    rc, out, err = run_cmd([
        KICAD_CLI, "sch", "export", "netlist",
        "--format", "kicadsexpr", "--output", str(net_path), str(SCH_PATH),
    ])
    if rc != 0:
        raise RuntimeError(f"Netlist export failed: {err}")

    parity_out = CHECKS_DIR / "parity_report.json"
    metrics_out = CHECKS_DIR / "metrics_report.json"
    with tempfile.NamedTemporaryFile("w", suffix=".py", delete=False, encoding="utf-8") as tf:
        tf.write(helper)
        tf_path = Path(tf.name)
    try:
        rc, out, err = run_cmd([
            KICAD_PY, str(tf_path), str(PCB_PATH), str(net_path),
            str(WORK_TABLES / "physical_connections.csv"),
            str(WORK_BOM / "bom_jlcpcb.csv"),
            str(parity_out), str(metrics_out),
        ])
        if rc != 0:
            raise RuntimeError(f"pcbnew metrics script failed: {err}\n{out}")
    finally:
        tf_path.unlink(missing_ok=True)

    return (
        json.loads(parity_out.read_text(encoding="utf-8")),
        json.loads(metrics_out.read_text(encoding="utf-8")),
    )


def gate_kicad_happy_audit() -> dict:
    """Run third-party kicad-happy analyzers and record raw findings honestly."""
    audit = {"available": KH_SCRIPTS.exists(), "scripts_dir": str(KH_SCRIPTS), "runs": {}}
    if not KH_SCRIPTS.exists():
        return audit

    py = sys.executable
    out_sch = CHECKS_DIR / "kh_schematic.json"
    out_pcb = CHECKS_DIR / "kh_pcb.json"
    out_xver = CHECKS_DIR / "kh_cross_verify.json"

    for name, script, args, out_file in [
        ("analyze_schematic", "analyze_schematic.py", [str(SCH_PATH), "--output", str(out_sch)], out_sch),
        ("analyze_pcb",       "analyze_pcb.py",       [str(PCB_PATH), "--output", str(out_pcb)], out_pcb),
        ("cross_verify",      "cross_verify.py",      [str(SCH_PATH), str(PCB_PATH), "--output", str(out_xver)], out_xver),
    ]:
        sp = KH_SCRIPTS / script
        if not sp.exists():
            audit["runs"][name] = {"status": "missing_script"}
            continue
        rc, stdout, stderr = run_cmd([py, str(sp)] + args, timeout=90)
        entry = {"exit_code": rc, "output_file": str(out_file)}
        if out_file.exists():
            try:
                data = json.loads(out_file.read_text(encoding="utf-8", errors="replace"))
                # Extract concise summary without dumping megabytes
                summary = data.get("summary") or data.get("kicad_version") or {}
                entry["summary"] = summary
                if isinstance(data.get("findings"), list):
                    entry["finding_count"] = len(data["findings"])
                    by_sev = {}
                    for f in data["findings"]:
                        sev = str(f.get("severity", "info")).lower()
                        by_sev[sev] = by_sev.get(sev, 0) + 1
                    entry["by_severity"] = by_sev
            except Exception as exc:
                entry["parse_note"] = str(exc)
                entry["stdout_head"] = stdout[:500]
        else:
            entry["stdout_head"] = stdout[:500]
            entry["stderr_head"] = stderr[:500]
        audit["runs"][name] = entry

    out_path = CHECKS_DIR / "kicad_happy_audit.json"
    out_path.write_text(json.dumps(audit, indent=2), encoding="utf-8")
    return audit


def gate_fab_pack_and_zip_reopen() -> dict:
    """Verify fab_review pack integrity + extract self-contained KiCad ZIP to clean temp dir and re-run ERC & DRC."""
    res = {"fab_pack": {"passed": False}, "zip_reopen": {"passed": False}}

    # 1. Fab pack checks
    gz = FAB_DIR / "gerbers.zip"
    bom = FAB_DIR / "bom_jlcpcb.csv"
    cpl = FAB_DIR / "cpl_jlcpcb.csv"
    nr = FAB_DIR / "NOT_RELEASED.txt"
    gerber_files = []
    non_empty = False
    if gz.exists():
        with zipfile.ZipFile(gz, "r") as zf:
            for info in zf.infolist():
                gerber_files.append({"name": info.filename, "size": info.file_size})
            non_empty = len(gerber_files) >= 12 and all(x["size"] > 20 for x in gerber_files)
    cpl_rows = len(list(csv.DictReader(open(cpl, encoding="utf-8")))) if cpl.exists() else 0
    bom_rows = len(list(csv.DictReader(open(bom, encoding="utf-8")))) if bom.exists() else 0
    res["fab_pack"] = {
        "passed": non_empty and bom_rows >= 35 and cpl_rows >= 50 and nr.exists(),
        "gerber_zip_bytes": gz.stat().st_size if gz.exists() else 0,
        "gerber_file_count": len(gerber_files),
        "all_gerbers_non_empty": non_empty,
        "bom_rows": bom_rows,
        "cpl_populated_rows": cpl_rows,
        "not_released_gate_present": nr.exists(),
    }

    # 2. Clean-temp-dir ZIP reopen test
    kz = OUT_DIR / f"{PROJECT}-kicad.zip"
    if not kz.exists():
        res["zip_reopen"] = {"passed": False, "error": "KiCad ZIP missing"}
        return res

    with tempfile.TemporaryDirectory(prefix="vb_clean_reopen_") as td:
        tdir = Path(td)
        with zipfile.ZipFile(kz, "r") as zf:
            zf.extractall(tdir)
        ext_proj = tdir / PROJECT
        ext_sch = ext_proj / f"{PROJECT}.kicad_sch"
        ext_pcb = ext_proj / f"{PROJECT}.kicad_pcb"
        ext_erc_rpt = tdir / "reopen_erc.rpt"
        ext_drc_rpt = tdir / "reopen_drc.rpt"

        rc_erc, out_erc, err_erc = run_cmd([
            KICAD_CLI, "sch", "erc",
            "--severity-all", "--exit-code-violations", "--units", "mm",
            "--output", str(ext_erc_rpt), str(ext_sch),
        ])
        rc_drc, out_drc, err_drc = run_cmd([
            KICAD_CLI, "pcb", "drc",
            "--schematic-parity", "--severity-all", "--exit-code-violations", "--units", "mm",
            "--output", str(ext_drc_rpt), str(ext_pcb),
        ])
        res["zip_reopen"] = {
            "passed": rc_erc == 0 and rc_drc == 0,
            "zip_bytes": kz.stat().st_size,
            "erc_exit_code": rc_erc,
            "erc_stdout": out_erc.strip(),
            "drc_exit_code": rc_drc,
            "drc_stdout": out_drc.strip(),
        }

    (CHECKS_DIR / "zip_reopen_report.json").write_text(json.dumps(res, indent=2), encoding="utf-8")
    return res


def main():
    CHECKS_DIR.mkdir(parents=True, exist_ok=True)
    print("=== [1/6] Native KiCad 10 ERC ===", flush=True)
    erc = gate_erc()
    print(f"ERC: passed={erc['passed']} (errors={erc['errors']}, warnings={erc['warnings']})", flush=True)

    print("=== [2/6] Native KiCad 10 DRC (--schematic-parity --severity-all) ===", flush=True)
    drc = gate_drc()
    print(f"DRC: passed={drc['passed']} (violations={drc['violations']}, unconnected={drc['unconnected_pads']}, parity={drc['footprint_parity_errors']})", flush=True)

    print("=== [3-4/6] 3-Way Pin Parity (243/243) & P0/P1 Hardware Metrics ===", flush=True)
    parity, metrics = gate_parity_and_metrics()
    print(f"PARITY: passed={parity['passed']} ({parity['total_electrical_pins']} electrical pins + {parity['mechanical_fiducial_items']} mech, {parity['mismatch_count']} mismatches)", flush=True)
    print(f"METRICS: passed={metrics['passed']} (EP={metrics['p0_01_epad']['thermal_via_count']} vias, L2_trks={metrics['p0_03_l2_gnd_and_xtal']['L2_signal_tracks']}, audio_top_only={metrics['p0_04_audio_and_aec']['all_mic_linein_aec_top_only']}, RF_3313={metrics['p0_05_rf_and_stackup']['has_jlc04161h_3313_stackup']})", flush=True)

    print("=== [5/6] Third-Party kicad-happy Cross-Audit ===", flush=True)
    kh = gate_kicad_happy_audit()
    for k, v in kh.get("runs", {}).items():
        print(f"  kicad-happy/{k}: rc={v.get('exit_code')} findings={v.get('finding_count', 'n/a')} by_sev={v.get('by_severity', {})}", flush=True)

    print("=== [6/6] Manufacturing Pack & Clean-Temp-Dir Self-Contained ZIP Reopen ===", flush=True)
    pack_zip = gate_fab_pack_and_zip_reopen()
    print(f"FAB PACK: passed={pack_zip['fab_pack']['passed']} (gerbers={pack_zip['fab_pack']['gerber_file_count']}, bom={pack_zip['fab_pack']['bom_rows']}, cpl={pack_zip['fab_pack']['cpl_populated_rows']})", flush=True)
    print(f"ZIP REOPEN: passed={pack_zip['zip_reopen']['passed']} (erc_rc={pack_zip['zip_reopen'].get('erc_exit_code')}, drc_rc={pack_zip['zip_reopen'].get('drc_exit_code')})", flush=True)

    all_ok = all([
        erc["passed"],
        drc["passed"],
        parity["passed"],
        metrics["passed"],
        pack_zip["fab_pack"]["passed"],
        pack_zip["zip_reopen"]["passed"],
    ])
    summary = {
        "overall_passed": all_ok,
        "erc": erc,
        "drc": drc,
        "parity": parity,
        "metrics_passed": metrics["passed"],
        "fab_pack_passed": pack_zip["fab_pack"]["passed"],
        "zip_reopen_passed": pack_zip["zip_reopen"]["passed"],
    }
    (CHECKS_DIR / "verify_summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print("\nOVERALL VERIFICATION:", "PASS" if all_ok else "FAIL")
    sys.exit(0 if all_ok else 1)


if __name__ == "__main__":
    main()
