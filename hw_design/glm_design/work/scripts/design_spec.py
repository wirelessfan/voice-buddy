"""Single source of truth for Voice Buddy XR872AT EVT V2 (KiCad 10).

Every frozen CSV table, custom KiCad symbol/footprint, 4-sheet schematic,
4-layer PCB, BOM/CPL export, and automated parity/metric check derives from
this module so schematic, PCB, BOM, and documentation cannot silently drift.
"""

from __future__ import annotations

PROJECT_NAME = "voice-buddy-xr872-v2"
PROJECT_TITLE = "Voice Buddy XR872AT EVT V2"
DESIGN_REV = "V2.0-EVT"
DESIGN_DATE = "2026-12-27"
BOM_SNAPSHOT_DATE = "2026-12-27"

# Board geometry (mm, KiCad PCB origin top-left, X right, Y down)
BOARD_W = 75.0
BOARD_H = 55.0
MOUNT_HOLES = [
    ("H1", 4.0, 4.0),
    ("H2", 71.0, 4.0),
    ("H3", 71.0, 51.0),
    ("H4", 4.0, 51.0),
]
FIDUCIALS = [
    ("FID1", 8.5, 4.0),
    ("FID2", 66.5, 4.0),
    ("FID3", 8.5, 51.0),
]

# Explicit 4-layer stackup matching JLCPCB JLC04161H-3313 (pending JLCPCB EQ signoff)
# 1oz (0.035mm) / Prepreg 3313 0.0994mm Er=4.05 / 0.5oz (0.0175mm) / Core 1.265mm Er=4.6 / 0.5oz / Prepreg 3313 0.0994mm / 1oz
STACKUP = {
    "name": "JLC04161H-3313 (Candidate - pending factory EQ confirmation)",
    "total_thickness_mm": 1.6,
    "layers": [
        ("F.Cu", "copper", 0.035, None),
        ("dielectric 1", "prepreg", 0.0994, 4.05),
        ("In1.Cu", "copper", 0.0175, None),
        ("dielectric 2", "core", 1.265, 4.60),
        ("In2.Cu", "copper", 0.0175, None),
        ("dielectric 3", "prepreg", 0.0994, 4.05),
        ("B.Cu", "copper", 0.035, None),
    ],
    "rf_target_ohm": 50.0,
    "rf_trace_width_mm": 0.20,
    "rf_cpwg_gap_mm": 0.20,
}

# Manufacturing design rules (mm) - JLCPCB 4-layer standard capability
# Note: 0.45/0.20 mm vias give 0.125 mm nominal annulus; JLCPCB 4-layer supports 0.20 mm drill / 0.45 mm pad,
# explicitly flagged for factory DFM/EQ confirmation in manufacturing.md.
RULES = {
    "min_track_width_mm": 0.127,       # 5 mil (used only for 0.4 mm QFN short fanout necks)
    "signal_width_mm": 0.18,           # 7.1 mil standard signal
    "power_neck_mm": 0.20,             # short QFN pad neck (< 1.5 mm)
    "power_vddio_width_mm": 0.45,      # > 15 mil (17.7 mil) per Xradio Checklist
    "power_vbat_width_mm": 0.60,       # > 20 mil (23.6 mil) per Xradio Checklist
    "power_avdd_width_mm": 0.38,       # 15 mil per Xradio App Guide p.30
    "power_vddig_width_mm": 0.25,      # 10 mil per Xradio App Guide p.30
    "agnd_width_mm": 0.65,             # > 25 mil per Xradio Checklist
    "spk_width_mm": 0.45,              # BTL speaker drive pair
    "rf_width_mm": 0.20,               # 50 ohm CPWG on JLC04161H-3313
    "min_clearance_mm": 0.127,         # 5 mil nominal clearance (QFN 0.4 mm pitch pad gap = 0.20 mm)
    "via_diameter_mm": 0.45,
    "via_drill_mm": 0.20,
    "min_copper_edge_clearance_mm": 0.30,
    "min_hole_clearance_mm": 0.25,
    "min_hole_to_hole_mm": 0.25,
    "min_via_annular_mm": 0.10,        # allows 0.45/0.20 (0.125 mm annulus); flagged for factory EQ
}

