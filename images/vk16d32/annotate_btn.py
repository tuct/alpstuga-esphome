"""Close-up of the bottom buttons K1-K4 for the README."""
import sys
from PIL import Image, ImageDraw, ImageFont

src, dst = sys.argv[1], sys.argv[2]
W, H = 1695, 1271
S = 1.0  # photo pixels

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


BTN = (0, 130, 155, 255)

# Signal pad of each button (photo pixels, read off a gridded zoom).
pads = {"K1": (617, 638), "K2": (905, 622), "K3": (1118, 610), "K4": (1347, 597)}
caps = {"K1": "C18 left", "K2": "C19 left", "K3": "C20 left", "K4": "C21 right"}
tags = {"K1": (560, 740), "K2": (860, 745), "K3": (1150, 745), "K4": (1440, 700)}
for k, pt in pads.items():
    leader(pt, tags[k], width=3)
for k, pt in pads.items():
    marker(pt, BTN)
    tag(tags[k], k + " \u00b7 " + caps[k], BTN)

box((300, 470), "Bottom buttons K1\u2013K4",
    "signal = the marked capacitor pad", accent=BTN)

out = Image.alpha_composite(im.convert("RGBA"), ov).convert("RGB")
out = out.crop((0, 380, W, 960))
out.save(dst)
print(out.size)