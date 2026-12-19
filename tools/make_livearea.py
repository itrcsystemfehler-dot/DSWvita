"""Generates the LiveArea images in sce_sys/ (original artwork, no game assets).

The Vita only accepts 8-bit palette PNGs here, so every image is quantised.
Usage: python3 tools/make_livearea.py
"""
import random
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "sce_sys"


def font(size):
    for name in ("DejaVuSans-Bold.ttf", "Arial Bold.ttf", "arialbd.ttf"):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            pass
    return ImageFont.load_default()


def space(w, h, seed):
    rnd = random.Random(seed)
    img = Image.new("RGB", (w, h))
    px = img.load()
    for y in range(h):
        t = y / max(1, h - 1)
        for x in range(w):
            px[x, y] = (int(8 + 20 * t), int(10 + 12 * t), int(30 + 50 * t))
    d = ImageDraw.Draw(img)
    for _ in range(w * h // 300):
        x, y = rnd.randrange(w), rnd.randrange(h)
        b = rnd.randint(120, 255)
        r = rnd.choice((0, 0, 0, 1))
        d.ellipse((x - r, y - r, x + r, y + r), fill=(b, b, 255))
    # a planet
    cx, cy, rad = int(w * 0.78), int(h * 0.72), int(min(w, h) * 0.35)
    d.ellipse((cx - rad, cy - rad, cx + rad, cy + rad), fill=(70, 40, 120))
    d.ellipse((cx - rad + rad // 5, cy - rad, cx + rad, cy + rad - rad // 6), fill=(110, 70, 170))
    return img, d


def centered(d, w, y, text, f, fill):
    box = d.textbbox((0, 0), text, font=f)
    d.text(((w - (box[2] - box[0])) // 2, y), text, font=f, fill=fill)


def save(img, path):
    path.parent.mkdir(parents=True, exist_ok=True)
    img.convert("P", palette=Image.ADAPTIVE, colors=255).save(path, optimize=True)
    print("wrote", path.relative_to(ROOT))


icon, d = space(128, 128, 1)
centered(d, 128, 28, "DSW", font(40), (255, 255, 255))
centered(d, 128, 78, "VITA", font(22), (120, 200, 255))
save(icon, OUT / "icon0.png")

bg, d = space(840, 500, 2)
save(bg, OUT / "livearea/contents/bg.png")

start, d = space(280, 158, 3)
centered(d, 280, 40, "DEEP SPACE WAIFU", font(24), (255, 255, 255))
centered(d, 280, 82, "PS Vita port", font(18), (120, 200, 255))
save(start, OUT / "livearea/contents/startup.png")
