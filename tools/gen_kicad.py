#!/usr/bin/env python3
"""Generates the KiCad 7 project of the ESP32 CAN/LIN adapter (hardware/kicad/).

Classic ESP32-DevKitC (38 pins, CP2102) + TJA1051 CAN module + TJA1020 "TTL UART to LIN" module.
Pins as in include/config.h (esp32dev block). Every module pin gets a short wire and a net label,
so the drawing stays readable; the connections are made by the label names.

    python3 tools/gen_kicad.py        # rewrites hardware/kicad/*
"""

import re
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "hardware" / "kicad"
NAME = "esp32_can_lin_adapter"
KLIB = Path("/usr/share/kicad/symbols")
LOCAL_LIB = "canlin_modules"
G = 2.54


def uid():
    return str(uuid.uuid4())


def fmt(v):
    s = f"{v:.4f}".rstrip("0").rstrip(".")
    return "0" if s == "-0" else s


# ---------------------------------------------------------------------------- library symbols

def extract_symbol(lib_file, name):
    text = (KLIB / lib_file).read_text()
    start = text.index(f'\n  (symbol "{name}"') + 1
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
    raise ValueError(name)


PIN_RE = re.compile(r'\(pin (\w+) \w+\s*\(at ([-\d.]+) ([-\d.]+) (\d+)\)\s*\(length ([-\d.]+)\).*?'
                    r'\(number "([^"]+)"', re.S)


def pins_of(block):
    return {m[5]: (float(m[1]), float(m[2]), int(m[3])) for m in PIN_RE.findall(block)}


def module_symbol(name, ref, value, left, right, width, descr):
    """Rectangle with passive pins: left/right = [(number, name)], top to bottom."""
    rows = max(len(left), len(right))
    h = (rows + 1) * G
    top = h / 2
    out = [f'  (symbol "{name}" (pin_names (offset 1.016)) (in_bom yes) (on_board yes)',
           f'    (property "Reference" "{ref}" (at 0 {fmt(top + 1.27)} 0) (effects (font (size 1.27 1.27))))',
           f'    (property "Value" "{value}" (at 0 {fmt(-top - 1.27)} 0) (effects (font (size 1.27 1.27))))',
           '    (property "Footprint" "" (at 0 0 0) (effects (font (size 1.27 1.27)) hide))',
           '    (property "Datasheet" "" (at 0 0 0) (effects (font (size 1.27 1.27)) hide))',
           f'    (property "ki_description" "{descr}" (at 0 0 0) (effects (font (size 1.27 1.27)) hide))',
           f'    (symbol "{name}_0_1"',
           f'      (rectangle (start {fmt(-width / 2)} {fmt(top)}) (end {fmt(width / 2)} {fmt(-top)})'
           ' (stroke (width 0.254) (type default)) (fill (type background)))',
           '    )',
           f'    (symbol "{name}_1_1"']
    for side, pins in (("L", left), ("R", right)):
        for i, pin in enumerate(pins):
            if pin is None:
                continue
            num, pname = pin
            y = top - G * (i + 1)
            x = -width / 2 - G if side == "L" else width / 2 + G
            ang = 0 if side == "L" else 180
            out.append(f'      (pin passive line (at {fmt(x)} {fmt(y)} {ang}) (length 2.54)'
                       f' (name "{pname}" (effects (font (size 1.27 1.27))))'
                       f' (number "{num}" (effects (font (size 1.27 1.27)))))')
    out += ['    )', '  )']
    return "\n".join(out)


ESP32_LEFT = [("1", "3V3"), ("2", "EN"), ("3", "SENSOR_VP/IO36"), ("4", "SENSOR_VN/IO39"),
              ("5", "IO34"), ("6", "IO35"), ("7", "IO32"), ("8", "IO33"), ("9", "IO25"),
              ("10", "IO26"), ("11", "IO27"), ("12", "IO14"), ("13", "IO12"), ("14", "GND"),
              ("15", "IO13"), ("16", "SD2/IO9"), ("17", "SD3/IO10"), ("18", "CMD/IO11"), ("19", "5V")]