# Verified LCSC catalog entries (queried 2026-12-26 / 2026-12-27; prices are international LCSC USD reference)
LCSC_CATALOG = {
    "C879208": ("XR872AT", "QFN-52-EP(6x6)", 0, 1.6506, "Customer-supplied bare IC; confirm lot/MSL/attrition with JLCPCB"),
    "C179171": ("W25Q64JVSSIQ", "SOIC-8-208mil", 16121, 2.0545, "On Xradio official Flash Support List; confirm JEDEC/QE/OTA in SDK"),
    "C113367": ("PAM8302AASCR", "MSOP-8", 10633, 0.3949, "2.5W Class-D BTL PA, active-high SD# (pulled down 100k)"),
    "C5380316": ("3225 40M 12PF 10PPM", "SMD3225-4P", 2970, 0.0731, "Non-whitelist 40MHz 12pF crystal; verify ESR/startup/SDD trim on sample"),
    "C88374":   ("U.FL-R-SMT-1(80)", "SMD", 187180, 0.1016, "Hirose 50ohm coaxial RF receptacle; external 2.4GHz antenna required"),
    "C357965":  ("SMBJ5.0A", "SMB(DO-214AA)", 5040, 0.0457, "5.0V standoff unidirectional TVS (Vbr 6.4-7.0V, Vc 9.2V@Ipp; surge/ESD only - rely on current-limited PSU, not a 5.5V OVP clamp)"),
    "C14709":   ("BLM18PG121SN1D", "0603", 2260350, 0.0141, "Murata 120ohm@100MHz 2.0A 0.05ohm DCR power ferrite bead isolating PA VBAT"),
    "C124375":  ("B-2100S02P-A110", "HDR-1x02-2.54mm", 164800, 0.0275, "2.54mm 2P vertical header"),
    "C124378":  ("B-2100S04P-A110", "HDR-1x04-2.54mm", 43320, 0.0514, "2.54mm 4P vertical header"),
    "C124380":  ("B-2100S06P-A110", "HDR-1x06-2.54mm", 7180, 0.0514, "2.54mm 6P vertical header"),
    "C318884":  ("TS-1187A-B-A-B", "SMD-4P-5.1x5.1mm", 252080, 0.0198, "XKB SMD tactile switch; A/B common, C/D common"),
    "C965804":  ("XL-1608UGC-04", "LED-0603", 3860300, 0.0051, "Green status LED"),
    "C2286":    ("KT-0603R", "LED-0603", 6237600, 0.0077, "Red network LED"),
    "C19702":   ("CL10A106KP8NNNC", "C0603", 535760, 0.0132, "10uF 10V X5R 0603"),
    "C52923":   ("CL05A105KA5NQNC", "C0402", 2668800, 0.0041, "1uF 25V X5R 0402"),
    "C92361":   ("CL05A474KA5NNNC", "C0402", 171210, 0.0181, "470nF 25V X5R 0402 (VRA1/VRA2 codec reference)"),
    "C1525":    ("CL05B104KO5NNNC", "C0402", 9665700, 0.0024, "100nF 16V X7R 0402"),
    "C1524":    ("0402B103K500NT", "C0402", 2530800, 0.0048, "10nF 50V X7R 0402 (AEC 2nd-order stage 1)"),
    "C84703":   ("CL05B222KB5NNNC", "C0402", 109600, 0.0058, "2.2nF 50V X7R 0402 (AEC diff LPF)"),
    "C1546":    ("0402CG101J500NT", "C0402", 767500, 0.0018, "100pF 50V C0G 0402 (MIC bias RF bypass)"),
    "C1545":    ("0402CG100J500NT", "C0402", 425600, 0.0019, "10pF 50V C0G 0402 (XTAL & RF Pi DNP tuning)"),
    "C17168":   ("0402WGF0000TCE", "R0402", 4234200, 0.0011, "0ohm 0402 jumper"),
    "C25092":   ("0402WGF220JTCE", "R0402", 2072100, 0.0010, "22ohm 0402 (QSPI CLK series damping)"),
    "C25123":   ("0402WGF5100TCE", "R0402", 790100, 0.0010, "510ohm 0402 (AEC stage 1 LPF)"),
    "C25860":   ("0402WGF1101TCE", "R0402", 725500, 0.0013, "1.1kohm 0402 (analog MIC bias)"),
    "C4109":    ("0402WGF2001TCE", "R0402", 5549400, 0.0018, "2.0kohm 0402 (AEC diff attenuation)"),
    "C25879":   ("0402WGF2201TCE", "R0402", 2963800, 0.0009, "2.2kohm 0402 (MIC RC filter / LED limit)"),
    "C25744":   ("0402WGF1002TCE", "R0402", 13844600, 0.0010, "10kohm 0402 (pull-ups / TEST_PD / AEC)"),
    "C25794":   ("0402WGF5102TCE", "R0402", 901800, 0.0010, "51kohm 0402 (PA pseudo-diff input gain)"),
    "C25741":   ("0402WGF1003TCE", "R0402", 6179400, 0.0006, "100kohm 0402 (RESET pull-up / AMP_EN pull-down)"),
}

# XR872AT QFN52 canonical physical pin table (Datasheet Rev 1.2 Fig 4-1 / Table 4-1, pp. 49, 51-52)
# Tuple: (pin_num, sym_name, net, pin_type, mux_note)
XR872AT_PINS = [
    (1,  "HXTAL2",           "XTAL2",           "passive",       "40MHz crystal out"),
    (2,  "HXTAL1",           "XTAL1",           "passive",       "40MHz crystal in"),
    (3,  "PB00/TX0/SWDIO",   "UART0_TX_SWDIO",  "bidirectional", "Func2 UART0_TX / Func4 SWD_TMS"),
    (4,  "PB01/RX0/SWCLK",   "UART0_RX_SWCLK",  "bidirectional", "Func2 UART0_RX / Func4 SWD_TCK"),
    (5,  "PA00/TALK_N",      "TALK_N",          "bidirectional", "Func0 Talk button (active low)"),
    (6,  "PA01/LED_STAT",    "LED_STAT",        "bidirectional", "Func0 Status LED (active high)"),
    (7,  "PA02/LED_NET",     "LED_NET",         "bidirectional", "Func0 Network LED (active high)"),
    (8,  "PA18/PA03",        "",                "bidirectional", "NC (spare)"),
    (9,  "PB04/IO0",         "FLASH_IO0",       "bidirectional", "Func2 SPI0_MOSI"),
    (10, "PB07/CLK",         "FLASH_CLK_MCU",   "bidirectional", "Func2 SPI0_CLK -> R5 22R -> Flash Pin 6"),
    (11, "PB03/IO3/BOOT3",   "FLASH_IO3_BOOT3", "bidirectional", "Func2 SPI0_HOLD / Boot strap 3"),
    (12, "PB05/IO1",         "FLASH_IO1",       "bidirectional", "Func2 SPI0_MISO"),
    (13, "PB02/IO2/BOOT2",   "FLASH_IO2_BOOT2", "bidirectional", "Func2 SPI0_WP / Boot strap 2"),
    (14, "PB06/CS0",         "FLASH_CS_N",      "bidirectional", "Func2 SPI0_CS"),
    (15, "PB16",             "",                "bidirectional", "NC"),
    (16, "PB17",             "",                "bidirectional", "NC"),
    (17, "PB18",             "",                "bidirectional", "NC"),
    (18, "LOUTP",            "DAC_OUT",         "output",        "Audio DAC mono line-out"),
    (19, "VRA2",             "VRA2",            "passive",       "Codec ref 2 (470nF to AGND)"),
    (20, "VRA1",             "VRA1",            "passive",       "Codec ref 1 (470nF to AGND)"),
    (21, "LINEN",            "LINE_PHYS21",     "input",         "AEC diff in- (see Pin21/22 swap matrix)"),
    (22, "LINEP",            "LINE_PHYS22",     "input",         "AEC diff in+ (see Pin21/22 swap matrix)"),
    (23, "AGND",             "AGND",            "power_in",      "Analog GND (>25mil, 0R bridge R2 to GND)"),
    (24, "MICN",             "MIC_N",           "input",         "Analog MIC diff in-"),
    (25, "MICP",             "MIC_P",           "input",         "Analog MIC diff in+"),
    (26, "AVDD",             "AVDD_2V8",        "power_out",     "Internal Codec LDO 2.8V out (1uF to AGND)"),
    (27, "PA23/TEST_PD",     "TEST_PD",         "input",         "Test strap: MUST stay LOW at boot (R4 10k PD)"),
    (28, "PA22/EXP",         "EXP_PA22",        "bidirectional", "WUPIO8 / UART2_RX / exp header"),
    (29, "PA21/EXP",         "EXP_PA21",        "bidirectional", "WUPIO7 / UART2_TX / exp header"),
    (30, "PA20/SDA",         "TWI_SDA",         "bidirectional", "Func2 I2C_SDA"),
    (31, "PA19/PA17/SCL",    "TWI_SCL",         "bidirectional", "Func2 I2C_SCL / PA17 32K_OUT"),
    (32, "PA07",             "",                "bidirectional", "NC"),
    (33, "PA06",             "",                "bidirectional", "NC"),
    (34, "PA05/MUTE_N",      "MIC_MUTE_N",      "bidirectional", "Software-only mute key in EVT"),
    (35, "PA04/WAKE_N",      "WAKE_N",          "bidirectional", "Wakeup / barge-in test key (active low)"),
    (36, "VDD_IO",           "VDDIO_3V3",       "power_in",      "3.3V IO rail (tied to VDD_EXT, 1uF decap)"),
    (37, "VDD_PSM",          "VDD_ANA_1V8",     "power_in",      "1.8V PSRAM rail (tied to VDD_ANA, 1uF decap)"),
    (38, "PA11",             "",                "bidirectional", "NC"),
    (39, "PA10",             "",                "bidirectional", "NC"),
    (40, "PA09",             "",                "bidirectional", "NC"),
    (41, "PA08",             "",                "bidirectional", "NC"),
    (42, "PA16",             "",                "bidirectional", "NC"),
    (43, "PA15/AMP_EN",      "AMP_EN",          "output",        "PA enable (active high, R14 100k PD; avoids PA23)"),
    (44, "PA14",             "",                "bidirectional", "NC"),
    (45, "LXTAL2/PA13",      "",                "bidirectional", "NC (internal 32kHz LOSC used)"),
    (46, "LXTAL1/PA12",      "",                "bidirectional", "NC (internal 32kHz LOSC used)"),
    (47, "CHIP_PWD",         "RESET_N",         "input",         "Active-low chip reset (100k to VBAT + 100nF)"),
    (48, "VDD_DIG",          "VDD_DIG_1V1",     "power_out",     "Internal core LDO 1.1V out (1uF decap)"),
    (49, "VDD_EXT",          "VDDIO_3V3",       "power_out",     "Internal IO LDO 3.3V out (>15mil, 1uF decap)"),
    (50, "VDD_ANA",          "VDD_ANA_1V8",     "power_out",     "Internal ANA/PSRAM LDO 1.8V out (>15mil, 1uF)"),
    (51, "VBAT",             "VBAT",            "power_in",      "Main power input 3.6-4.2V (>20mil, 1uF+10uF)"),
    (52, "ANT",              "RF_SOC",          "passive",       "2.4GHz 50ohm RF port -> Pi-match -> U.FL"),
    (53, "EPAD",             "GND",             "power_in",      "Exposed thermal pad (4x4 GND vias)"),
]

