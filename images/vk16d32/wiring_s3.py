"""Wiring diagram: a Seeed XIAO ESP32-S3 drives the ALPSTUGA board (MG24 removed)
and reads the SEN63C.

    python wiring_s3.py <board photo> <levoit tools dir> <xiao image dir> <out.jpg>

The board photo is PXL_20261215_153732919.MP.jpg (4000 x 3000). Board points are
in "thumb" coordinates (the photo at 1500 x 1125), as in annotate_vk.py. Drawing
helpers (canvas, wires, tags, the XIAO from below) come from the levoit
wiring_diagrams.py.
"""

import importlib.util
import sys
from pathlib import Path

from PIL import Image

photo_path, tools_dir, xiao_dir, out_path = sys.argv[1:5]
spec = importlib.util.spec_from_file_location("wd", Path(tools_dir) / "wiring_diagrams.py")
wd = importlib.util.module_from_spec(spec)
spec.loader.exec_module(wd)
wd.XIAO_DIR = Path(xiao_dir)
wd.COL.update({"orange": (239, 108, 0), "teal": (0, 151, 167), "darkred": (198, 40, 40), "green": (46, 160, 67)})

HEIGHT = 1110
wd.W = 2110  # wider than the levoit default: room for the SEN63C right of the XIAO
cv = wd.Canvas(HEIGHT)

# --- the board photo ---------------------------------------------------------
TX0, TY0, TX1, TY1 = 290, 430, 1120, 880  # crop, thumb coordinates
BX, BY, BW = 40, 300, 1000
S = BW / (TX1 - TX0)
k = 4000 / 1500
img = Image.open(photo_path).convert("RGB").crop((int(TX0 * k), int(TY0 * k), int(TX1 * k), int(TY1 * k)))
bh = BW * img.height / img.width
cv.img.paste(img.resize((int(BW * wd.K), int(bh * wd.K)), Image.LANCZOS), cv.s(BX, BY))
BOTTOM = BY + bh


def P(tx, ty):
    return (round(BX + (tx - TX0) * S, 1), round(BY + (ty - TY0) * S, 1))


pt = {
    "R14": P(335, 743), "R15": P(356, 743),
    "A": P(401, 574), "B": P(426, 641), "C": P(721, 622), "D": P(936, 774), "E": P(1075, 765),
    "C22": P(693, 833),
    "R5": P(916, 476), "R4": P(916, 499), "R3": P(916, 522),
}

# --- the XIAO ----------------------------------------------------------------
pins, (xb0, xy0, xb1, xy1) = wd.place_xiao(cv, "s3", 1330, 420, 380)

wires = []  # (name, net, ends, points, colour)


def wire(name, net, ends, pts, colour):
    wires.append((name, net, set(ends), [tuple(p) for p in pts], colour))


# Top route: right row, over the XIAO's USB end, along the top, down into the board.
lanes = {"D4": 140, "D3": 165, "D2": 190, "D1": 215}
cols = {"D1": xb1 + 40, "D2": xb1 + 65, "D3": xb1 + 90, "D4": xb1 + 115}
targets = {"D1": "D", "D2": "C22", "D3": "R15", "D4": "R14"}
colours = {"D1": "purple", "D2": "teal", "D3": "yellow", "D4": "green"}
for pin, target in targets.items():
    p, t = pins[pin], pt[target]
    # D (R20-R22) is right of the status LED wires' ends: drop left of them, then step right
    x = 770 if pin == "D1" else t[0]
    wire(pin, pin, [target], [p, (cols[pin], p[1]), (cols[pin], lanes[pin]), (x, lanes[pin]), (x, t[1]), t], colours[pin])

# The SEN63C right of the XIAO, wired straight to D3 / D4. D4 goes out at the
# right without a crossing; D3 must cross the D4 column once (SCL is yellow).
SEN = (1810, 540, 2070, 790)
sen_y = {"SCL": pins["D3"][1], "SDA": pins["D4"][1], "VDD": pins["D4"][1] + 60, "GND": pins["D4"][1] + 104}
wire("SDA to SEN63C", "D4", [], [(cols["D4"], sen_y["SDA"]), (SEN[0], sen_y["SDA"])], "green")
wire("SCL to SEN63C", "D3", [], [(cols["D3"], sen_y["SCL"]), (SEN[0], sen_y["SCL"])], "yellow")

