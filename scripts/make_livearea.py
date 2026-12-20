#!/usr/bin/env python3
"""Compose the Vita's LiveArea artwork.

    scripts/make_livearea.py <apk_dir> <sce_sys_dir>

Sony fixes the sizes: icon0 128x128, the LiveArea background 840x500 and the
gate 280x158. Every one must be an 8-bit palette PNG -- truecolour makes the
install fail at 99% with 0x8010113D. scripts/check_sce_sys.py enforces that.

Sources (res/livearea/): icon_art.png, the game's square key art (400x400,
no "FREE" tag), and key_art.png, its 1920x1080 title art (runner and logo).
Style psmobile (make_livearea.sh; a1 is not drawn by this Vita's shell, SF2
found the same) puts the gate on the right half, so:
  - the background's left half is the title art, runner and whole logo,
    feathered into the same art zoomed, blurred and dimmed, which fills
    the rest; "by franciscoclou" is at the bottom right in gold, in the
    game's font (Play-Bold, from the APK);
  - the gate is the square art's leap, at the gate's 280:158;
  - icon0 is the square art (the bubble masks it round).
"""

import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageEnhance, ImageFilter, ImageFont

REPO = Path(__file__).resolve().parent.parent
ICON_ART = REPO / "res/livearea/icon_art.png"
KEY_ART = REPO / "res/livearea/key_art.png"
FONT = "assets/Fonts/Play-Bold.ttf"
CREDIT = "by franciscoclou"


GOLD_STOPS = ((0.0, (255, 238, 140)), (0.45, (255, 196, 36)), (1.0, (204, 126, 0)))
OUTLINE = (40, 26, 6)


def gold_at(f):
    for (f0, c0), (f1, c1) in zip(GOLD_STOPS, GOLD_STOPS[1:]):
        if f0 <= f <= f1:
            k = (f - f0) / (f1 - f0)
            return tuple(round(a + (b - a) * k) for a, b in zip(c0, c1))
    return GOLD_STOPS[-1][1]


def palette(image, reserve=()):
    """Flatten onto black and quantise, which is the format the Vita wants.
    Median cut for the art; colours in reserve (the gold credit's) get
    palette entries of their own, which median cut would merge away."""
    flat = Image.new("RGB", image.size, (0, 0, 0))
    flat.paste(image, (0, 0), image if image.mode == "RGBA" else None)
    if not reserve:
        return flat.convert("P", palette=Image.ADAPTIVE, colors=256)
    base = flat.convert("P", palette=Image.ADAPTIVE, colors=256 - len(reserve)).getpalette()
    pal = base[:3 * (256 - len(reserve))] + [v for c in reserve for v in c]
    ref = Image.new("P", (1, 1))
    ref.putpalette(pal)
    return flat.quantize(palette=ref, dither=Image.FLOYDSTEINBERG)


def cover(image, size):
    """Scale to fill size, cropping the overflow evenly."""
    w, h = size
    k = max(w / image.width, h / image.height)
    im = image.resize((round(image.width * k), round(image.height * k)), Image.LANCZOS)
    x, y = (im.width - w) // 2, (im.height - h) // 2
    return im.crop((x, y, x + w, y + h))


def gold_text(bg, text, font, right, bottom):
    """text in gold (a vertical gradient), outlined dark, with a soft
    shadow, its bottom right corner at (right, bottom)."""
    l, t, r, b = font.getbbox(text, stroke_width=2)
    w, h = r - l, b - t
    x, y = right - w, bottom - h
    shadow = Image.new("L", bg.size, 0)
    ImageDraw.Draw(shadow).text((x - l + 2, y - t + 3), text, font=font, fill=200, stroke_width=3)
    bg.paste((0, 12, 28), (0, 0), shadow.filter(ImageFilter.GaussianBlur(3)))
    outline = Image.new("L", bg.size, 0)
    ImageDraw.Draw(outline).text((x - l, y - t), text, font=font, fill=255, stroke_width=2)
    bg.paste(OUTLINE, (0, 0), outline)
    mask = Image.new("L", bg.size, 0)
    ImageDraw.Draw(mask).text((x - l, y - t), text, font=font, fill=255)
    grad = Image.new("RGB", bg.size)
    gd = ImageDraw.Draw(grad)
    for yy in range(int(y), int(y + h) + 1):
        gd.line([(0, yy), (bg.width, yy)], fill=gold_at(min(max((yy - y) / max(h, 1), 0.0), 1.0)))
    bg.paste(grad, (0, 0), mask)


def background(art, font_path):
    haze = cover(art, (1176, 700)).crop((168, 100, 1008, 600))
    haze = ImageEnhance.Brightness(haze.filter(ImageFilter.GaussianBlur(8))).enhance(0.7)
    # the title art, logo whole, in the left half
    title = art.crop((300, 0, 1620, 1080))
    w = 500
    title = title.resize((w, round(title.height * w / title.width)), Image.LANCZOS)
    mask = Image.new("L", title.size, 255)
    fade = 40   # feather every edge into the haze
    px = mask.load()
    for y in range(title.height):
        for x in range(title.width):
            d = min(x, y, title.width - 1 - x, title.height - 1 - y)
            if d < fade:
                px[x, y] = 255 * d // fade
    bg = haze.copy()
    bg.paste(title, (-10, (500 - title.height) // 2 - 10), mask)
    gold_text(bg, CREDIT, ImageFont.truetype(str(font_path), 30), right=840 - 26, bottom=500 - 22)
    return bg


def gate(icon):
    """The leap in the square art: its upper part, at 280:158."""
    return icon.crop((0, 40, 400, 266)).resize((280, 158), Image.LANCZOS)


def main():
    apk, out = Path(sys.argv[1]), Path(sys.argv[2])
    icon = Image.open(ICON_ART).convert("RGB")
    art = Image.open(KEY_ART).convert("RGB")
    contents = out / "livearea/contents"
    contents.mkdir(parents=True, exist_ok=True)
    palette(icon.resize((128, 128), Image.LANCZOS)).save(out / "icon0.png")
    gold = [gold_at(i / 21) for i in range(22)] + [OUTLINE, (0, 12, 28)]
    palette(background(art, apk / FONT), gold).save(contents / "bg.png")
    palette(gate(icon)).save(contents / "startup.png")


if __name__ == "__main__":
    main()
