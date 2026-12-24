#!/usr/bin/env python3
"""dsw_ripper_assets.py - build the Vita data folder (gfx/, sfx/, music/,
manifest.json) from an AssetRipper export of Deep Space Waifu.

This replaces the UnityPy extractor for people who already have an
AssetRipper export: every Sprite is cut out of its (atlas) texture with the
rectangle stored in its .asset file, every plain texture is copied, and the
audio clips are converted to Ogg Vorbis. Names follow the same rule as the
extractor and dsw_stages.py (safe_name), so the stage data finds them.

Usage:
  python dsw_ripper_assets.py --export "<...>/ExportedProject" --out out/ux0/data/DeepSpaceWaifu

Needs Pillow, numpy and soundfile (pip install pillow numpy soundfile).
"""
import argparse
import json
import os
import re
import sys
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from dsw_stages import load_key_table  # noqa: E402

DATA_FORMAT_VERSION = 1  # must match source/common.hpp
MUSIC_MIN_SECONDS = 20.0
VITA_TEXTURE_LIMIT = 4096
IMAGE_EXT = {".png", ".jpg", ".jpeg", ".tga"}
AUDIO_EXT = {".ogg", ".wav", ".mp3", ".aif", ".aiff", ".flac"}


def safe_name(name):
    return re.sub(r"[^A-Za-z0-9_.-]+", "_", name).strip("._")[:80] or "unnamed"


def strip_ripper_suffix(name):
    """AssetRipper appends _0, _1 ... to files whose names collide."""
    return re.sub(r"_\d+$", "", name)


NUM = r"(-?[\d.]+(?:[eE][-+]?\d+)?)"


def rect_after(text, key):
    m = re.search(key + r":\s*\n\s*serializedVersion: 2\s*\n\s*x: " + NUM + r"\s*\n\s*y: " + NUM +
                  r"\s*\n\s*width: " + NUM + r"\s*\n\s*height: " + NUM, text)
    return [float(v) for v in m.groups()] if m else None


def render_data(block):
    """texture guid, textureRect, textureRectOffset, settingsRaw of an m_RD / m_AtlasRD block"""
    tex = re.search(r"texture: \{fileID: -?\d+(?:, guid: (\w+))?", block)
    rect = rect_after(block, "textureRect")
    off = re.search(r"textureRectOffset: \{x: " + NUM + ", y: " + NUM + r"\}", block)
    raw = re.search(r"settingsRaw: (\d+)", block)
    return {"guid": tex.group(1) if tex and tex.group(1) else None, "rect": rect,
            "offset": [float(off.group(1)), float(off.group(2))] if off else [0.0, 0.0],
            "settings": int(raw.group(1)) if raw else 0}


def index_guids(assets):
    guid = {}
    for dp, _dn, fn in os.walk(assets):
        for f in fn:
            if not f.endswith(".meta"):
                continue
            p = os.path.join(dp, f)
            try:
                with open(p, encoding="utf-8", errors="replace") as fh:
                    for line in fh:
                        if line.startswith("guid:"):
                            guid[line.split()[1]] = p[:-5]
                            break
            except OSError:
                pass
    return guid


class Writer:
    def __init__(self, out, max_size):
        self.out = out
        self.max_size = min(max_size, VITA_TEXTURE_LIMIT)
        self.textures, self.sounds, self.music, self.scale = {}, {}, {}, {}
        self.stats = Counter()
        self.lines = []
        self.reserved = set()        # lower-case keys owned by sprites.json
        self.hashes = {}             # key -> pixel hash of the picture before shrinking
        self.reserved_assets = set()  # asset paths (relative to Assets) already exported via sprites.json
        for sub in ("gfx", "sfx", "music"):
            os.makedirs(os.path.join(out, sub), exist_ok=True)

    def unique(self, key, *tables):
        reserved = self.reserved if any(t is self.textures for t in tables) else ()  # sprites.json keys are texture keys only

        def used(k):
            return k.lower() in reserved or any(k.lower() in (t.lower() for t in table) for table in tables)
        if not used(key):
            return key
        n = 2
        while used("%s_%d" % (key, n)):
            n += 1
        return "%s_%d" % (key, n)

    def image(self, key, img, source):
        from PIL import Image
        if img.width < 1 or img.height < 1:
            self.stats["images skipped (empty)"] += 1
            return
        img = img.convert("RGBA")
        self.hashes[key] = pixel_hash(img)
        ow, oh = img.size
        if max(img.size) > self.max_size:
            s = self.max_size / max(img.size)
            img = img.resize((max(1, round(ow * s)), max(1, round(oh * s))), Image.LANCZOS)
        rel = "gfx/%s.png" % key
        img.save(os.path.join(self.out, rel), compress_level=6)
        self.textures[key] = rel
        if img.width != ow:
            self.scale[key] = round(img.width / ow, 6)
        self.lines.append("%-60s %5dx%-5d %s" % (key, ow, oh, source))
        self.stats["images exported"] += 1


