#!/usr/bin/env python3
"""Generates npl_adapter_wiring.svg (hand-laid-out coordinates) and renders the PNG."""
from xml.sax.saxutils import escape
import cairosvg

W, H = 1200, 1330
FONT = "DejaVu Sans, Verdana, sans-serif"
C = dict(D0="#2563eb", D1="#0ea5e9", D2="#7c3aed", D3="#db2777", TR="#059669", TH="#ca8a04",
         V5="#dc2626", V33="#ea580c", GND="#111827", NC="#94a3b8")
o = []
def add(s): o.append(s)
def T(x, y, s, size=12, w="normal", fill="#0f172a", a="start", extra=""):
    add(f'<text x="{x}" y="{y}" font-size="{size}" font-weight="{w}" fill="{fill}" text-anchor="{a}" {extra}>{escape(s)}</text>')
def R(x, y, w, h, fill="none", stroke="none", sw=1, rx=0, extra=""):
    add(f'<rect x="{x}" y="{y}" width="{w}" height="{h}" rx="{rx}" fill="{fill}" stroke="{stroke}" stroke-width="{sw}" {extra}/>')
def wire(d, col, sw=3.6):
    add(f'<path d="{d}" fill="none" stroke="#fff" stroke-width="{sw+3.4}" stroke-linecap="round" stroke-linejoin="round"/>')
    add(f'<path d="{d}" fill="none" stroke="{col}" stroke-width="{sw}" stroke-linecap="round" stroke-linejoin="round"/>')

add(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}" font-family="{FONT}">')
R(0, 0, W, H, "#ffffff")
# ---------- title ----------
R(0, 0, W, 60, "#0f172a")
T(30, 39, "Neo-Pool-MD Link Adapter - Wiring", 25, "bold", "#ffffff")
T(1170, 26, "Raspberry Pi Pico 2 W  <->  8-channel BSS138 level shifter  <->  Sega Mega Drive controller port (DB9)", 11.5, "normal", "#cbd5e1", "end")
T(1170, 44, "Use CONTROLLER PORT 2 on the console  |  plug in with the console switched OFF", 11.5, "bold", "#fde68a", "end")

# ---------- geometry ----------
SX0, SX1 = 430, 640            # shifter body edges
SY = lambda i: 190 + 38 * i    # shifter pin rows i=0 (supply) .. 9 (GND)
PX0, PX1 = 836, 1024           # pico body edges
PY = lambda k: 140 + 22 * (k - 1)   # left pin k (1..20); right pin 40-j+... see below
def pico_right_y(pin): return 140 + 22 * (40 - pin)

# ---------- column headers ----------
T(30, 150, "FROM THE CONSOLE  (5 V side)", 11, "bold", "#b91c1c")
T(30, 165, "wire ends of your extension lead", 10.5, "normal", "#64748b")
T(535, 138, "8-CHANNEL BSS138 LEVEL SHIFTER", 11.5, "bold", "#0f172a", "middle")
T(535, 153, "HV = 5 V side   |   LV = 3.3 V side", 10.5, "normal", "#64748b", "middle")

# ---------- wires (drawn first, pins on top) ----------
sig = [(1, "D0", "D0", 4, "GP2"), (2, "D1", "D1", 5, "GP3"), (3, "D2", "D2", 6, "GP4"),
       (4, "D3", "D3", 7, "GP5"), (9, "TR", "TR", 9, "GP6"), (7, "TH", "TH", 10, "GP7")]
for i, (db, nm, key, pp, gp) in enumerate(sig):
    y = SY(i + 1)
    wire(f"M240,{y} H{SX0}", C[key])                       # lead -> HV
    xj = 665 + 22 * i
    wire(f"M{SX1},{y} H{xj} V{PY(pp)} H{PX0}", C[key])     # LV -> Pico
    T(808, PY(pp) - 4, nm, 10, "bold", C[key], "middle")
