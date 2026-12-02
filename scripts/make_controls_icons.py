#!/usr/bin/env python3
"""Draw src/assets/controls/*.png: the Vita button glyphs the Options
dialog's Controls page shows (src/s3e/controls.c). The port's own art, in
the game's colours (its light blue labels, dark panels).

Run with Pillow and the DejaVu fonts installed:
    python3 scripts/make_controls_icons.py
"""
import math
import os
from PIL import Image, ImageDraw, ImageFont

OUT = os.path.join(os.path.dirname(__file__), "..", "src", "assets", "controls")
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
SS = 4                      # supersampling
S = 96                      # output size of the round glyphs
RING = (180, 217, 240)      # the game's label blue, 0xb4d9f0
FACE = (22, 26, 33)
FACE_HI = (44, 52, 64)

SYMBOL = {
    "cross": (124, 178, 255),
    "circle": (255, 110, 110),
    "triangle": (80, 224, 160),
    "square": (255, 140, 205),
}


def disc(size):
    """A round button: dark face with a soft highlight and a blue ring."""
    n = size * SS
    img = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    pad = n * 0.04
    ring = n * 0.06
    d.ellipse([pad, pad, n - pad, n - pad], fill=RING + (255,))
    d.ellipse([pad + ring, pad + ring, n - pad - ring, n - pad - ring], fill=FACE + (255,))
    # highlight on the upper half
    hi = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    hd = ImageDraw.Draw(hi)
    hd.ellipse([pad + ring * 1.6, pad + ring * 1.4, n - pad - ring * 1.6, n * 0.62], fill=FACE_HI + (150,))
    img.alpha_composite(hi)
    return img, d


def finish(img, size):
    return img.resize((size, size), Image.LANCZOS)


def face_button(name):
    img, d = disc(S)
    n = S * SS
    c = n / 2
    r = n * 0.2
    w = int(n * 0.07)
    col = SYMBOL[name] + (255,)
    if name == "cross":
        d.line([(c - r, c - r), (c + r, c + r)], fill=col, width=w)
        d.line([(c - r, c + r), (c + r, c - r)], fill=col, width=w)
    elif name == "circle":
        d.ellipse([c - r, c - r, c + r, c + r], outline=col, width=w)
    elif name == "square":
        d.rectangle([c - r * 0.9, c - r * 0.9, c + r * 0.9, c + r * 0.9], outline=col, width=w)
    elif name == "triangle":
        h = r * 1.05
        pts = [(c, c - h), (c + h * math.sin(math.pi / 3), c + h / 2), (c - h * math.sin(math.pi / 3), c + h / 2)]
        d.line(pts + [pts[0]], fill=col, width=w, joint="curve")
    return finish(img, S)


def dpad(direction):
    """The D-pad with the pressed direction lit."""
    img, d = disc(S)
    n = S * SS
    c = n / 2
    arm = n * 0.14
    reach = n * 0.3
    # the cross of the pad
    d.rounded_rectangle([c - arm, c - reach, c + arm, c + reach], radius=n * 0.03, fill=(70, 80, 96, 255))
    d.rounded_rectangle([c - reach, c - arm, c + reach, c + arm], radius=n * 0.03, fill=(70, 80, 96, 255))
    # the lit arm with its arrow
    ang = {"up": -90, "down": 90, "left": 180, "right": 0}[direction]
    ux, uy = math.cos(math.radians(ang)), math.sin(math.radians(ang))
    px, py = -uy, ux
    tip = (c + ux * reach * 0.92, c + uy * reach * 0.92)
    base = (c + ux * reach * 0.38, c + uy * reach * 0.38)
    half = arm * 0.85
    d.polygon([tip, (base[0] + px * half, base[1] + py * half), (base[0] - px * half, base[1] - py * half)],
              fill=RING + (255,))
    return finish(img, S)


def pill(label, w=176):
    """START / SELECT, and the L / R shoulders (narrower): a rounded pill
    with the word."""
    h = 72
    n_w, n_h = w * SS, h * SS
    img = Image.new("RGBA", (n_w, n_h), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    pad = n_h * 0.05
    ring = n_h * 0.08
    d.rounded_rectangle([pad, pad, n_w - pad, n_h - pad], radius=(n_h - 2 * pad) / 2, fill=RING + (255,))
    d.rounded_rectangle([pad + ring, pad + ring, n_w - pad - ring, n_h - pad - ring],
                        radius=(n_h - 2 * pad - 2 * ring) / 2, fill=FACE + (255,))
    f = ImageFont.truetype(FONT, int(n_h * (0.36 if len(label) > 1 else 0.5)))
    tw = d.textlength(label, font=f)
    asc, desc = f.getmetrics()
    d.text(((n_w - tw) / 2, (n_h - asc - desc * 0.2) / 2), label, font=f, fill=RING + (255,))
    return img.resize((w, h), Image.LANCZOS)


def main():
    os.makedirs(OUT, exist_ok=True)
    icons = {}
    for name in SYMBOL:
        icons[name] = face_button(name)
    for direction in ("up", "down", "left", "right"):
        icons["dpad_" + direction] = dpad(direction)
    icons["start"] = pill("START")
    icons["select"] = pill("SELECT")
    icons["l"] = pill("L", 112)
    icons["r"] = pill("R", 112)
    for name, img in icons.items():
        path = os.path.join(OUT, "vecport_btn_%s.png" % name)
        img.save(path, optimize=True)
        print(path, img.size)


if __name__ == "__main__":
    main()
