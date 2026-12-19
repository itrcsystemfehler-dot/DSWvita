#!/usr/bin/env python3
"""Writes a small placeholder data set (generated shapes and beeps, no game
content) so the VPK can be tested on a Vita or in Vita3K before running the
real extractor.

    python3 tools/make_demo_data.py --out demo
    -> copy demo/ux0 to the Vita's ux0:
"""
import argparse
import io
import math
import sys
from pathlib import Path

import numpy as np
import soundfile as sf
from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent / "extractor"))
import dsw_extract as dx  # noqa: E402


def space_bg(w, h, tint):
    rng = np.random.default_rng(sum(tint))
    img = Image.new("RGBA", (w, h), (*tint, 255))
    d = ImageDraw.Draw(img)
    for _ in range(600):
        x, y = rng.integers(0, w), rng.integers(0, h)
        b = int(rng.integers(120, 255))
        d.point((int(x), int(y)), fill=(b, b, 255, 255))
    return img


def mech_body(w, h, color):
    """Abstract robot silhouette used as the stage 'character'."""
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    cx = w // 2
    d.ellipse((cx - 90, 40, cx + 90, 220), fill=color)                 # head
    d.rounded_rectangle((cx - 170, 240, cx + 170, 820), 60, fill=color)  # torso
    d.rounded_rectangle((cx - 260, 260, cx - 180, 760), 40, fill=color)  # arms
    d.rounded_rectangle((cx + 180, 260, cx + 260, 760), 40, fill=color)
    d.rounded_rectangle((cx - 150, 830, cx - 30, h - 20), 40, fill=color)  # legs
    d.rounded_rectangle((cx + 30, 830, cx + 150, h - 20), 40, fill=color)
    d.ellipse((cx - 50, 100, cx - 15, 135), fill=(30, 220, 255, 255))   # eyes
    d.ellipse((cx + 15, 100, cx + 50, 135), fill=(30, 220, 255, 255))
    return img


def armor_plate(w, h, box, color):
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle(box, 30, fill=color, outline=(255, 255, 255, 255), width=6)
    return img


def tone(freq_from, freq_to, seconds, kind="sine", volume=0.4):
    rate = 44100
    t = np.linspace(0, seconds, int(rate * seconds), endpoint=False)
    freq = np.linspace(freq_from, freq_to, len(t))
    phase = 2 * np.pi * np.cumsum(freq) / rate
    wave = np.sign(np.sin(phase)) if kind == "square" else np.sin(phase)
    if kind == "noise":
        wave = np.random.default_rng(1).uniform(-1, 1, len(t))
    env = np.exp(-4 * t / seconds)
    buf = io.BytesIO()
    sf.write(buf, (wave * env * volume).astype("float32"), rate, format="WAV")
    return buf.getvalue()


def music(seconds=24):
    rate = 44100
    t = np.arange(int(rate * seconds)) / rate
    notes = [220, 262, 330, 392, 330, 262]
    step = (t * 4).astype(int) % len(notes)
    f = np.array(notes)[step]
    wave = 0.15 * np.sin(2 * np.pi * f * t) + 0.08 * np.sin(2 * np.pi * f / 2 * t)
    wave *= 0.6 + 0.4 * np.abs(np.sin(math.pi * t * 4))
    buf = io.BytesIO()
    sf.write(buf, wave.astype("float32"), rate, format="WAV")
    return buf.getvalue()


def items():
    W, H = 700, 1400
    yield dx.Item("image", "demo_bg_1", image=space_bg(1280, 720, (10, 12, 40)))
    yield dx.Item("image", "demo_bg_2", image=space_bg(1280, 720, (40, 10, 30)))
    for n, color in ((1, (200, 120, 230, 255)), (2, (120, 200, 160, 255))):
        yield dx.Item("image", f"mech{n}_body", f"demo/mech{n}/body.png", image=mech_body(W, H, color))
        plates = [(W // 2 - 190, 250, W // 2 + 190, 560), (W // 2 - 190, 570, W // 2 + 190, 840),
                  (W // 2 - 170, 840, W // 2 + 170, H - 10)]
        for i, box in enumerate(plates, 1):
            yield dx.Item("image", f"mech{n}_armor_{i}", f"demo/mech{n}/armor_{i}.png",
                          image=armor_plate(W, H, box, (90, 100, 140, 255)))
    ship = Image.new("RGBA", (128, 128), (0, 0, 0, 0))
    ImageDraw.Draw(ship).polygon([(64, 8), (120, 110), (64, 85), (8, 110)], fill=(230, 80, 90, 255))
    yield dx.Item("image", "enemy_ship", image=ship)
    shot = Image.new("RGBA", (64, 64), (0, 0, 0, 0))
    ImageDraw.Draw(shot).ellipse((4, 4, 60, 60), fill=(255, 140, 40, 255))
    yield dx.Item("image", "laser_ball", image=shot)
    yield dx.Item("audio", "shoot", audio=tone(1200, 400, 0.12, "square", 0.2))
    yield dx.Item("audio", "hit", audio=tone(500, 300, 0.08, "square", 0.2))
    yield dx.Item("audio", "explosion", audio=tone(0, 0, 0.6, "noise", 0.5))
    yield dx.Item("audio", "armor_break", audio=tone(300, 1200, 0.35))
    yield dx.Item("audio", "hurt_damage", audio=tone(200, 80, 0.4, "square", 0.3))
    yield dx.Item("audio", "stage_clear", audio=tone(400, 1600, 0.8))
    yield dx.Item("audio", "menu_click", audio=tone(900, 900, 0.05))
    yield dx.Item("audio", "theme", audio=music())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", type=Path, default=Path("demo"))
    args = ap.parse_args()
    dest = args.out / dx.VITA_DIR
    dest.mkdir(parents=True, exist_ok=True)
    ex = dx.export_all(items(), dest, 1536)
    dx.write_reports(dest, ex, regen_levels=True)
    print(f"Demo data written to {args.out / 'ux0'}")


if __name__ == "__main__":
    main()