wire(f"M240,{SY(0)} H{SX0}", C["V5"], 4.4)                  # +5V -> HV supply
wire(f"M240,{SY(9)} H{SX0}", C["GND"], 4.4)                 # GND -> HV-side GND
# 3V3 out -> LV supply, over the top, down right-hand lane to pin 36
wire(f"M{PX1},{pico_right_y(36)} H1150 V84 H655 V{SY(0)} H{SX1}", C["V33"], 4.4)
# LV-side GND -> Pico pin 38 (under the board, up outer lane, hop over the 3V3 lane)
wire(f"M{SX1},{SY(9)} H820 V598 H1175 V{pico_right_y(38)} H1160 A10,10 0 0 0 1140,{pico_right_y(38)} H{PX1}", C["GND"], 4.4)
T(700, 78, "3.3 V from Pico 3V3 (OUT) pin 36  ->  shifter LV supply pin", 10.5, "bold", C["V33"])
T(825, 612, "Pico GND (pin 38)  <->  shifter LV-side GND", 10.5, "bold", "#111827")
T(1163, 400, "GND", 10, "bold", "#111827", "middle", 'transform="rotate(-90 1163 400)"')

# ---------- left chips ----------
def chip(y, l1, l2, col, dashed=False):
    R(30, y - 16, 210, 32, "#f8fafc", col, 1.5, 6, 'stroke-dasharray="5 4"' if dashed else "")
    R(30, y - 16, 8, 32, col, "none", 0, 3) if not dashed else None
    T(48, y - 2, l1, 12, "bold", "#0f172a" if not dashed else "#64748b")
    T(48, y + 12, l2, 10.5, "normal", "#475569")
chip(SY(0), "DB9 pin 5", "+5 V  (console power)", C["V5"])
for i, (db, nm, key, pp, gp) in enumerate(sig):
    desc = {"D0": "D0  (data 0)", "D1": "D1  (data 1)", "D2": "D2  (data 2)", "D3": "D3  (data 3)",
            "TR": "TR  (console strobe)", "TH": "TH  (our strobe)"}[nm]
    chip(SY(i + 1), f"DB9 pin {db}", desc, C[key])
chip(SY(7) + 19, "DB9 pin 6  (TL)", "NOT USED - leave unwired", C["NC"], True)
chip(SY(9), "DB9 pin 8", "GND", C["GND"])

# ---------- shifter body ----------
R(SX0, SY(0) - 25, SX1 - SX0, SY(9) - SY(0) + 50, "#ffffff", "#0f172a", 2, 10)
R(SX0 + 1, SY(0) - 24, 104, SY(9) - SY(0) + 48, "#fef2f2", "none", 0, 9)
R(SX0 + 105, SY(0) - 24, 104, SY(9) - SY(0) + 48, "#fff7ed", "none", 0, 9)
add(f'<line x1="535" y1="{SY(0)-24}" x2="535" y2="{SY(9)+24}" stroke="#cbd5e1" stroke-dasharray="4 4"/>')
R(SX0, SY(0) - 25, SX1 - SX0, SY(9) - SY(0) + 50, "none", "#0f172a", 2, 10)
def pin(x, y, col="#0f172a"):
    add(f'<circle cx="{x}" cy="{y}" r="5.5" fill="#fbbf24" stroke="{col}" stroke-width="1.6"/>')
for i in range(10):
    y = SY(i)
    pin(SX0, y); pin(SX1, y)
    if i == 0:
        T(SX0 + 12, y + 4, "HV", 12, "bold", "#b91c1c"); T(SX1 - 12, y + 4, "LV", 12, "bold", "#c2410c", "end")
        T(535, y + 4, "SUPPLY", 9.5, "bold", "#94a3b8", "middle")
    elif i == 9:
        T(SX0 + 12, y + 4, "GND", 12, "bold"); T(SX1 - 12, y + 4, "GND", 12, "bold", "#0f172a", "end")
        T(535, y + 4, "common GND", 9.5, "bold", "#94a3b8", "middle")
    else:
        used = i <= 6
        T(SX0 + 12, y + 4, f"HV{i}", 12, "bold", "#0f172a" if used else "#b6bfcc")
        T(SX1 - 12, y + 4, f"LV{i}", 12, "bold", "#0f172a" if used else "#b6bfcc", "end")
        T(535, y + 4, f"CH{i}" if used else f"CH{i} - unused", 9.5 if used else 9, "bold", "#94a3b8" if used else "#b6bfcc", "middle")