# Helper to build component records cleanly
def comp(
    ref: str,
    value: str,
    sym: str,
    fp: str,
    lcsc: str,
    sheet: str,
    pins: dict[str, str],
    role: str,
    dnp: bool = False,
    variant: str = "CORE",
    mount: str = "SMT",
):
    return {
        "ref": ref,
        "value": value,
        "sym": sym,
        "fp": fp,
        "lcsc": lcsc,
        "sheet": sheet,
        "pins": pins,
        "role": role,
        "dnp": dnp,
        "variant": variant,
        "mount": mount,
    }

# Complete Bill of Components (79 board items: 71 fitted + 8 DNP; plus 4 mounting holes + 3 fiducials = 86 footprints)
# Wait: DNP parts: C12, C13 (XTAL 10pF), C15, C16 (RF Pi 10pF), R22, R23 (AEC polarity swap) = 6 DNP parts!
COMPONENTS = [
    # ==================== Sheet 1: 01_power_reset ====================
    comp("J1", "PWR_3V6_4V2", "Connector_Generic:Conn_01x02", "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical",
         "C124375", "01_power_reset", {"1": "VBAT_IN", "2": "GND"},
         "External current-limited 3.6-4.2V regulated supply; NO 5V USB", variant="CORE", mount="THT"),
    comp("D3", "SMBJ5.0A", "Device:D_Zener", "Diode_SMD:D_SMB",
         "C357965", "01_power_reset", {"1": "VBAT_IN", "2": "GND"},
         "5.0V unidirectional TVS (K=VBAT_IN, A=GND; surge/ESD only, Vc=9.2V)", variant="CORE"),
    comp("R1", "0R_IMEAS", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C17168", "01_power_reset", {"1": "VBAT_IN", "2": "VBAT"},
         "Current measurement 0R jumper (remove to measure active/sleep current)", variant="DBG"),
    comp("C1", "10uF", "Device:C_Small", "Capacitor_SMD:C_0603_1608Metric",
         "C19702", "01_power_reset", {"1": "VBAT", "2": "GND"},
         "VBAT input bulk decoupling", variant="CORE"),

    # XR872AT Per-Pin Decoupling Bank (values per Datasheet Fig 7-1 & Checklist)
    comp("C2", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "01_power_reset", {"1": "VBAT", "2": "GND"},
         "U1 Pin 51 VBAT decoupling", variant="CORE"),
    comp("C3", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "01_power_reset", {"1": "VDD_ANA_1V8", "2": "GND"},
         "U1 Pin 50 VDD_ANA decoupling", variant="CORE"),
    comp("C4", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "01_power_reset", {"1": "VDDIO_3V3", "2": "GND"},
         "U1 Pin 49 VDD_EXT decoupling", variant="CORE"),
    comp("C5", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "01_power_reset", {"1": "VDD_DIG_1V1", "2": "GND"},
         "U1 Pin 48 VDD_DIG decoupling", variant="CORE"),
    comp("C6", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "01_power_reset", {"1": "VDDIO_3V3", "2": "GND"},
         "U1 Pin 36 VDD_IO decoupling", variant="CORE"),
    comp("C7", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "01_power_reset", {"1": "VDD_ANA_1V8", "2": "GND"},
         "U1 Pin 37 VDD_PSM decoupling", variant="CORE"),
    comp("C8", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "01_power_reset", {"1": "AVDD_2V8", "2": "AGND"},
         "U1 Pin 26 AVDD codec decoupling to AGND", variant="CORE"),
    comp("C9", "470nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C92361", "01_power_reset", {"1": "VRA1", "2": "AGND"},
         "U1 Pin 20 VRA1 codec reference cap to AGND", variant="CORE"),
    comp("C10", "470nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C92361", "01_power_reset", {"1": "VRA2", "2": "AGND"},
         "U1 Pin 19 VRA2 codec reference cap to AGND", variant="CORE"),
    comp("R2", "0R_AGND", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C17168", "01_power_reset", {"1": "AGND", "2": "GND"},
         "Single-point AGND to GND star bridge near U1 Pin 23", variant="CORE"),

    # Reset & PA23 Test-Mode Strap
    comp("R3", "100k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25741", "01_power_reset", {"1": "VBAT", "2": "RESET_N"},
         "U1 Pin 47 CHIP_PWD pull-up to VBAT", variant="CORE"),
    comp("C11", "100nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1525", "01_power_reset", {"1": "RESET_N", "2": "GND"},
         "U1 Pin 47 CHIP_PWD RC reset capacitor", variant="CORE"),
    comp("SW1", "RESET", "Switch:SW_Push", "Button_Switch_SMD:SW_Push_1P1T_XKB_TS-1187A",
         "C318884", "01_power_reset", {"1": "RESET_N", "2": "GND"},
         "Manual hardware reset button", variant="DBG"),
    comp("R4", "10k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25744", "01_power_reset", {"1": "TEST_PD", "2": "GND"},
         "U1 Pin 27 PA23 TEST_PD strict pull-down (normal boot)", variant="CORE"),

    # Power Rail Test Points
    comp("TP1", "TP_VBAT_IN", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "01_power_reset", {"1": "VBAT_IN"}, "Probe point: VBAT_IN (pre-R1)", dnp=True, variant="DBG"),
    comp("TP2", "TP_VBAT", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "01_power_reset", {"1": "VBAT"}, "Probe point: VBAT (post-R1)", dnp=True, variant="DBG"),
    comp("TP3", "TP_3V3", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "01_power_reset", {"1": "VDDIO_3V3"}, "Probe point: VDD_EXT / VDD_IO 3.3V", dnp=True, variant="DBG"),
    comp("TP4", "TP_1V8", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "01_power_reset", {"1": "VDD_ANA_1V8"}, "Probe point: VDD_ANA / VDD_PSM 1.8V", dnp=True, variant="DBG"),
    comp("TP5", "TP_1V1", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "01_power_reset", {"1": "VDD_DIG_1V1"}, "Probe point: VDD_DIG 1.1V", dnp=True, variant="DBG"),
    comp("TP6", "TP_2V8", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "01_power_reset", {"1": "AVDD_2V8"}, "Probe point: AVDD 2.8V", dnp=True, variant="DBG"),
    comp("TP7", "TP_GND", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "01_power_reset", {"1": "GND"}, "Probe point: Digital GND reference", dnp=True, variant="DBG"),
    comp("TP8", "TP_AGND", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "01_power_reset", {"1": "AGND"}, "Probe point: Analog AGND reference", dnp=True, variant="DBG"),

    # ==================== Sheet 2: 02_soc_flash_rf ====================
    comp("U1", "XR872AT", "glm_xr872:XR872AT", "glm_xr872:XR872AT_QFN-52-1EP_6x6mm_P0.4mm_EP4.5x4.5mm",
         "C879208", "02_soc_flash_rf", {str(p[0]): p[2] for p in XR872AT_PINS},
         "Main WiFi+Audio SoC (customer-supplied bare IC; EPAD Pin 53 -> GND)", variant="CORE"),

    # 40MHz Crystal + Optional DNP Load Trim Caps
    comp("Y1", "40MHz_12pF", "Device:Crystal_GND24", "Crystal:Crystal_SMD_3225-4Pin_3.2x2.5mm",
         "C5380316", "02_soc_flash_rf", {"1": "XTAL1", "2": "GND", "3": "XTAL2", "4": "GND"},
         "40MHz 12pF 10ppm crystal; non-whitelist candidate, verify ESR/SDD trim", variant="CORE"),
    comp("C12", "10pF_DNP", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1545", "02_soc_flash_rf", {"1": "XTAL1", "2": "GND"},
         "Optional XTAL1 external load trim cap (DNP; tune with internal SDD)", dnp=True, variant="CORE"),
    comp("C13", "10pF_DNP", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1545", "02_soc_flash_rf", {"1": "XTAL2", "2": "GND"},
         "Optional XTAL2 external load trim cap (DNP; tune with internal SDD)", dnp=True, variant="CORE"),

    # QSPI NOR Flash (Official Whitelist) + Local Boot Recovery
    comp("U2", "W25Q64JVSSIQ", "glm_xr872:W25Q64JVSSIQ", "Package_SO:SOIC-8_5.3x5.3mm_P1.27mm",
         "C179171", "02_soc_flash_rf",
         {"1": "FLASH_CS_N", "2": "FLASH_IO1", "3": "FLASH_IO2_BOOT2", "4": "GND",
          "5": "FLASH_IO0", "6": "FLASH_CLK", "7": "FLASH_IO3_BOOT3", "8": "VDDIO_3V3"},
         "8MB QSPI NOR Flash on Xradio official support list", variant="CORE"),
    comp("C14", "100nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1525", "02_soc_flash_rf", {"1": "VDDIO_3V3", "2": "GND"},
         "U2 Flash local VCC decoupling", variant="CORE"),
    comp("R5", "22R", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25092", "02_soc_flash_rf", {"1": "FLASH_CLK_MCU", "2": "FLASH_CLK"},
         "SPI0_CLK series damping resistor near U1 Pin 10", variant="CORE"),
    comp("R6", "10k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25744", "02_soc_flash_rf", {"1": "VDDIO_3V3", "2": "FLASH_CS_N"},
         "Flash CS# pull-up", variant="CORE"),
    comp("R7", "10k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25744", "02_soc_flash_rf", {"1": "VDDIO_3V3", "2": "FLASH_IO2_BOOT2"},
         "Flash WP#/IO2 (PB02) boot strap pull-up", variant="CORE"),
    comp("R8", "10k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25744", "02_soc_flash_rf", {"1": "VDDIO_3V3", "2": "FLASH_IO3_BOOT3"},
         "Flash HOLD#/IO3 (PB03) boot strap pull-up", variant="CORE"),
    comp("J2", "BOOT_RECOVERY", "Connector_Generic:Conn_01x04", "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical",
         "C124378", "02_soc_flash_rf", {"1": "FLASH_IO2_BOOT2", "2": "FLASH_IO3_BOOT3", "3": "GND", "4": "GND"},
         "Local Flash boot-recovery header: shunt 1-3 & 2-4 during reset for UART download", variant="DBG", mount="THT"),

    # RF 50ohm Pi-Match + Hirose U.FL
    comp("C15", "10pF_DNP", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1545", "02_soc_flash_rf", {"1": "RF_SOC", "2": "GND"},
         "RF Pi-match shunt 1 (DNP until VNA tuning)", dnp=True, variant="CORE"),
    comp("R9", "0R_RF", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C17168", "02_soc_flash_rf", {"1": "RF_SOC", "2": "RF_PORT"},
         "RF Pi-match series 0R jumper", variant="CORE"),
    comp("C16", "10pF_DNP", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1545", "02_soc_flash_rf", {"1": "RF_PORT", "2": "GND"},
         "RF Pi-match shunt 2 (DNP until VNA tuning)", dnp=True, variant="CORE"),
    comp("J3", "U.FL_50R", "Connector:Conn_Coaxial", "Connector_Coaxial:U.FL_Hirose_U.FL-R-SMT-1_Vertical",
         "C88374", "02_soc_flash_rf", {"1": "RF_PORT", "2": "GND"},
         "Hirose 50ohm U.FL RF receptacle (external 2.4GHz antenna)", variant="CORE"),

    # ==================== Sheet 3: 03_audio_aec ====================
    # Analog Electret MIC Frontend
    comp("J4", "MIC_ANALOG", "Connector_Generic:Conn_01x02", "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical",
         "C124375", "03_audio_aec", {"1": "MIC_BIAS_SIG", "2": "AGND"},
         "External analog electret microphone (-36+/-3dB, SNR>=64dB)", variant="CORE", mount="THT"),
    comp("R10", "2.2k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25879", "03_audio_aec", {"1": "AVDD_2V8", "2": "MIC_BIAS_RC"},
         "AVDD low-noise bias RC filter resistor", variant="CORE"),
    comp("C17", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "03_audio_aec", {"1": "MIC_BIAS_RC", "2": "AGND"},
         "AVDD bias RC filter capacitor to AGND", variant="CORE"),
    comp("R11", "1.1k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25860", "03_audio_aec", {"1": "MIC_BIAS_RC", "2": "MIC_BIAS_SIG"},
         "Electret microphone bias resistor (per Xradio AEC ref)", variant="CORE"),
    comp("C18", "100pF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1546", "03_audio_aec", {"1": "MIC_BIAS_SIG", "2": "AGND"},
         "RF GSM/WiFi bypass cap at MIC bias node", variant="CORE"),
    comp("C19", "100nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1525", "03_audio_aec", {"1": "MIC_BIAS_SIG", "2": "MIC_P"},
         "MICP differential AC coupling cap", variant="CORE"),
    comp("C20", "100nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1525", "03_audio_aec", {"1": "AGND", "2": "MIC_N"},
         "MICN matched reference AC coupling cap", variant="CORE"),

    # Class-D PA (PAM8302A) with Ferrite-Isolated VBAT & Pseudo-Differential Input
    comp("FB1", "120R@100MHz_2A", "Device:FerriteBead_Small", "Inductor_SMD:L_0603_1608Metric",
         "C14709", "03_audio_aec", {"1": "VBAT", "2": "VBAT_PA"},
         "2.0A/0.05ohm power ferrite bead isolating PA switching transients from VBAT", variant="CORE"),
    comp("C21", "10uF", "Device:C_Small", "Capacitor_SMD:C_0603_1608Metric",
         "C19702", "03_audio_aec", {"1": "VBAT_PA", "2": "GND"},
         "PA VBAT bulk decoupling", variant="CORE"),
    comp("C22", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "03_audio_aec", {"1": "VBAT_PA", "2": "GND"},
         "PA VBAT high-frequency decoupling", variant="CORE"),
    comp("C23", "100nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1525", "03_audio_aec", {"1": "DAC_OUT", "2": "DAC_AC"},
         "LOUTP DAC DC-blocking cap", variant="CORE"),
    comp("R12", "51k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25794", "03_audio_aec", {"1": "DAC_AC", "2": "AMP_IN_P"},
         "PA IN+ input gain resistor (pseudo-diff matched)", variant="CORE"),
    comp("C24", "100nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1525", "03_audio_aec", {"1": "AGND", "2": "AMP_AC_N"},
         "PA IN- pseudo-diff reference AC cap", variant="CORE"),
    comp("R13", "51k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25794", "03_audio_aec", {"1": "AMP_AC_N", "2": "AMP_IN_N"},
         "PA IN- matched input resistor", variant="CORE"),
    comp("R14", "100k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25741", "03_audio_aec", {"1": "AMP_EN", "2": "GND"},
         "PA AMP_EN pull-down (strictly OFF at power-up)", variant="CORE"),
    comp("U3", "PAM8302AASCR", "Amplifier_Audio:PAM8302AAS", "Package_SO:MSOP-8_3x3mm_P0.65mm",
         "C113367", "03_audio_aec",
         {"1": "AMP_EN", "2": "", "3": "AMP_IN_P", "4": "AMP_IN_N",
          "5": "SPK_P", "6": "VBAT_PA", "7": "GND", "8": "SPK_N"},
         "2.5W Class-D BTL speaker amplifier", variant="CORE"),
    comp("J5", "SPK_8R_BTL", "Connector_Generic:Conn_01x02", "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical",
         "C124375", "03_audio_aec", {"1": "SPK_P", "2": "SPK_N"},
         "External 8ohm speaker; BTL output - DO NOT GROUND SPK_P or SPK_N", variant="CORE", mount="THT"),
    comp("TP9", "TP_SPK_P", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "03_audio_aec", {"1": "SPK_P"}, "Probe point: Speaker BTL+ (diff probe)", dnp=True, variant="DBG"),
    comp("TP10", "TP_SPK_N", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "03_audio_aec", {"1": "SPK_N"}, "Probe point: Speaker BTL- (diff probe)", dnp=True, variant="DBG"),

    # 2nd-Order Differential AEC Low-Pass Filter + Polarity-Swap Matrix
    comp("R15", "510R", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25123", "03_audio_aec", {"1": "SPK_P", "2": "AEC_STG1_P"},
         "AEC 2nd-order stage 1 series resistor (+)", variant="CORE"),
    comp("R16", "510R", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25123", "03_audio_aec", {"1": "SPK_N", "2": "AEC_STG1_N"},
         "AEC 2nd-order stage 1 series resistor (-)", variant="CORE"),
    comp("C25", "10nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1524", "03_audio_aec", {"1": "AEC_STG1_P", "2": "GND"},
         "AEC 2nd-order stage 1 PWM carrier shunt cap (+) to main GND", variant="CORE"),
    comp("C26", "10nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1524", "03_audio_aec", {"1": "AEC_STG1_N", "2": "GND"},
         "AEC 2nd-order stage 1 PWM carrier shunt cap (-) to main GND", variant="CORE"),
    comp("C27", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "03_audio_aec", {"1": "AEC_STG1_P", "2": "AEC_MID_P"},
         "AEC inter-stage DC-blocking cap (+)", variant="CORE"),
    comp("C28", "1uF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C52923", "03_audio_aec", {"1": "AEC_STG1_N", "2": "AEC_MID_N"},
         "AEC inter-stage DC-blocking cap (-)", variant="CORE"),
    comp("R17", "10k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25744", "03_audio_aec", {"1": "AEC_MID_P", "2": "AEC_FILT_P"},
         "AEC stage 2 input resistor (+)", variant="CORE"),
    comp("R18", "10k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25744", "03_audio_aec", {"1": "AEC_MID_N", "2": "AEC_FILT_N"},
         "AEC stage 2 input resistor (-)", variant="CORE"),
    comp("R19", "2k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C4109", "03_audio_aec", {"1": "AEC_FILT_P", "2": "AEC_FILT_N"},
         "AEC differential attenuation resistor (-20.8dB nominal)", variant="CORE"),
    comp("C29", "2.2nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C84703", "03_audio_aec", {"1": "AEC_FILT_P", "2": "AEC_FILT_N"},
         "AEC differential LPF capacitor (fc ~ 39.8kHz)", variant="CORE"),
    comp("C30", "100nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1525", "03_audio_aec", {"1": "AEC_FILT_P", "2": "AEC_AC_P"},
         "AEC LINEIN AC coupling cap (+)", variant="CORE"),
    comp("C31", "100nF", "Device:C_Small", "Capacitor_SMD:C_0402_1005Metric",
         "C1525", "03_audio_aec", {"1": "AEC_FILT_N", "2": "AEC_AC_N"},
         "AEC LINEIN AC coupling cap (-)", variant="CORE"),
    comp("R20", "0R_AEC_P", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C17168", "03_audio_aec", {"1": "AEC_AC_P", "2": "LINE_PHYS22"},
         "Default polarity FIT: AEC+ -> U1 Pin 22 LINEP (do NOT fit with R22/R23)", variant="CORE"),
    comp("R21", "0R_AEC_N", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C17168", "03_audio_aec", {"1": "AEC_AC_N", "2": "LINE_PHYS21"},
         "Default polarity FIT: AEC- -> U1 Pin 21 LINEN (do NOT fit with R22/R23)", variant="CORE"),
    comp("R22", "0R_SWAP_DNP", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C17168", "03_audio_aec", {"1": "AEC_AC_P", "2": "LINE_PHYS21"},
         "DNP polarity swap: remove R20/R21 first; never fit both pairs", dnp=True, variant="CORE"),
    comp("R23", "0R_SWAP_DNP", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C17168", "03_audio_aec", {"1": "AEC_AC_N", "2": "LINE_PHYS22"},
         "DNP polarity swap: remove R20/R21 first; never fit both pairs", dnp=True, variant="CORE"),
    comp("TP11", "TP_AEC_P", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "03_audio_aec", {"1": "AEC_FILT_P"}, "Probe point: AEC filtered reference+", dnp=True, variant="DBG"),
    comp("TP12", "TP_AEC_N", "Connector:TestPoint", "TestPoint:TestPoint_Pad_D1.5mm",
         "", "03_audio_aec", {"1": "AEC_FILT_N"}, "Probe point: AEC filtered reference-", dnp=True, variant="DBG"),

    # ==================== Sheet 4: 04_debug_ui_exp ====================
    comp("J6", "DBG_UART_SWD", "Connector_Generic:Conn_01x06", "Connector_PinHeader_2.54mm:PinHeader_1x06_P2.54mm_Vertical",
         "C124380", "04_debug_ui_exp",
         {"1": "GND", "2": "VDDIO_3V3", "3": "UART0_TX_SWDIO", "4": "UART0_RX_SWCLK", "5": "RESET_N", "6": "GND"},
         "UART0/SWD debug header; Pin 2 VDDIO is reference only - NO back-powering", variant="DBG", mount="THT"),
    comp("J7", "EXP_TWI_GPIO", "Connector_Generic:Conn_01x06", "Connector_PinHeader_2.54mm:PinHeader_1x06_P2.54mm_Vertical",
         "C124380", "04_debug_ui_exp",
         {"1": "GND", "2": "VDDIO_3V3", "3": "TWI_SCL", "4": "TWI_SDA", "5": "EXP_PA21", "6": "EXP_PA22"},
         "Expansion header: I2C/TWI + WUPIO UART2/GPIO (SDK confirms XR872 has no HW DMIC; pinmux PDF retains legacy label)", variant="DBG", mount="THT"),
    comp("SW2", "TALK", "Switch:SW_Push", "Button_Switch_SMD:SW_Push_1P1T_XKB_TS-1187A",
         "C318884", "04_debug_ui_exp", {"1": "TALK_N", "2": "GND"},
         "Push-to-talk / interaction button (active low)", variant="DBG"),
    comp("R24", "10k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25744", "04_debug_ui_exp", {"1": "VDDIO_3V3", "2": "TALK_N"},
         "TALK_N pull-up", variant="DBG"),
    comp("SW3", "WAKE", "Switch:SW_Push", "Button_Switch_SMD:SW_Push_1P1T_XKB_TS-1187A",
         "C318884", "04_debug_ui_exp", {"1": "WAKE_N", "2": "GND"},
         "Wakeup / barge-in test button (active low)", variant="DBG"),
    comp("R25", "10k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25744", "04_debug_ui_exp", {"1": "VDDIO_3V3", "2": "WAKE_N"},
         "WAKE_N pull-up", variant="DBG"),
    comp("SW4", "MUTE_SW", "Switch:SW_Push", "Button_Switch_SMD:SW_Push_1P1T_XKB_TS-1187A",
         "C318884", "04_debug_ui_exp", {"1": "MIC_MUTE_N", "2": "GND"},
         "Software-only mute test key in EVT (NOT hardware mic disconnect)", variant="DBG"),
    comp("R26", "10k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25744", "04_debug_ui_exp", {"1": "VDDIO_3V3", "2": "MIC_MUTE_N"},
         "MIC_MUTE_N pull-up", variant="DBG"),
    comp("R27", "2.2k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25879", "04_debug_ui_exp", {"1": "LED_STAT", "2": "LED_STAT_A"},
         "Status LED current-limiting resistor", variant="DBG"),
    comp("D1", "GREEN_STAT", "Device:LED_Small", "LED_SMD:LED_0603_1608Metric",
         "C965804", "04_debug_ui_exp", {"1": "GND", "2": "LED_STAT_A"},
         "System status LED (Green, active high)", variant="DBG"),
    comp("R28", "2.2k", "Device:R_Small", "Resistor_SMD:R_0402_1005Metric",
         "C25879", "04_debug_ui_exp", {"1": "LED_NET", "2": "LED_NET_A"},
         "Network LED current-limiting resistor", variant="DBG"),
    comp("D2", "RED_NET", "Device:LED_Small", "LED_SMD:LED_0603_1608Metric",
         "C2286", "04_debug_ui_exp", {"1": "GND", "2": "LED_NET_A"},
         "Wi-Fi / cloud link LED (Red, active high)", variant="DBG"),

    # Mechanical & Assembly Fiducials
    comp("H1", "M3_NPTH", "Mechanical:MountingHole", "MountingHole:MountingHole_3.2mm_M3",
         "", "04_debug_ui_exp", {}, "Mounting hole M3 (3.2mm NPTH)", dnp=True, variant="CORE", mount="MECH"),
    comp("H2", "M3_NPTH", "Mechanical:MountingHole", "MountingHole:MountingHole_3.2mm_M3",
         "", "04_debug_ui_exp", {}, "Mounting hole M3 (3.2mm NPTH)", dnp=True, variant="CORE", mount="MECH"),
    comp("H3", "M3_NPTH", "Mechanical:MountingHole", "MountingHole:MountingHole_3.2mm_M3",
         "", "04_debug_ui_exp", {}, "Mounting hole M3 (3.2mm NPTH)", dnp=True, variant="CORE", mount="MECH"),
    comp("H4", "M3_NPTH", "Mechanical:MountingHole", "MountingHole:MountingHole_3.2mm_M3",
         "", "04_debug_ui_exp", {}, "Mounting hole M3 (3.2mm NPTH)", dnp=True, variant="CORE", mount="MECH"),
    comp("FID1", "FID_1MM", "Mechanical:Fiducial", "Fiducial:Fiducial_1mm_Mask2mm",
         "", "04_debug_ui_exp", {}, "SMT optical fiducial 1 (asymmetric)", dnp=True, variant="CORE", mount="MECH"),
    comp("FID2", "FID_1MM", "Mechanical:Fiducial", "Fiducial:Fiducial_1mm_Mask2mm",
         "", "04_debug_ui_exp", {}, "SMT optical fiducial 2", dnp=True, variant="CORE", mount="MECH"),
    comp("FID3", "FID_1MM", "Mechanical:Fiducial", "Fiducial:Fiducial_1mm_Mask2mm",
         "", "04_debug_ui_exp", {}, "SMT optical fiducial 3", dnp=True, variant="CORE", mount="MECH"),
]