ESP32_RIGHT = [("20", "GND"), ("21", "IO23"), ("22", "IO22"), ("23", "TXD0/IO1"), ("24", "RXD0/IO3"),
               ("25", "IO21"), ("26", "GND"), ("27", "IO19"), ("28", "IO18"), ("29", "IO5"),
               ("30", "IO17"), ("31", "IO16"), ("32", "IO4"), ("33", "IO0"), ("34", "IO2"),
               ("35", "IO15"), ("36", "SD1/IO8"), ("37", "SD0/IO7"), ("38", "CLK/IO6")]
CAN_LEFT = [("1", "VCC"), ("2", "GND"), ("3", "CTX"), ("4", "CRX"), ("7", "S"), ("8", "NC")]
CAN_RIGHT = [("5", "CANH"), ("6", "CANL")]
# Gutol "TTL UART zu LIN" (TJA1020): TX/RX are named from the module's side:
# TX = data out of the module (transceiver RXD), RX = data into the module (transceiver TXD).
# MCU side on the left, bus side on the right (it faces the DE9), rows ordered for crossing-free wires.
LIN_LEFT = [("2", "SLP"), ("1", "TX"), ("3", "RX"), ("4", "GND")]
LIN_RIGHT = [("5", "VIN"), ("7", "LIN"), ("6", "INH"), ("8", "GND")]

LOCAL_SYMBOLS = {
    "ESP32-DevKitC": module_symbol("ESP32-DevKitC", "U", "ESP32-DevKitC", ESP32_LEFT, ESP32_RIGHT, 30.48,
                                   "ESP32-DevKitC V4, 38 pins (J2 = 1..19, J3 = 20..38), CP2102"),
    "TJA1051_Module": module_symbol("TJA1051_Module", "U", "TJA1051_Module", CAN_LEFT, CAN_RIGHT, 15.24,
                                    "TJA1051 CAN transceiver module, header VCC GND CTX CRX CANH CANL S NC"),
    "TJA1020_LIN_Module": module_symbol("TJA1020_LIN_Module", "U", "TJA1020_LIN_Module", LIN_LEFT, LIN_RIGHT,
                                        15.24, "TTL UART to LIN module (TJA1020), screw terminals"),
}

LIB_SYMBOLS = {  # lib_id -> (file, name)
    "Device:R": ("Device.kicad_sym", "R"),
    "Connector:DE9_Plug": ("Connector.kicad_sym", "DE9_Plug"),
    "power:GND": ("power.kicad_sym", "GND"),
    "power:+3V3": ("power.kicad_sym", "+3V3"),
    "power:+5V": ("power.kicad_sym", "+5V"),
    "power:+12V": ("power.kicad_sym", "+12V"),
    "power:PWR_FLAG": ("power.kicad_sym", "PWR_FLAG"),
}

blocks, pinmap = {}, {}
for lib_id, (f, n) in LIB_SYMBOLS.items():
    b = extract_symbol(f, n)
    pinmap[lib_id] = pins_of(b)
    blocks[lib_id] = b.replace(f'(symbol "{n}"', f'(symbol "{lib_id}"', 1)
for n, b in LOCAL_SYMBOLS.items():
    lib_id = f"{LOCAL_LIB}:{n}"
    pinmap[lib_id] = pins_of(b)
    blocks[lib_id] = b.replace(f'(symbol "{n}"', f'(symbol "{lib_id}"', 1)

# ---------------------------------------------------------------------------- schematic items

ROOT_UUID = uid()
items = []
pwr_count = [0]