T(535, SY(9) + 44, "Pin order differs between boards - go by the printed labels.", 10, "normal", "#64748b", "middle")
T(535, SY(9) + 58, "Each signal uses the SAME channel number on HV and LV.", 10, "bold", "#475569", "middle")

# ---------- Pico ----------
R(PX0, 120, PX1 - PX0, 458, "#15803d", "#14532d", 2.5, 12)
R(PX0 + 3, 123, PX1 - PX0 - 6, 452, "#16a34a", "none", 0, 10)
R(903, 98, 54, 24, "#cbd5e1", "#475569", 1.8, 3)
T(930, 114, "USB", 10, "bold", "#334155", "middle")
T(930, 340, "Raspberry Pi Pico 2 W", 14, "bold", "#ecfdf5", "middle", 'transform="rotate(-90 930 340)" opacity="0.9"')
R(912, 470, 36, 36, "#0f172a", "#334155", 1, 3)
T(930, 492, "RP2350", 7, "bold", "#94a3b8", "middle")
left = {1:"GP0",2:"GP1",3:"GND",4:"GP2",5:"GP3",6:"GP4",7:"GP5",8:"GND",9:"GP6",10:"GP7",11:"GP8",12:"GP9",13:"GND",14:"GP10",15:"GP11",16:"GP12",17:"GP13",18:"GND",19:"GP14",20:"GP15"}
right = {21:"GP16",22:"GP17",23:"GND",24:"GP18",25:"GP19",26:"GP20",27:"GP21",28:"GND",29:"GP22",30:"RUN",31:"GP26",32:"GP27",33:"GND",34:"GP28",35:"ADC_VREF",36:"3V3 (OUT)",37:"3V3_EN",38:"GND",39:"VSYS",40:"VBUS"}
used_left = {pp: (gp, C[key]) for (_, nm, key, pp, gp) in sig}
for k, lab in left.items():
    y = PY(k)
    if k in used_left:
        gp, col = used_left[k]
        R(PX0 + 6, y - 9, 60, 18, col, "none", 0, 4)
        T(PX0 + 12, y + 4, f"{k}", 10.5, "bold", "#fff"); T(PX0 + 36, y + 4, gp, 11.5, "bold", "#fff")
    else:
        T(PX0 + 12, y + 4, f"{k}", 9.5, "normal", "#bbf7d0")
        T(PX0 + 28, y + 4, lab, 10, "normal", "#052e16" if lab == "GND" else "#dcfce7")
    pin(PX0, y, "#14532d")
for k, lab in right.items():
    y = pico_right_y(k)
    if k in (36, 38):
        col = C["V33"] if k == 36 else C["GND"]
        txt = "3V3 OUT" if k == 36 else "GND"
        R(PX1 - 92, y - 9, 86, 18, col, "none", 0, 4)
        T(PX1 - 12, y + 4, f"{k}", 10.5, "bold", "#fff", "end"); T(PX1 - 34, y + 4, txt, 11.5, "bold", "#fff", "end")
    else:
        T(PX1 - 12, y + 4, f"{k}", 9.5, "normal", "#bbf7d0", "end")
        colr = "#fecaca" if lab in ("VBUS", "VSYS") else ("#052e16" if lab == "GND" else "#dcfce7")
        T(PX1 - 28, y + 4, lab, 10, "bold" if lab in ("VBUS", "VSYS") else "normal", colr, "end")
    pin(PX1, y, "#14532d")
# pin 1 marker
T(810, PY(1) + 4, "PIN 1", 11, "bold", "#15803d", "end")
add(f'<path d="M826,{PY(1)} l-0,0" />')
add(f'<polygon points="816,{PY(1)-5} 825,{PY(1)} 816,{PY(1)+5}" fill="#15803d"/>')
T(826, PY(1) + 18, "(USB end = top)", 9.5, "normal", "#64748b", "end")
T(930, 596, "", 9)
# no-5V warnings
T(1090, pico_right_y(40) + 4, "never 5 V here", 9.5, "bold", "#b91c1c", "end") if False else None

