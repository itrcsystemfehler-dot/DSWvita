#!/usr/bin/env python3
"""dsw_keys.py - write dsw_keys.json, the fixed names of pictures that share a
name in the game. Only for maintainers: players use the finished file.

AssetRipper gives every asset a new random GUID in each export and numbers
equal file names, but the engine (bikes.hpp, rail.cpp, trims.hpp ...) knows
pictures by keys like PLAYER_IDLE_1_6f58d6. This table was made once from the
export the engine was written for: key, hash of the picture's pixels, rectangle.
It holds no pictures.

Usage (with the reference export and the Vita data the engine was written for,
before any dsw_keys.json exists):
  python dsw_keys.py --export "<...>/ExportedProject" --sprites <new stages/sprites.json> --data <DeepSpaceWaifu>
"""
import argparse
import collections
import json
import os
import re
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dsw_ripper_assets as r  # noqa: E402
import dsw_stages as d  # noqa: E402


def file_hash(path):
    from PIL import Image
    with Image.open(path) as im:
        return r.pixel_hash(im)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--export", required=True)
    ap.add_argument("--sprites", required=True, help="sprites.json made from the same export")
    ap.add_argument("--data", required=True, help="reference Vita data folder (manifest.json, gfx/)")
    ap.add_argument("--out", default=os.path.join(HERE, "dsw_keys.json"))
    ap.add_argument("--max-size", type=int, default=1536, help="as the reference was made, default 1536")
    a = ap.parse_args()
    if d.load_key_table():
        ap.error("dsw_keys.json exists: its names would be used instead of the export's. Move it away first.")
    assets = os.path.join(a.export, "Assets")
    idx = d.Index(a.export)
    groups = {}
    for _, _rel, g, nm in idx.key_candidates():
        groups.setdefault(d.safe_name(nm) or "sprite", []).append(g)
    sprites = {k: [[idx.key_of(g)] + idx.fingerprint(g) for g in v] for k, v in groups.items() if len(v) > 1}
    print("%d names with several pictures" % len(sprites))

    with open(a.sprites, encoding="utf-8") as fh:
        fixed = set(json.load(fh)["sprites"])
    with open(os.path.join(a.data, "manifest.json"), encoding="utf-8") as fh:
        ref = json.load(fh)["textures"]
    with tempfile.TemporaryDirectory() as tmp:
        w = r.Writer(tmp, a.max_size)
        r.export_sprites_json(assets, a.sprites, w)
        r.export_images(assets, idx.guid, w)
        # hash of the finished (perhaps shrunk) file -> hash of the full picture
        full, mine = {}, {}
        for k in sorted(w.textures):
            mine[k] = file_hash(os.path.join(tmp, w.textures[k]))
            full.setdefault(mine[k], w.hashes[k])
    others, lost, clash = {}, [], collections.Counter(re.sub(r"_\d+$", "", k).lower() for k in ref)
    for k in sorted(ref):
        h = file_hash(os.path.join(a.data, ref[k]))
        if h not in full:
            lost.append(k)
        elif k in fixed and mine.get(k) != h:
            print("%s: the stage data uses this key for another picture now, left alone" % k)
        elif mine.get(k) != h or (k not in fixed and clash[re.sub(r"_\d+$", "", k).lower()] > 1):
            others[k] = full[h]
    print("%d further keys (%d differ from a plain run)" % (len(others), sum(w.hashes.get(k) != v for k, v in others.items())))
    if lost:
        print("%d pictures of the reference are not in the export: %s" % (len(lost), " ".join(lost)))
    def js(v):
        return json.dumps(v, separators=(",", ":"))
    note = "made by dsw_keys.py. sprites: name -> [key, pixel hash, rectangle]; others: key -> pixel hash"
    with open(a.out, "w", encoding="utf-8", newline="\n") as fh:  # one name per line, for readable diffs
        fh.write('{"note":%s' % js(note))
        for part, table in (("others", others), ("sprites", sprites)):
            rows = ",\n".join("%s:%s" % (js(k), js(v)) for k, v in sorted(table.items()))
            fh.write(',\n"%s":{\n%s\n}' % (part, rows))
        fh.write("}\n")
    print(a.out, os.path.getsize(a.out), "bytes")


if __name__ == "__main__":
    main()