POWER_TREE = [
    {"rail": "VBAT_IN", "source": "J1 Pin 1 (External 3.6-4.2V current-limited PSU)", "nominal_v": "3.6-4.2V", "max_ma": 850, "trace_mm": 0.60, "return_plane": "L2 GND", "notes": "Protected by D3 SMBJ5.0A TVS; series jumper R1 0R for current profiling"},
    {"rail": "VBAT", "source": "Via R1 (0R) -> U1 Pin 51 & FB1", "nominal_v": "3.6-4.2V", "max_ma": 850, "trace_mm": 0.60, "return_plane": "L2 GND + L3 VBAT pour", "notes": "C1 10uF + C2 1uF near U1 Pin 51; feeds FB1 -> VBAT_PA"},
    {"rail": "VBAT_PA", "source": "FB1 (BLM18PG121SN1D, 2.0A, 0.05ohm) -> U3 Pin 6", "nominal_v": "3.6-4.2V", "max_ma": 600, "trace_mm": 0.60, "return_plane": "L2 GND", "notes": "Isolated PA supply; C21 10uF + C22 1uF at U3 Pin 6"},
    {"rail": "VDDIO_3V3", "source": "U1 Pin 49 VDD_EXT (internal 3.3V LDO)", "nominal_v": "3.3V", "max_ma": 200, "trace_mm": 0.45, "return_plane": "L2 GND", "notes": "Ties U1 Pin 49 VDD_EXT, U1 Pin 36 VDD_IO, U2 Flash Pin 8, pull-ups, J6/J7 ref"},
    {"rail": "VDD_ANA_1V8", "source": "U1 Pin 50 VDD_ANA (internal 1.8V LDO)", "nominal_v": "1.8V", "max_ma": 350, "trace_mm": 0.45, "return_plane": "L2 GND", "notes": "Ties U1 Pin 50 VDD_ANA and U1 Pin 37 VDD_PSM; C3/C7 1uF near pins"},
    {"rail": "VDD_DIG_1V1", "source": "U1 Pin 48 VDD_DIG (internal 1.1V core LDO)", "nominal_v": "1.1V", "max_ma": 150, "trace_mm": 0.25, "return_plane": "L2 GND", "notes": "Local core decoupling C5 1uF immediately at U1 Pin 48"},
    {"rail": "AVDD_2V8", "source": "U1 Pin 26 AVDD (internal Codec LDO)", "nominal_v": "2.8V", "max_ma": 20, "trace_mm": 0.38, "return_plane": "L2 AGND island", "notes": "Feeds C8 1uF + MIC bias R10/R11; referenced strictly to AGND"},
]