# ---------- legend ----------
R(30, 628, 1140, 30, "#f1f5f9", "#e2e8f0", 1, 6)
T(42, 647, "LEGEND", 10.5, "bold", "#475569")
items = [("D0", C["D0"], "D0"), ("D1", C["D1"], "D1"), ("D2", C["D2"], "D2"), ("D3", C["D3"], "D3"),
         ("TR", C["TR"], "TR (console strobe)"), ("TH", C["TH"], "TH (our strobe)"),
         ("5V", C["V5"], "+5 V (console)"), ("33", C["V33"], "3.3 V (Pico)"), ("G", C["GND"], "GND")]
x = 110
for _, col, lab in items:
    add(f'<line x1="{x}" y1="643" x2="{x+22}" y2="643" stroke="{col}" stroke-width="4" stroke-linecap="round"/>')
    T(x + 28, 647, lab, 10.5, "normal", "#0f172a")
    x += 28 + len(lab) * 6.7 + 20
add(f'<line x1="{x}" y1="643" x2="{x+22}" y2="643" stroke="{C["NC"]}" stroke-width="2" stroke-dasharray="4 3"/>')
T(x + 28, 647, "unused", 10.5, "normal", "#0f172a")

# ---------- DB9 views ----------
NAMES = {1: "D0", 2: "D1", 3: "D2", 4: "D3", 5: "+5V", 6: "unused", 7: "TH", 8: "GND", 9: "TR"}
PCOL = {1: C["D0"], 2: C["D1"], 3: C["D2"], 4: C["D3"], 5: C["V5"], 6: "#94a3b8", 7: C["TH"], 8: C["GND"], 9: C["TR"]}
def db9(cx, female, top, bot):
    ty, by, p = 800, 858, 54
    # shell
    pts = f"{cx-140},770 {cx+140},770 {cx+116},886 {cx-116},886"
    add(f'<polygon points="{pts}" fill="#e2e8f0" stroke="#334155" stroke-width="3.5" stroke-linejoin="round"/>')
    pts2 = f"{cx-130},778 {cx+130},778 {cx+109},878 {cx-109},878"
    add(f'<polygon points="{pts2}" fill="{"#f8fafc" if not female else "#cbd5e1"}" stroke="#64748b" stroke-width="1.2" stroke-linejoin="round"/>')
    for j, n in enumerate(top):
        x = cx + (j - 2) * p; y = ty
        dpin(x, y, n, female); T(x, 790 - 0, "", 9)
        T(x, 754 - 0, NAMES[n], 10.5, "bold", PCOL[n] if n != 6 else "#64748b", "middle") if False else None
    for j, n in enumerate(bot):
        x = cx + (j - 1.5) * p; y = by
        dpin(x, y, n, female)
    return ty, by, p
def dpin(x, y, n, female):
    col = PCOL[n]
    key = n in (5, 8)
    if key:
        add(f'<circle cx="{x}" cy="{y}" r="24" fill="none" stroke="{"#dc2626" if n==5 else "#111827"}" stroke-width="2.2" stroke-dasharray="4 3"/>')
    if female:
        add(f'<circle cx="{x}" cy="{y}" r="17" fill="#0b1220" stroke="{col}" stroke-width="4"/>')
        add(f'<circle cx="{x}" cy="{y}" r="17" fill="none" stroke="#fff" stroke-width="0.8" opacity="0.5"/>')
        T(x, y + 5, str(n), 15, "bold", "#ffffff", "middle")
    else:
        add(f'<circle cx="{x}" cy="{y}" r="17" fill="{col}" stroke="#1e293b" stroke-width="2"/>')
        add(f'<circle cx="{x-5}" cy="{y-6}" r="5" fill="#fff" opacity="0.28"/>')
        T(x, y + 5, str(n), 15, "bold", "#ffffff", "middle")