def place(lib_id, ref, value, x, y, footprint="", fields=None, show_value=True, rot=0,
          ref_off=(0, -6.35), val_off=(0, 6.35)):
    pins = pinmap[lib_id]
    is_pwr = lib_id.startswith("power:")
    props = [("Reference", ref, (x + ref_off[0], y + ref_off[1]), is_pwr),
             ("Value", value, (x + val_off[0], y + val_off[1]), not show_value),
             ("Footprint", footprint, (x, y), True), ("Datasheet", "", (x, y), True)]
    for k, v in (fields or {}).items():
        props.append((k, v, (x, y), True))
    s = [f'  (symbol (lib_id "{lib_id}") (at {fmt(x)} {fmt(y)} {rot}) (unit 1)'
         f' (in_bom {"no" if is_pwr else "yes"}) (on_board yes) (dnp no) (uuid {uid()})']
    fang = 90 if rot in (90, 270) else 0  # keep field text horizontal on turned symbols
    for k, v, (px, py), hide in props:
        s.append(f'    (property "{k}" "{v}" (at {fmt(px)} {fmt(py)} {fang})'
                 f' (effects (font (size 1.27 1.27)){" hide" if hide else ""}))')
    for num in pins:
        s.append(f'    (pin "{num}" (uuid {uid()}))')
    s.append(f'    (instances (project "{NAME}" (path "/{ROOT_UUID}" (reference "{ref}") (unit 1))))')
    s.append('  )')
    items.append("\n".join(s))
    return pins


def pin_end(lib_id, sx, sy, num):
    px, py, ang = pinmap[lib_id][num]
    return sx + px, sy - py, ang


OUTWARD = {0: (-1, 0), 180: (1, 0), 90: (0, 1), 270: (0, -1)}  # schematic direction away from body


def wire(x1, y1, x2, y2):
    items.append(f'  (wire (pts (xy {fmt(x1)} {fmt(y1)}) (xy {fmt(x2)} {fmt(y2)}))'
                 f' (stroke (width 0) (type default)) (uuid {uid()}))')


def label(text, x, y, dx, dy):
    ang, just = {(-1, 0): (180, "right"), (1, 0): (0, "left"),
                 (0, -1): (90, "left"), (0, 1): (270, "right")}[(dx, dy)]
    items.append(f'  (label "{text}" (at {fmt(x)} {fmt(y)} {ang}) (fields_autoplaced)'
                 f' (effects (font (size 1.27 1.27)) (justify {just} bottom)) (uuid {uid()}))')


def power(kind, x, y, rot=0, val_off=(0, 6.35)):
    pwr_count[0] += 1
    place(f"power:{kind}", f"#PWR{pwr_count[0]:02d}", kind, x, y, rot=rot, val_off=val_off)


def flag(x, y):
    pwr_count[0] += 1
    place("power:PWR_FLAG", f"#FLG{pwr_count[0]:02d}", "PWR_FLAG", x, y, show_value=False)


def no_connect(x, y):
    items.append(f'  (no_connect (at {fmt(x)} {fmt(y)}) (uuid {uid()}))')


POWER_NETS = {"GND", "+3V3", "+5V", "+12V"}


def connect(lib_id, sx, sy, num, net, stub=5.08):
    """Short wire from the pin outwards, ending in a net label or a power symbol (net=None: no-connect)."""
    x, y, ang = pin_end(lib_id, sx, sy, num)
    if net is None:
        no_connect(x, y)
        return
    dx, dy = OUTWARD[ang]
    ex, ey = x + dx * stub, y + dy * stub
    wire(x, y, ex, ey)
    if net in POWER_NETS:
        # power symbol turned to point away from the body (GND points down, supplies up when rot = 0)
        if net == "GND":
            rot = {(1, 0): 90, (-1, 0): 270, (0, 1): 0, (0, -1): 180}[(dx, dy)]
        else:
            rot = {(1, 0): 270, (-1, 0): 90, (0, 1): 180, (0, -1): 0}[(dx, dy)]
        power(net, ex, ey, rot, val_off=(dx * 7.62, dy * 5.08 - (1.27 if dx else 0)))
    else:
        label(net, ex, ey, dx, dy)
    return ex, ey


def text(t, x, y, size=1.27):
    t = t.replace('"', '\\"')
    items.append(f'  (text "{t}" (at {fmt(x)} {fmt(y)} 0)'
                 f' (effects (font (size {size} {size})) (justify left bottom)) (uuid {uid()}))')


def junction(x, y):
    items.append(f'  (junction (at {fmt(x)} {fmt(y)}) (diameter 0) (color 0 0 0 0) (uuid {uid()}))')


