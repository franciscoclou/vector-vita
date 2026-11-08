#!/usr/bin/env python3
"""Draw src/assets/banner_overlay.png: the port's own panel that file.c
blends over the main menu's Shadow Fight 2 banner (banner_1024.png, 512x128,
from the player's own game data) in place of its "PLAY NOW!" text.

Only this overlay is the port's art; the banner under it is the game's.
Run with Pillow and the DejaVu fonts installed:
    python3 scripts/make_banner_overlay.py
"""
import os
from PIL import Image, ImageDraw, ImageFont

W, H = 512, 128
PANEL = (14, 14, 262, 114)          # covers "PLAY NOW!" (to x 240) and fades after
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
OUT = os.path.join(os.path.dirname(__file__), "..", "src", "assets", "banner_overlay.png")

img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
d = ImageDraw.Draw(img)

# A dark panel with a soft right edge, so the art behind shows through.
for x in range(PANEL[0], PANEL[2]):
    fade = min(1.0, (PANEL[2] - x) / 20.0)
    d.line([(x, PANEL[1]), (x, PANEL[3])], fill=(12, 14, 18, int(255 * fade)))


def text(y, s, size, fill, stroke=3):
    f = ImageFont.truetype(FONT, size)
    w = d.textlength(s, font=f)
    x = PANEL[0] + (PANEL[2] - PANEL[0] - 20 - w) / 2
    d.text((x, y), s, font=f, fill=fill, stroke_width=stroke, stroke_fill=(20, 12, 0, 255))


text(18, "NOW ON", 22, (255, 255, 255, 255), 2)
text(42, "PS VITA!", 38, (255, 214, 0, 255), 3)
text(90, "github.com/franciscoclou", 12, (200, 205, 215, 255), 1)

img.save(OUT)
print("wrote", os.path.normpath(OUT))