def panel(x0, title_lines, female, top, bot, note, notecol):
    R(x0, 672, 360, 292, "#ffffff", "#94a3b8", 1.5, 10)
    R(x0, 672, 360, 6, "#0f172a", "none", 0, 3)
    y = 696
    for k, (bold_part, rest) in enumerate(title_lines):
        T(x0 + 14, y + 16 * k, bold_part, 12, "bold", "#0f172a")
        if rest:
            T(x0 + 14 + len(bold_part) * 7.6, y + 16 * k, rest, 12, "normal", "#334155")
    cx = x0 + 180
    ty, by, p = db9(cx, female, top, bot)
    # name labels
    for j, n in enumerate(top):
        T(cx + (j - 2) * p, 764, NAMES[n], 10.5, "bold", "#334155", "middle") if False else None
    for j, n in enumerate(top):
        T(cx + (j - 2) * p, 752 + 0, "", 9)
    for j, n in enumerate(top):
        x = cx + (j - 2) * p
        T(x, 762, NAMES[n], 11, "bold", PCOL[n] if n != 5 else C["V5"], "middle") if False else None
    # labels outside the shell
    for j, n in enumerate(top):
        T(cx + (j - 2) * p, 762, NAMES[n], 11, "bold", "#334155" if n not in (5,) else C["V5"], "middle")
    for j, n in enumerate(bot):
        T(cx + (j - 1.5) * p, 910, NAMES[n], 11, "bold", "#334155" if n != 8 else "#111827", "middle")
    R(x0 + 10, 922, 340, 32, notecol[1], notecol[0], 1.5, 6)
    T(x0 + 180, 936, note[0], 11, "bold", notecol[2], "middle")
    T(x0 + 180, 949, note[1], 11, "bold", notecol[2], "middle")

panel(30, [("(a) Console port on the Mega Drive", ""), ("(male pins),", ""), ("looking at the FRONT of the console", "")],
      False, [1, 2, 3, 4, 5], [6, 7, 8, 9],
      ("+5 V = TOP-RIGHT  |  GND = bottom, 2nd from RIGHT", "(pin 1 is top-LEFT)"), ("#94a3b8", "#f8fafc", "#334155"))
panel(430, [("(b) End of your extension lead that plugs into", ""), ("the console (female holes),", ""), ("looking INTO the holes", "")],
      True, [5, 4, 3, 2, 1], [9, 8, 7, 6],
      ("+5 V = TOP-LEFT  |  GND = bottom, 2nd from LEFT", "pin 1 = top-RIGHT.  Use THIS view for your lead"), ("#15803d", "#f0fdf4", "#14532d"))
# mirror arrow
add('<path d="M394,812 H426 M394,812 l8,-6 M394,812 l8,6 M426,812 l-8,-6 M426,812 l-8,6" stroke="#475569" stroke-width="2.2" fill="none" stroke-linecap="round"/>')
T(410, 832, "mirror", 9.5, "bold", "#475569", "middle"); T(410, 844, "image", 9.5, "bold", "#475569", "middle")

# ---------- callouts ----------
# sanity
R(810, 672, 360, 142, "#f0fdf4", "#16a34a", 2, 10)
R(810, 672, 8, 142, "#16a34a", "none", 0, 4)
T(830, 693, "SANITY CHECK  (before you connect the adapter)", 12, "bold", "#14532d")
lines = ["Lead plugged into the console, console ON,",
         "adapter disconnected. Probe the holes of view (b):",
         "  red probe   -> +5 V hole  (TOP-LEFT)",
         "  black probe -> GND hole  (bottom row, 2nd from left)",
         "Expect about 5 V.  Anything else = wrong holes or a",
         "faulty lead/port: stop and re-check before wiring."]
for k, s in enumerate(lines):
    T(830, 714 + 17 * k, s, 10.8, "normal" if k not in (4,) else "bold", "#14532d")
# danger
R(810, 826, 360, 138, "#fef2f2", "#dc2626", 2, 10)
R(810, 826, 8, 138, "#dc2626", "none", 0, 4)
add('<polygon points="836,838 850,862 822,862" fill="#dc2626"/>')
T(836, 858, "!", 12, "bold", "#fff", "middle")
T(860, 856, "NEVER connect 5 V to the LV / 3V3 side", 12, "bold", "#991b1b")
lines = ["Console 5 V (DB9 pin 5) goes to the shifter's HV",
         "supply pin ONLY - never to LV, 3V3, VBUS, VSYS or",
         "any Pico pin.  LV supply = Pico 3V3 (OUT) pin 36.",
         "Power the Pico from USB only (not from the console)."]