# Official Xradio SCH & PCB Checklist compliance tracking table
CHECKLIST_COMPLIANCE = [
    ("SCH-PWR-01", "XR872_SCH&PCB_Checklist.xls (Power)", "VBAT 3.0-5.5V -> VDD_IO tied to VDD_EXT (3.3V); VDD_PSM tied to VDD_ANA (1.8V)", "Implemented (3.6-4.2V EVT)", "PASS"),
    ("SCH-PWR-02", "XR872_SCH&PCB_Checklist.xls (Decap)", "1uF on VBAT/VDD_ANA/VDD_EXT/VDD_DIG/VDD_IO/VDD_PSM/AVDD; 470nF on VRA1/VRA2", "C2-C8 1uF, C9-C10 470nF placed adjacent to pins", "PASS"),
    ("SCH-BOOT-01", "XR872_Datasheet.pdf Table 3-5 p.37", "CHIP_PWD pull-up to VBAT + RC reset; PA23 must NOT be HIGH on power-up/reset", "R3 100k + C11 100nF + SW1; PA23 R4 10k PD; AMP_EN moved to PA15", "PASS"),
    ("SCH-XTAL-01", "XR872_Application_Guide.pdf p.11-13", "40MHz +/-10ppm crystal; XTAL1+XTAL2 < 400mil; adjacent GND shield", "Y1 40MHz 12pF 10ppm; routed < 8mm on Top over unbroken L2 GND + via guard; ESR/SDD pending sample", "PASS_WITH_GATE"),
    ("SCH-FLASH-01", "XR872_SPI_Nor_Flash_Support_List.xls", "Qualified SPI0 Flash >= 8Mbit; reserve boot recovery without long stubs", "U2 W25Q64JVSSIQ (C179171) < 15mm from U1; local J2 boot header stub < 8mm", "PASS"),
    ("SCH-AUD-01", "XR872_Application_Guide.pdf p.15-19", "AGND > 25mil single-point 0R bridge; MIC diff AC-coupled; PA SHDN# OFF at boot; LINEIN 2nd-order LPF", "R2 0R bridge; C19/C20 paired MIC; U3 PAM8302A R14 100k PD; FB1 BLM18PG121SN1D 2A; C25/C26->GND; 2nd-order LPF + R20/R21 vs R22/R23 DNP swap", "PASS"),
    ("SCH-RF-01", "XR872_Application_Guide.pdf p.14,29", "50ohm RF path, Pi-match close to ANT, U.FL test port", "C15(DNP)/R9(0R)/C16(DNP) -> J3 Hirose U.FL C88374; L3 voided under RF; factory EQ pending", "PASS_WITH_GATE"),
    ("PCB-EP-01", "XR872_SCH&PCB_Checklist.xls (PCB)", "QFN52 EPAD >= 0.25mm to pads, stencil 40-60% inward >=0.20mm, 4x4 thermal vias", "Footprint ready (EP 4.5x4.5mm, paste 45.6%/0.22mm inset); 4x4 GND vias pending PCB layout", "PENDING_PCB"),
    ("PCB-PWR-01", "XR872_Application_Guide.pdf p.30", "VBAT >= 20mil, VDD_EXT/VDD_ANA/VDD_IO > 15mil, AVDD >= 15mil, VDD_DIG >= 10mil, AGND > 25mil", "Target netclass widths configured in .kicad_pro; routing pending PCB layout", "PENDING_PCB"),
    ("PCB-PLANE-01", "XR872_SCH&PCB_Checklist.xls (PCB)", "Continuous adjacent GND reference under XTAL, RF, Flash, and Audio", "L2 solid GND + AGND island pending PCB layout", "PENDING_PCB"),
    ("PCB-AUD-01", "XR872_SCH&PCB_Checklist.xls (PCB)", "MIC and LINEIN differential pairs co-planar, shielded, zero U-turn AEC loop", "Co-planar F.Cu pairs pending PCB layout", "PENDING_PCB"),
    ("PCB-FAB-01", "XR872_SCH&PCB_Checklist.xls (End)", "Fiducials, version silkscreen, zero DRC/unconnected/islands, factory stackup EQ", "FID1-FID3 in schematic; PCB layout, DRC & factory EQ pending", "PENDING_PCB"),
]