def crop_sprite(atlas, rd, full_w, full_h):
    """Cut a sprite out of its texture. Unity rectangles start bottom-left."""
    from PIL import Image
    x, y, w, h = rd["rect"]
    H = atlas.height
    box = (int(round(x)), int(round(H - y - h)), int(round(x + w)), int(round(H - y)))
    part = atlas.crop(box)
    s = rd["settings"]
    rot = (s >> 2) & 0xF  # SpritePackingRotation
    if rot == 1:
        part = part.transpose(Image.FLIP_LEFT_RIGHT)
    elif rot == 2:
        part = part.transpose(Image.FLIP_TOP_BOTTOM)
    elif rot == 3:
        part = part.transpose(Image.ROTATE_180)
    elif rot == 4:
        part = part.transpose(Image.ROTATE_90)
    fw, fh = int(round(full_w)), int(round(full_h))
    if (part.width, part.height) == (fw, fh) or fw <= 0 or fh <= 0:
        return part, s
    # trimmed sprite: put it back into its full rectangle
    canvas = Image.new("RGBA", (fw, fh), (0, 0, 0, 0))
    ox, oy = rd["offset"]
    canvas.paste(part, (int(round(ox)), int(round(fh - oy - part.height))))
    return canvas, s


def pixel_hash(img):
    """fingerprint of the visible pixels (what lies under alpha 0 may differ
    between AssetRipper versions)"""
    import hashlib
    img = img.convert("RGBA")
    clear = img.getchannel("A").point(lambda a: 255 if a == 0 else 0)
    img.paste((0, 0, 0, 0), mask=clear)
    return hashlib.sha1(b"%dx%d:" % img.size + img.tobytes()).hexdigest()[:16]


def export_sprites_json(assets, path, w):
    """Export every key of dsw_stages.py's sprites.json under exactly that key,
    cut from exactly that texture and rect.  These keys are reserved: the
    generic pass below never gives them to another sprite or texture."""
    from PIL import Image
    Image.MAX_IMAGE_PIXELS = None
    with open(path, encoding="utf-8") as fh:
        table = json.load(fh)
    table = table.get("sprites", table)
    w.reserved |= {k.lower() for k in table}
    cache = {}
    for key in sorted(table):
        e = table[key]
        if e.get("asset"):
            w.reserved_assets.add(e["asset"].replace("\\", "/").lower())
        tex = e.get("texture")
        p = os.path.join(assets, *tex.split("/")) if tex else None
        if not p or not os.path.exists(p):
            w.stats["sprites.json keys whose texture is missing"] += 1
            print("sprites.json %s: texture %r missing" % (key, tex), file=sys.stderr)
            continue
        try:
            if p not in cache:
                if len(cache) > 6:
                    cache.clear()
                with Image.open(p) as im:
                    cache[p] = im.convert("RGBA")
            img = cache[p]
            if e.get("kind") == "sprite" and e.get("rect"):
                src = e.get(e.get("crop_from") or "m_RD") or {}
                rd = {"rect": e["rect"], "offset": src.get("textureRectOffset") or [0.0, 0.0],
                      "settings": src.get("settingsRaw", 0)}
                full = e.get("sprite_rect") or [0, 0, e["rect"][2], e["rect"][3]]
                img, _ = crop_sprite(img, rd, full[2], full[3])
                src_txt = "sprites.json crop of " + os.path.basename(p)
            else:
                img = img.copy()
                src_txt = "sprites.json texture " + tex
        except Exception as exc:
            w.stats["sprites.json keys failed"] += 1
            print("sprites.json %s: %s" % (key, exc), file=sys.stderr)
            continue
        w.image(key, img, src_txt)
        w.stats["sprites.json keys exported"] += 1