def path(*pts):
    """Wire through the points (Manhattan segments)."""
    for (x1, y1), (x2, y2) in zip(pts, pts[1:]):
        wire(x1, y1, x2, y2)


def netname(name, x, y):
    """Net label sitting on a horizontal wire (only names the net, the wire connects)."""
    items.append(f'  (label "{name}" (at {fmt(x)} {fmt(y)} 0) (fields_autoplaced)'
                 f' (effects (font (size 1.27 1.27)) (justify left bottom)) (uuid {uid()}))')


def at(lib_id, sx, sy, num):
    x, y, _ = pin_end(lib_id, sx, sy, num)
    return x, y


GND_ROT = {"down": 0, "right": 90, "up": 180, "left": 270}
SUP_ROT = {"up": 0, "left": 90, "down": 180, "right": 270}
VAL_OFF = {"down": (0, 5.08), "up": (0, -5.08), "left": (-7.62, -1.27), "right": (7.62, -1.27)}


def pwr(net, x, y, direction):
    rot = (GND_ROT if net == "GND" else SUP_ROT)[direction]
    power(net, x, y, rot, val_off=VAL_OFF[direction])


def stub_pwr(lib_id, sx, sy, num, net, direction, length=5.08):
    x, y = at(lib_id, sx, sy, num)
    px, py = x + (-length if lib_id and pinmap[lib_id][num][2] == 0 else length), y
    wire(x, y, px, py)
    pwr(net, px, py, direction)


# ---- ESP32-DevKitC in the middle
ESP = f"{LOCAL_LIB}:ESP32-DevKitC"
ex0, ey0 = 127.0, 101.6
place(ESP, "U1", "ESP32-DevKitC (CP2102)", ex0, ey0, ref_off=(0, -27.94), val_off=(0, 27.94),
      fields={"Description": "Classic ESP32 DevKit, firmware env esp32dev"})
used = {"1", "9", "10", "11", "14", "19", "20", "22", "25", "26"}
for num, _ in ESP32_LEFT + ESP32_RIGHT:
    if num not in used:
        no_connect(*at(ESP, ex0, ey0, num))
stub_pwr(ESP, ex0, ey0, "14", "GND", "left")
stub_pwr(ESP, ex0, ey0, "19", "+5V", "left")
stub_pwr(ESP, ex0, ey0, "20", "GND", "right")
stub_pwr(ESP, ex0, ey0, "26", "GND", "right")

# ---- CAN: TJA1051 module right of the ESP32, CTX level with IO21
CAN = f"{LOCAL_LIB}:TJA1051_Module"
cx0, cy0 = 208.28, 92.71
place(CAN, "U2", "TJA1051 CAN module", cx0, cy0, ref_off=(0, -11.43), val_off=(0, 11.43),
      footprint="Connector_PinHeader_2.54mm:PinHeader_1x08_P2.54mm_Vertical")
stub_pwr(CAN, cx0, cy0, "1", "+5V", "up")
stub_pwr(CAN, cx0, cy0, "2", "GND", "left")
stub_pwr(CAN, cx0, cy0, "7", "GND", "down")
no_connect(*at(CAN, cx0, cy0, "8"))

io21, ctx = at(ESP, ex0, ey0, "25"), at(CAN, cx0, cy0, "3")
path(io21, ctx)
netname("CAN_TX", io21[0] + 2.54, io21[1])

# CRX (5 V) -> R2 2k2 -> node -> IO22, R3 3k3 from the node to GND: about 3.0 V at the ESP32
R = "Device:R"
RFP = "Resistor_THT:R_Axial_DIN0207_L6.3mm_D2.5mm_P7.62mm_Horizontal"
io22, crx = at(ESP, ex0, ey0, "22"), at(CAN, cx0, cy0, "4")
nx, ny = 175.26, crx[1]
r2x = 186.69
place(R, "R2", "2k2", r2x, ny, footprint=RFP, rot=90, ref_off=(-1.27, 3.3), val_off=(-1.27, 5.6))
path(crx, (r2x + 3.81, ny))
path((r2x - 3.81, ny), (nx, ny))
path(io22, (nx, io22[1]), (nx, ny))
netname("CAN_RX", io22[0] + 2.54, io22[1])
r3y = ny + 3.81
place(R, "R3", "3k3", nx, r3y, footprint=RFP, ref_off=(3.81, -1.27), val_off=(3.81, 1.27))
junction(nx, ny)
pwr("GND", nx, r3y + 3.81, "down")