# Bottom route: D5 to the four enable lines A, B, C, E.
lane5 = BOTTOM + 40
p5 = pins["D5"]
wire("D5", "D5", ["E"], [p5, (xb1 + 40, p5[1]), (xb1 + 40, lane5), (pt["E"][0], lane5), pt["E"]], "orange")
for name in ("C", "B", "A"):
    left = pt[name][0]
    wire(f"D5 {name}", "D5", [name], [(pt["E"][0], lane5), (left, lane5), pt[name]], "orange")

# Status LED: left row, D10 blue -> R5, D9 green -> R3, D8 red -> R4.
rgb = {"D10": ("R5", "blue", 1120), "D9": ("R3", "green", 1095), "D8": ("R4", "darkred", 1070)}
for pin, (target, colour, col) in rgb.items():
    p, t = pins[pin], pt[target]
    wire(pin, pin, [target], [p, (col, p[1]), (col, t[1]), t], colour)

# Power: 5V and GND up to the USB-C input board.
USB = (1052, 248, 1250, 330)
usb_pins = {"5V": (USB[2], 272), "GND": (USB[2], 304)}
for pin, col in (("5V", xb0 - 40), ("GND", xb0 - 65)):
    p, t = pins[pin], usb_pins[pin]
    wire(pin, pin, [], [p, (col, p[1]), (col, t[1]), t], "red" if pin == "5V" else "black")
p33 = pins["3V3"]  # tagged at the pin and at the SEN63C: no wire across the diagram

# --- check -------------------------------------------------------------------
boxes = [(f"point {n}", n, (x - 11, y - 11, x + 11, y + 11)) for n, (x, y) in pt.items()]
boxes.append(("USB-C box", None, (USB[0], USB[1], USB[2] - 2, USB[3])))
boxes.append(("SEN63C box", None, (SEN[0] + 2, SEN[1], SEN[2], SEN[3])))
for problem in sorted(set(wd.problems([w[:4] for w in wires], boxes))):
    print("  ", problem)

# --- draw --------------------------------------------------------------------
for name, net, ends, pts, colour in wires:
    cv.wire(pts, colour)
# junctions
for p in ((pt["E"][0], lane5), (pt["C"][0], lane5), (pt["B"][0], lane5)):
    cv.g.ellipse(cv.s(p[0] - 7, p[1] - 7, p[0] + 7, p[1] + 7), fill=wd.COL["orange"], outline=(255, 255, 255), width=2 * wd.K)

ring_col = {"R14": "green", "R15": "yellow", "A": "orange", "B": "orange", "C": "orange", "E": "orange",
            "D": "purple", "C22": "teal", "R5": "blue", "R4": "darkred", "R3": "green"}
for n, c in ring_col.items():
    cv.ring(pt[n], c)

tags = {
    "R14": ("R14", (-14, 0, "rm"), "green"),
    "R15": ("R15", (13, 0, "lm"), "yellow"),
    "A": ("A · R19", (0, -20, "mb"), "orange"),
    "B": ("B · R26", (16, 0, "lm"), "orange"),
    "C": ("C · R16", (16, 0, "lm"), "orange"),
    "E": ("E · R28", (16, 0, "lm"), "orange"),
    "D": ("D · R20–R22", (0, 18, "mt"), "purple"),
    "C22": ("K5 top button · C22", (-16, 0, "rm"), "teal"),
    "R5": ("R5 blue", (-16, 0, "rm"), "blue"),
    "R4": ("R4 red", (-16, 0, "rm"), "darkred"),
    "R3": ("R3 green", (-16, 0, "rm"), "green"),
}
for n, (text, (dx, dy, anchor), colour) in tags.items():
    x, y = pt[n]
    cv.tag((x + dx, y + dy), text, colour, anchor)