def export_images(assets, guid, w):
    from PIL import Image
    Image.MAX_IMAGE_PIXELS = None
    cache = {}

    def open_tex(g):
        p = guid.get(g)
        if not p or not os.path.exists(p):
            return None
        if p not in cache:
            if len(cache) > 6:
                cache.clear()
            with Image.open(p) as im:
                cache[p] = im.convert("RGBA")
        return cache[p]

    sprite_textures = set()
    sprites = []
    for g, p in guid.items():
        if not p.endswith(".asset"):
            continue
        try:
            with open(p, encoding="utf-8", errors="replace") as fh:
                text = fh.read()
        except OSError:
            continue
        if not text.startswith("%YAML") or "\nSprite:" not in text:
            continue
        if os.path.relpath(p, assets).replace("\\", "/").lower() in w.reserved_assets:
            continue  # already exported under its sprites.json key
        nm = re.search(r"\n  m_Name: (.*)", text)
        name = nm.group(1).strip().strip("'\"") if nm else os.path.splitext(os.path.basename(p))[0]
        full = rect_after(text, "m_Rect")
        blocks = []
        for key in ("m_RD", "m_AtlasRD"):
            i = text.find("\n  " + key + ":")
            if i >= 0:
                j = text.find("\n  m_", i + 5)
                blocks.append(render_data(text[i:j if j > 0 else len(text)]))
        sprites.append((name, full, blocks, p))

    sprites.sort(key=lambda s: s[0].lower())
    for name, full, blocks, p in sprites:
        rd = next((b for b in blocks if b["guid"] and b["rect"] and guid.get(b["guid"])), None)
        if not rd or not full:
            w.stats["sprites without texture"] += 1
            continue
        sprite_textures.add(rd["guid"])
        try:
            atlas = open_tex(rd["guid"])
            if atlas is None:
                w.stats["sprites whose texture is missing"] += 1
                continue
            img, settings = crop_sprite(atlas, rd, full[2], full[3])
            if (settings & 1) and not (settings & 2):  # packed with packingMode Tight (bit 1 = 0)
                w.stats["sprites with tight packing (may show neighbours)"] += 1
        except Exception as exc:  # one broken sprite must not stop the run
            w.stats["sprites failed"] += 1
            print("sprite %s: %s" % (name, exc), file=sys.stderr)
            continue
        key = w.unique(safe_name(name), w.textures)
        w.image(key, img, "sprite of " + os.path.basename(guid[rd["guid"]]))

    # Plain textures that are not only atlases of sprites (backgrounds, bullets ...)
    for g, p in sorted(guid.items(), key=lambda kv: kv[1].lower()):
        ext = os.path.splitext(p)[1].lower()
        if ext not in IMAGE_EXT:
            continue
        name = os.path.splitext(os.path.basename(p))[0]
        if name.startswith("SpriteAtlasTexture"):
            continue
        if os.path.relpath(p, assets).replace("\\", "/").lower() in w.reserved_assets:
            continue  # already exported under its sprites.json key
        key = safe_name(strip_ripper_suffix(name))
        if key.lower() in (k.lower() for k in w.textures):
            continue  # a sprite of the same name already covers it
        try:
            with Image.open(p) as im:
                img = im.convert("RGBA")
        except Exception as exc:
            w.stats["textures failed"] += 1
            print("texture %s: %s" % (p, exc), file=sys.stderr)
            continue
        w.image(w.unique(key, w.textures), img, os.path.relpath(p, assets))


