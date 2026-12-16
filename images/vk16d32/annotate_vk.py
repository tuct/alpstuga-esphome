"""Annotated main board for the README: enable lines A-E, I2C points, U3, U1."""
import sys
from PIL import Image, ImageDraw, ImageFont

src, dst = sys.argv[1], sys.argv[2]
W, H = 2000, 1500
S = W / 1500  # thumb (1500 x 1125) coordinates -> output

im = Image.open(src).convert("RGB").resize((W, H), Image.LANCZOS)
ov = Image.new("RGBA", (W, H), (0, 0, 0, 0))
d = ImageDraw.Draw(ov)

FONT = "C:/Windows/Fonts/segoeui.ttf"
BOLD = "C:/Windows/Fonts/segoeuib.ttf"
f_tag = ImageFont.truetype(BOLD, 34)
f_title = ImageFont.truetype(BOLD, 34)
f_sub = ImageFont.truetype(FONT, 24)
f_leg_t = ImageFont.truetype(BOLD, 32)
f_leg = ImageFont.truetype(FONT, 28)
f_leg_b = ImageFont.truetype(BOLD, 28)

DARK = (40, 40, 40, 235)
WHITE = (255, 255, 255, 255)
I2C = (40, 170, 70, 255)
EN = (240, 135, 20, 255)
D4 = (165, 85, 225, 255)


def P(x, y):
    return (x * S, y * S)


def small_marker(pt, color):
    x, y = P(*pt)
    d.ellipse([x - 8, y - 8, x + 8, y + 8], fill=WHITE)
    d.ellipse([x - 5, y - 5, x + 5, y + 5], fill=color)


def marker(pt, color):
    x, y = P(*pt)
    d.ellipse([x - 13, y - 13, x + 13, y + 13], fill=WHITE)
    d.ellipse([x - 9, y - 9, x + 9, y + 9], fill=color)
    d.ellipse([x - 3, y - 3, x + 3, y + 3], fill=WHITE)


def leader(a, b, color=WHITE, width=4):
    d.line([P(*a), P(*b)], fill=(0, 0, 0, 200), width=width + 4)
    d.line([P(*a), P(*b)], fill=color, width=width)