for name in ("5V", "GND", "3V3", "D10", "D9", "D8", "D1", "D2", "D3", "D4", "D5"):
    x, y = pins[name]
    right = name in wd.RIGHT
    colour = {"5V": "red", "GND": "black", "3V3": "red", "D10": "blue", "D9": "green", "D8": "darkred",
              "D1": "purple", "D2": "teal", "D3": "yellow", "D4": "green", "D5": "orange"}[name]
    text = "3V3 → SEN63C VDD" if name == "3V3" else name
    cv.tag((x + (14 if right else -14), y - 15), text, colour, "lb" if right else "rb", size=12)
# SDA / SCL named on their wires, staggered
cv.tag((pt["R14"][0], 400), "SDA", "green", "mm", size=12)
cv.tag((pt["R15"][0], 450), "SCL", "yellow", "mm", size=12)


def panel(box, title, sub):
    x0, y0, x1, y1 = box
    cv.g.rounded_rectangle(cv.s(x0, y0, x1, y1), radius=10 * wd.K, fill=(245, 247, 249), outline=wd.INK, width=2 * wd.K)
    cv.text((x0 + 14, y0 + 12), title, 16, True)
    cv.text((x0 + 14, y0 + 36), sub, 13, fill=wd.MUTED)


panel(USB, "USB-C input", "ALPSTUGA power")
for name, (x, y) in usb_pins.items():
    cv.text((x - 10, y), "+5 V" if name == "5V" else "GND", 14, True, anchor="rm")

panel(SEN, "SEN63C", "6-wire cable, counted from red")
for name, y in sen_y.items():
    wire_no = {"VDD": "1", "GND": "2", "SDA": "3", "SCL": "4"}[name]
    cv.text((SEN[0] + 16, y), name, 14, True, anchor="lm")
    cv.text((SEN[0] + 66, y), f"wire {wire_no}", 12, fill=wd.MUTED, anchor="lm")
for name, colour, text in (("VDD", "red", "3V3"), ("GND", "black", "GND")):
    y = sen_y[name]
    cv.wire([(SEN[0] - 40, y), (SEN[0], y)], colour)
    cv.tag((SEN[0] - 46, y), text, colour, "rm", size=12)
for name, colour in (("SDA", "green"), ("SCL", "yellow")):
    y = sen_y[name]
    cv.g.ellipse(cv.s(SEN[0] - 5, y - 5, SEN[0] + 5, y + 5), fill=wd.COL[colour])
# T-junction where SDA leaves the D4 column
x, y = cols["D4"], sen_y["SDA"]
cv.g.ellipse(cv.s(x - 7, y - 7, x + 7, y + 7), fill=wd.COL["green"], outline=(255, 255, 255), width=2 * wd.K)

# --- text --------------------------------------------------------------------
cv.text((40, 30), "ALPSTUGA without its MCU: a Seeed XIAO ESP32-S3 controls it", 30, True)
cv.text((40, 78), "The S3 supplies the ALPSTUGA board through its USB-C input and the SEN63C from 3V3.", 17, fill=wd.MUTED)
cv.text((40, 104), "Display and SEN63C share one I²C bus. All board points are on the MG24 side of the resistors.", 17, fill=wd.MUTED)
cv.text((xb0 + (xb1 - xb0) / 2, xy1 + 28), "Seeed XIAO ESP32-S3, seen from below", 15, True, anchor="mt")

rows = [
    ("red", "5V → USB-C input +5 V: supplies the ALPSTUGA board"),
    ("black", "GND → USB-C input GND and SEN63C GND (wire 2)"),
    ("red", "3V3 → SEN63C VDD (wire 1)"),
    ("green", "D4 (GPIO5) SDA → R14 and SEN63C SDA (wire 3)"),
    ("yellow", "D3 (GPIO4) SCL → R15 and SEN63C SCL (wire 4)"),
    ("orange", "D5 (GPIO6) PWM → enable lines A, B, C, E"),
    ("purple", "D1 (GPIO2) PWM → enable line D (digit 4)"),
    ("teal", "D2 (GPIO3) → top button K5"),
    ("blue", "D10 (GPIO9) → status LED blue (R5)"),
    ("green", "D9 (GPIO8) → status LED green (R3)"),
    ("darkred", "D8 (GPIO7) → status LED red (R4)"),
]
cv.legend(40, BOTTOM + 85, rows[:6])
cv.legend(760, BOTTOM + 85, rows[6:])
cv.save(Path(out_path))
print(cv.h, "high")