def apply_names(w, table):
    """Give pictures that share a name with others the keys the engine knows
    ("NAME_2" depends on the order in which an export is read). Only the
    manifest changes: a key may point to a file of another name."""
    by_hash = {}
    for k in sorted(w.hashes):
        by_hash.setdefault(w.hashes[k], k)
    old, old_scale = dict(w.textures), dict(w.scale)
    for key, px in sorted(table.items()):
        if w.hashes.get(key) == px:
            continue
        src = by_hash.get(px)
        if src is None:
            w.stats["known pictures not found in this export"] += 1
            print("keys: no picture for %s" % key, file=sys.stderr)
            continue
        w.textures[key] = old[src]
        w.scale.pop(key, None)
        if src in old_scale:
            w.scale[key] = old_scale[src]
        w.stats["pictures renamed for the engine"] += 1


def export_audio(assets, guid, w):
    import numpy as np
    import soundfile as sf
    for g, p in sorted(guid.items(), key=lambda kv: kv[1].lower()):
        ext = os.path.splitext(p)[1].lower()
        if ext not in AUDIO_EXT:
            continue
        name = os.path.splitext(os.path.basename(p))[0]
        key = w.unique(safe_name(name), w.sounds, w.music)
        try:
            info = sf.info(p)
            seconds = info.frames / float(info.samplerate or 1)
            is_music = seconds >= MUSIC_MIN_SECONDS
            rel = "%s/%s.ogg" % ("music" if is_music else "sfx", key)
            dest = os.path.join(w.out, rel)
            if ext == ".ogg" and info.format == "OGG" and info.subtype == "VORBIS":
                with open(p, "rb") as src, open(dest, "wb") as dst:
                    dst.write(src.read())
            else:
                data, rate = sf.read(p, dtype="float32", always_2d=True)
                if data.shape[1] > 2:
                    data = data[:, :2]
                sf.write(dest, np.clip(data, -1, 1), rate, format="OGG", subtype="VORBIS")
            (w.music if is_music else w.sounds)[key] = rel
            w.stats["music exported" if is_music else "sounds exported"] += 1
            w.lines.append("%-60s %7.1fs %s" % (key, seconds, os.path.relpath(p, assets)))
        except Exception as exc:
            w.stats["audio failed"] += 1
            print("audio %s: %s" % (p, exc), file=sys.stderr)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--export", required=True, help="AssetRipper ExportedProject directory")
    ap.add_argument("--out", required=True, help="Vita data folder to write (…/ux0/data/DeepSpaceWaifu)")
    ap.add_argument("--max-size", type=int, default=1536, help="shrink larger images (Vita memory), default 1536")
    ap.add_argument("--no-audio", action="store_true")
    ap.add_argument("--sprites", help="sprites.json from dsw_stages.py: export these keys exactly as listed")
    a = ap.parse_args(argv)
    export = os.path.abspath(a.export)
    assets = os.path.join(export, "Assets")
    if not os.path.isdir(assets):
        ap.error("no Assets folder in --export")
    out = os.path.abspath(a.out)
    if out.startswith(os.path.join(export, "")):
        ap.error("--out must not be inside the export")
    os.makedirs(out, exist_ok=True)
    print("indexing", export, flush=True)
    guid = index_guids(assets)
    w = Writer(out, a.max_size)
    if a.sprites:
        print("sprites.json ...", flush=True)
        export_sprites_json(assets, a.sprites, w)
    print("images ...", flush=True)
    export_images(assets, guid, w)
    apply_names(w, load_key_table().get("others", {}))
    if not a.no_audio:
        print("audio ...", flush=True)
        export_audio(assets, guid, w)
    manifest = {"format": DATA_FORMAT_VERSION, "extractor": "dsw_ripper_assets 1.0", "game": "Deep Space Waifu",
                "textures": w.textures, "sounds": w.sounds, "music": w.music, "fonts": {}, "texts": {},
                "scale": w.scale}
    with open(os.path.join(out, "manifest.json"), "w", encoding="utf-8") as fh:
        json.dump(manifest, fh, indent=1, sort_keys=True)
    with open(os.path.join(out, "assets.txt"), "w", encoding="utf-8") as fh:
        fh.write("\n".join(w.lines) + "\n")
    for k, v in sorted(w.stats.items()):
        print("%-50s %d" % (k, v))
    return 0


if __name__ == "__main__":
    sys.exit(main())
