#!/usr/bin/env python3
"""dsw_extras.py - the pictures of gfx/extra, which the engine loads without a
manifest entry:

  intro_room.png  the 3D room of the intro, rendered flat (dsw_render_room.py)
  splash_bg.png   the start screen: 13_the_waifu_loading blurred and darkened
  CARD_GIRL_N.png phone cards whose own name belongs to another picture
  MONEY_RAIN.png  the falling notes of the MONEY special

Usage:
  python dsw_extras.py --export "<...>/ExportedProject" --out <DeepSpaceWaifu>

Needs Pillow and numpy.
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

SCREEN = (960, 544)
# whole textures of the export (Assets/Texture2D) -> name in gfx/extra;
# source/menu.cpp asks for exactly these four cards.
COPIES = {"GIRL 10": "CARD_GIRL_10", "GIRL 11": "CARD_GIRL_11", "GIRL 12": "CARD_GIRL_12",
          "GIRL 21": "CARD_GIRL_21", "MONEY": "MONEY_RAIN"}
SPLASH = "13_the_waifu_loading"
# measured in a recording of the original start screen
SPLASH_BLUR, SPLASH_LIGHT = 8, 0.48


def find_textures(assets):
    """name without extension (exact case) -> image file; Texture2D/ first"""
    found = {}
    for dp, dn, fn in os.walk(assets):
        dn.sort()
        for f in sorted(fn):
            base, ext = os.path.splitext(f)
            if ext.lower() not in (".png", ".jpg", ".jpeg", ".tga"):
                continue
            if base not in found or os.path.basename(dp) == "Texture2D":
                found[base] = os.path.join(dp, f)
    return found


def splash(src, dest):
    from PIL import Image, ImageFilter
    with Image.open(src) as im:
        img = im.convert("RGB")
    w, h = SCREEN
    s = max(w / img.width, h / img.height)  # fill the screen, cut the rest
    img = img.resize((round(img.width * s), round(img.height * s)), Image.LANCZOS)
    x, y = (img.width - w) // 2, (img.height - h) // 2
    img = img.crop((x, y, x + w, y + h)).filter(ImageFilter.GaussianBlur(SPLASH_BLUR))
    img.point(lambda v: round(v * SPLASH_LIGHT)).save(dest)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--export", required=True, help="AssetRipper ExportedProject directory")
    ap.add_argument("--out", required=True, help="Vita data folder (.../ux0/data/DeepSpaceWaifu)")
    a = ap.parse_args(argv)
    from PIL import Image
    import dsw_render_room
    assets = os.path.join(a.export, "Assets")
    dest = os.path.join(a.out, "gfx", "extra")
    os.makedirs(dest, exist_ok=True)
    tex = find_textures(assets)
    missing = []
    for name, key in COPIES.items():
        if name not in tex:
            missing.append(name)
            continue
        with Image.open(tex[name]) as im:
            im.convert("RGBA").save(os.path.join(dest, key + ".png"))
    # in the manifest the splash picture is a sprite; use the converted one
    src = os.path.join(a.out, "gfx", SPLASH + ".png")
    if not os.path.isfile(src):
        src = tex.get(SPLASH)
    if src:
        splash(src, os.path.join(dest, "splash_bg.png"))
    else:
        missing.append(SPLASH)
    dsw_render_room.render(a.export, dest)
    for m in missing:
        print("extras: texture %r not found" % m, file=sys.stderr)
    print("extras: %d pictures in %s" % (len(os.listdir(dest)), dest))
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