for k, s in enumerate(lines):
    T(830, 884 + 17 * k, s, 10.8, "normal", "#7f1d1d")
T(830, 955, "Shifter's two GND pins are joined on the board.", 10, "normal", "#7f1d1d") if False else None

# ---------- table ----------
T(30, 990, "PIN TABLE", 13, "bold", "#0f172a")
T(1170, 990, "Cable colours are NOT standard - beep each wire from the plug and write its colour in the last column.", 10.5, "normal", "#64748b", "end")
cols = [("DB9 pin", 70), ("Signal", 80), ("Role", 270), ("Shifter HV", 105), ("Shifter LV", 105), ("Pico GPIO", 95), ("Pico pin", 105), ("Your wire colour", 310)]
rows = [
    ("1", "D0", "data bit 0", "HV1", "LV1", "GP2", "4", "D0"),
    ("2", "D1", "data bit 1", "HV2", "LV2", "GP3", "5", "D1"),
    ("3", "D2", "data bit 2", "HV3", "LV3", "GP4", "6", "D2"),
    ("4", "D3", "data bit 3", "HV4", "LV4", "GP5", "7", "D3"),
    ("9", "TR", "console's strobe (Pico reads it)", "HV5", "LV5", "GP6", "9", "TR"),
    ("7", "TH", "our strobe (Pico drives it)", "HV6", "LV6", "GP7", "10", "TH"),
    ("5", "+5 V", "console power: shifter HV reference only", "HV (supply)", "-", "-", "-", "V5"),
    ("-", "3.3 V", "Pico power: shifter LV reference", "-", "LV (supply)", "3V3 (OUT)", "36", "V33"),
    ("8", "GND", "common ground (any Pico GND pin works)", "GND", "GND", "GND", "38  (or 3, 8 ...)", "GND"),
    ("6", "TL", "NOT USED - leave unwired.  CH7 + CH8 unused", "-", "-", "-", "-", "NC"),
]
tx, ty0, rh = 30, 1000, 26
R(tx, ty0, 1140, 28, "#0f172a", "none", 0, 6)
x = tx
for name, w in cols:
    T(x + 10, ty0 + 18, name, 11.5, "bold", "#ffffff"); x += w
for r, row in enumerate(rows):
    y = ty0 + 28 + r * rh
    R(tx, y, 1140, rh, "#f8fafc" if r % 2 == 0 else "#ffffff", "none")
    x = tx
    for c, (name, w) in enumerate(cols):
        if c == 7:
            add(f'<rect x="{x+10}" y="{y+4}" width="{w-30}" height="{rh-8}" rx="3" fill="#fff" stroke="#94a3b8" stroke-width="1" stroke-dasharray="3 3"/>')
        elif c == 1:
            add(f'<circle cx="{x+14}" cy="{y+rh/2}" r="5.5" fill="{C[row[7]]}"/>')
            T(x + 26, y + 17, row[1], 12, "bold")
        else:
            bold = c in (0, 3, 4, 5, 6)
            T(x + 10, y + 17, row[c], 12 if c != 2 else 11, "bold" if bold else "normal", "#0f172a" if c != 2 else "#334155")
        x += w
R(tx, ty0, 1140, 28 + len(rows) * rh, "none", "#0f172a", 1.5, 6)
yb = ty0 + 28 + len(rows) * rh
T(30, yb + 24, "Pico pin numbers are physical pins: pin 1 = top-left with the USB socket at the top; pins 1-20 run down the left side, 21-40 up the right side.", 10.5, "normal", "#475569")
T(30, yb + 40, "Source of truth: Neo-Pool-MD adapter/pico/main.c (PIN_D0 = GP2..GP5, PIN_PEER = GP6, PIN_OURS = GP7) and adapter/README.md.   Optional external LED: GP8 (pin 11) via a resistor to GND.", 10.5, "normal", "#475569")
add('</svg>')

svg = "\n".join(o)
open("/workspace/wiring/npl_adapter_wiring.svg", "w").write(svg)
cairosvg.svg2png(bytestring=svg.encode(), write_to="/workspace/wiring/npl_adapter_wiring.png", output_width=2400)
print("ok")