# DE9 male, pinout as PEAK PCAN-USB Pro FD (CAN per CiA 303-1 plus LIN):
# 1 +5V (optional, not used), 2 CAN_L, 3 CAN-GND, 4 LIN, 5 LIN-GND, 6 LIN-GND, 7 CAN_H, 8 n.c., 9 Vbat-LIN
DSUB = "Connector:DE9_Plug"
jx0, jy0 = 246.38, 68.58
place(DSUB, "J1", "CAN + LIN (DE9 male, as PCAN-USB Pro)", jx0, jy0, ref_off=(2.54, -15.24),
      val_off=(2.54, -19.05),
      footprint="Connector_Dsub:DSUB-9_Male_Horizontal_P2.77x2.84mm_EdgePinOffset9.90mm_Housed_MountingHolesOffset11.32mm")
no_connect(*at(DSUB, jx0, jy0, "1"))
no_connect(*at(DSUB, jx0, jy0, "8"))
stub_pwr(DSUB, jx0, jy0, "3", "GND", "left")
stub_pwr(DSUB, jx0, jy0, "5", "GND", "left")
stub_pwr(DSUB, jx0, jy0, "6", "GND", "down")
canh, canl = at(CAN, cx0, cy0, "5"), at(CAN, cx0, cy0, "6")
jh, jl = at(DSUB, jx0, jy0, "7"), at(DSUB, jx0, jy0, "2")
path(canh, (226.06, canh[1]), (226.06, jh[1]), jh)
path(canl, (228.6, canl[1]), (228.6, jl[1]), jl)
netname("CANH", canh[0] + 1.27, canh[1])
netname("CANL", canl[0] + 1.27, canl[1])

# ---- LIN: TJA1020 module above the CAN module, bus side straight to DE9 pins 9 and 4
LIN = f"{LOCAL_LIB}:TJA1020_LIN_Module"
lx0, ly0 = 208.28, 64.77
place(LIN, "U3", "TJA1020 LIN module", lx0, ly0, ref_off=(0, -8.89), val_off=(0, 8.89))
vin, lbus = at(LIN, lx0, ly0, "5"), at(LIN, lx0, ly0, "7")
path(vin, at(DSUB, jx0, jy0, "9"))
path(lbus, at(DSUB, jx0, jy0, "4"))
netname("VBAT_LIN", vin[0] + 1.27, vin[1])
netname("LIN_BUS", lbus[0] + 1.27, lbus[1])
no_connect(*at(LIN, lx0, ly0, "6"))
stub_pwr(LIN, lx0, ly0, "8", "GND", "down")
stub_pwr(LIN, lx0, ly0, "4", "GND", "down")

# MCU side: from the left header of the ESP32 around its top edge (nested, no crossings)
io25, io26, io27 = (at(ESP, ex0, ey0, n) for n in ("9", "10", "11"))
lrx, ltx, lslp = (at(LIN, lx0, ly0, n) for n in ("3", "1", "2"))
r1x = 104.14
path(io25, (96.52, io25[1]), (96.52, lrx[1]), lrx)
path(io26, (r1x, io26[1]))  # split at the R1 junction
path((r1x, io26[1]), (93.98, io26[1]), (93.98, ltx[1]), ltx)
path(io27, (91.44, io27[1]), (91.44, lslp[1]), lslp)
netname("LIN_TX", 132.08, lrx[1])
netname("LIN_RX", 132.08, ltx[1])
netname("LIN_SLP", 132.08, lslp[1])

# R1 4k7: pull-up of the open-drain RXD to the 3V3 pin of the DevKit
v33 = at(ESP, ex0, ey0, "1")
place(R, "R1", "4k7 (optional)", r1x, 87.63, footprint=RFP, ref_off=(-22.86, -1.27), val_off=(-22.86, 1.27))
path((r1x, 83.82), (r1x, v33[1]), v33)
pwr("+3V3", r1x, v33[1], "up")
path((r1x, 91.44), (r1x, io26[1]))
junction(r1x, io26[1])