def dashed(a, b, color, dash=14, gap=10, width=4):
    (x0, y0), (x1, y1) = P(*a), P(*b)
    length = ((x1 - x0) ** 2 + (y1 - y0) ** 2) ** 0.5
    n = int(length // (dash + gap)) + 1
    for i in range(n):
        s = i * (dash + gap) / length
        e = min(1.0, (i * (dash + gap) + dash) / length)
        if s >= 1:
            break
        p = (x0 + (x1 - x0) * s, y0 + (y1 - y0) * s)
        q = (x0 + (x1 - x0) * e, y0 + (y1 - y0) * e)
        d.line([p, q], fill=color, width=width)


def tag(center, text, color):
    x, y = P(*center)
    w = d.textlength(text, font=f_tag) + 26
    h = 50
    d.rounded_rectangle([x - w / 2, y - h / 2, x + w / 2, y + h / 2], 10, fill=color,
                        outline=WHITE, width=3)
    d.text((x, y), text, font=f_tag, fill=WHITE, anchor="mm")


def box(center, title, sub=None, accent=None):
    x, y = P(*center)
    tw = d.textlength(title, font=f_title)
    sw = d.textlength(sub, font=f_sub) if sub else 0
    w = max(tw, sw) + 40
    h = 58 if not sub else 92
    d.rounded_rectangle([x - w / 2, y - h / 2, x + w / 2, y + h / 2], 12, fill=DARK,
                        outline=accent or WHITE, width=3)
    if sub:
        d.text((x, y - 16), title, font=f_title, fill=WHITE, anchor="mm")
        d.text((x, y + 24), sub, font=f_sub, fill=(225, 225, 225, 255), anchor="mm")
    else:
        d.text((x, y), title, font=f_title, fill=WHITE, anchor="mm")


# Points (thumb coordinates, read off a gridded zoom of the photo)
A, B, C, Dp, E = (401, 574), (426, 641), (721, 622), (892, 652), (1075, 765)
R20_22 = (936, 774)
I2C_1, I2C_2, I2C_3 = (340, 742), (541, 757), (541, 745)  # R14/R15, U3 pin 11, U3 pin 12
U3, U1 = (470, 815), (240, 525)

# D continues to R20-R22
dashed(Dp, R20_22, D4)

# Leaders first, boxes and markers on top
leader(A, (365, 535))
leader(B, (350, 690))
leader(C, (702, 572))
leader(Dp, (880, 712))
leader(E, (1040, 712))
leader(I2C_1, (235, 990))
leader(I2C_2, (640, 990), width=3)
leader(I2C_3, (660, 990), width=3)
leader(U3, (470, 1075))
leader(U1, (215, 420))


def part(rect, color):
    """Outline a transistor driven by an enable line."""
    x0, y0 = P(rect[0], rect[1])
    x1, y1 = P(rect[2], rect[3])
    d.rounded_rectangle([x0, y0, x1, y1], 10, outline=(0, 0, 0, 200), width=8)
    d.rounded_rectangle([x0, y0, x1, y1], 10, outline=color, width=4)


# Transistors each enable line drives (thumb coordinates)
for rect in ((418, 563, 470, 612), (403, 655, 457, 712)):  # A: Q9, B: Q10
    part(rect, EN)
for rect in ((628, 596, 670, 642), (746, 603, 796, 644), (821, 626, 879, 680)):  # C: Q1 Q2 Q3
    part(rect, EN)
for rect in ((907, 618, 969, 676), (769, 778, 825, 832), (836, 768, 894, 832),
             (980, 765, 1038, 824)):  # D: Q8 Q6 Q5 Q7
    part(rect, D4)
part((1046, 782, 1104, 849), EN)  # E: Q4

for pt, col in ((A, EN), (B, EN), (C, EN), (E, EN), (Dp, D4), (I2C_1, I2C)):
    marker(pt, col)
small_marker(I2C_2, I2C)
small_marker(I2C_3, I2C)
marker(U3, WHITE[:3] + (255,))
marker(U1, WHITE[:3] + (255,))

tag((365, 535), "A · Q9", EN)
tag((350, 690), "B · Q10", EN)
tag((702, 572), "C · Q1 Q2 Q3", EN)
tag((880, 712), "D · Q5–Q8", D4)
tag((1040, 712), "E · Q4", EN)

box((215, 405), "MG24 (U1)", "removed: the ESP32 takes over")
box((235, 1000), "I2C: R14 / R15", "R14 = SDA · R15 = SCL", I2C)
box((650, 1000), "I2C at U3", "pin 11 = SDA · pin 12 = SCL", I2C)
box((470, 1080), "VK16D32 (U3)", "LED driver, I2C address 0x42")

# LED_RGB (R4 red, R3 green, R5 blue) and LED_Pair (R23): left / bottom pads,
# driven straight from the S3, active high.
RED, GREEN, BLUE = (230, 40, 40, 255), (40, 190, 60, 255), (50, 110, 240, 255)
PAIR = (245, 215, 110, 255)
R5p, R4p, R3p, R23p = (916, 476), (916, 499), (916, 522), (851, 467)
leader(R4p, (1060, 505), width=3)
leader(R23p, (862, 540), width=3)
for pt, col in ((R5p, BLUE), (R4p, RED), (R3p, GREEN), (R23p, PAIR)):
    small_marker(pt, col)
BTN = (0, 185, 215, 255)
C22p = (693, 833)  # right pad of C22 (as seen in this photo): the top button
leader(C22p, (732, 888), width=3)
marker(C22p, BTN)
tag((732, 888), "K5 top \u00b7 C22", (0, 130, 155, 255))
# Bottom buttons K1-K4: left pad of C18, C19, C20 and the right pad of C21.
for (pt, name, tpos) in (((385, 463), "K1", (340, 463)), ((598, 460), "K2", (553, 460)),
                         ((752, 457), "K3", (707, 457)), ((943, 452), "K4", (988, 452))):
    marker(pt, BTN)
    tag(tpos, name, (0, 130, 155, 255))
box((1068, 507), "LED_RGB", "R4 red \u00b7 R3 green \u00b7 R5 blue", WHITE)
tag((868, 556), "LED_Pair \u00b7 R23", (150, 120, 30, 255))

# Legend
f_leg_t = ImageFont.truetype(BOLD, 30)
f_leg = ImageFont.truetype(FONT, 24)
f_leg_b = ImageFont.truetype(BOLD, 24)
lx0, ly0, lx1, ly1 = P(835, 856) + P(1480, 1114)
d.rounded_rectangle([lx0, ly0, lx1, ly1], 16, fill=(255, 255, 255, 240))
x, y = lx0 + 26, ly0 + 18
d.text((x, y), "ALPSTUGA \u2192 XIAO ESP32-S3", font=f_leg_t, fill=(30, 30, 30, 255))
rows = [
    ([I2C], "SDA", "D4 (GPIO5)"),
    ([I2C], "SCL", "D3 (GPIO4)"),
    ([EN], "A B C E", "D5 (GPIO6), PWM"),
    ([D4], "D", "D1 (GPIO2), PWM \u2248 50 %"),
    ([RED, GREEN, BLUE], "LED_RGB", "D8 \u00b7 D9 \u00b7 D10 (R \u00b7 G \u00b7 B)"),
    ([PAIR], "LED_Pair", "not used (R23 bottom pad)"),
    ([BTN], "K5 (top)", "D2 (GPIO3)"),
    ([BTN], "K1\u2013K4", "not used (see close-up)"),
    ([(30, 30, 30, 255)], "GND", "GND"),
]
y += 46
for cols, name, to in rows:
    w = 24 / len(cols)
    for i, col in enumerate(cols):
        d.rectangle([x + i * w, y + 4, x + (i + 1) * w, y + 26], fill=col)
    d.text((x + 40, y), name, font=f_leg_b, fill=(30, 30, 30, 255))
    d.text((x + 175, y), "\u2192  " + to, font=f_leg, fill=(50, 50, 50, 255))
    y += 31

out = Image.alpha_composite(im.convert("RGBA"), ov).convert("RGB")
out = out.crop((0, int(320 * S), W, H))
out.save(dst, optimize=True)
print(out.size)