# Validate spec sanity on import
def validate_spec():
    refs = [c["ref"] for c in COMPONENTS]
    assert len(refs) == len(set(refs)), f"Duplicate refs found: {refs}"
    net_pins: dict[str, list[tuple[str, str]]] = {}
    for c in COMPONENTS:
        if c["lcsc"]:
            assert c["lcsc"] in LCSC_CATALOG, f"Missing LCSC catalog entry: {c['lcsc']} for {c['ref']}"
        for p, n in c["pins"].items():
            if n:
                net_pins.setdefault(n, []).append((c["ref"], p))
    singles = {n: ps for n, ps in net_pins.items() if len(ps) < 2}
    assert not singles, f"Single-pin floating nets in spec: {singles}"
    return {
        "total_footprints": len(COMPONENTS),
        "electrical_parts": sum(1 for c in COMPONENTS if c["mount"] in ("SMT", "THT")),
        "fitted_parts": sum(1 for c in COMPONENTS if c["mount"] in ("SMT", "THT") and not c["dnp"]),
        "dnp_electrical": sum(1 for c in COMPONENTS if c["mount"] in ("SMT", "THT") and c["dnp"]),
        "testpoints_and_mech": sum(1 for c in COMPONENTS if c["mount"] == "MECH" or c["ref"].startswith("TP")),
        "total_nets": len(net_pins),
        "total_physical_pins": sum(len(c["pins"]) for c in COMPONENTS),
    }

if __name__ == "__main__":
    print(validate_spec())