# ---- power flags (supplies come from USB through the DevKit; Vbat-LIN comes in on DE9 pin 9)
for net, x in (("+5V", 170.18), ("+3V3", 180.34), ("GND", 190.5)):
    y = 134.62
    flag(x, y)
    power(net, x, y, 0 if net == "GND" else 180, val_off=(0, 6.35))

# ---- notes
text("ESP32 CAN/LIN adapter - classic ESP32-DevKitC, pins from include/config.h (esp32dev)", 15.24, 15.24, 2)
notes = [
    "CAN: TJA1051 needs VCC = 5 V (DevKit 5V pin = USB). Its RXD swings to VCC,",
    "so R2/R3 divide CRX to ~3.0 V for GPIO22. CTX accepts 3.3 V (VIH 2 V).",
    "S = GND: normal mode. Remove the 120 R on the module if the bus is already terminated.",
    "LIN: module TX = data from the bus (to GPIO26), module RX = data to the bus (from GPIO25).",
    "TJA1020 RXD is open drain. R1 is optional: the firmware enables the internal pull-up of GPIO26",
    "(~45k, enough for LIN). 4k7 gives faster edges and less noise on the wires to the module.",
    "Before connecting, measure module TX against GND with 12 V on Vbat: ~3.3 V -> pull-up on the",
    "module, R1 not needed; more than 3.6 V -> remove the pull-up on the module.",
    "Master pull-up 1k + diode: on the module (check), leave it out when only listening.",
    "SLP high (GPIO27) = normal mode. INH not used.",
    "J1 as PEAK PCAN-USB Pro FD: 2 CAN_L, 7 CAN_H, 3 CAN-GND, 4 LIN, 5/6 LIN-GND,",
    "9 Vbat-LIN (8-18 V, supplies the LIN module), 1 (+5V at PEAK) and 8 not connected.",
    "CAN-GND and LIN-GND are the same ground here (no galvanic isolation, unlike the PCAN).",
]
text("Notes", 15.24, 135.89, 1.8)
for i, n in enumerate(notes):
    text(n, 15.24, 140.97 + i * 3.81)
text("Power flags", 167.64, 124.46)


# ---------------------------------------------------------------------------- write files

def sch():
    return "\n".join([
        '(kicad_sch (version 20230121) (generator eeschema)',
        f'  (uuid {ROOT_UUID})',
        '  (paper "A4")',
        '  (title_block (title "ESP32 CAN/LIN Adapter") (date "2026-12-17") (rev "0.1")'
        ' (comment 1 "Classic ESP32-DevKitC + TJA1051 CAN module + TJA1020 LIN module")'
        ' (comment 2 "CAN and LIN on one DE9, pinout as PEAK PCAN-USB Pro FD"))',
        '  (lib_symbols',
        *[blocks[k] for k in blocks],
        '  )',
        *items,
        '  (sheet_instances (path "/" (page "1")))',
        ')',
        ""])


def local_lib():
    return "\n".join(['(kicad_symbol_lib (version 20220914) (generator gen_kicad)',
                      *LOCAL_SYMBOLS.values(), ')', ""])


OUT.mkdir(parents=True, exist_ok=True)
(OUT / f"{NAME}.kicad_sch").write_text(sch())
(OUT / f"{LOCAL_LIB}.kicad_sym").write_text(local_lib())
(OUT / "sym-lib-table").write_text(
    '(sym_lib_table\n  (lib (name "canlin_modules")(type "KiCad")(uri "${KIPRJMOD}/canlin_modules.kicad_sym")'
    '(options "")(descr "Modules of the ESP32 CAN/LIN adapter"))\n)\n')
pro = OUT / f"{NAME}.kicad_pro"
if not pro.exists():
    pro.write_text('{\n  "meta": {\n    "filename": "%s.kicad_pro",\n    "version": 1\n  }\n}\n' % NAME)
print("written to", OUT)
