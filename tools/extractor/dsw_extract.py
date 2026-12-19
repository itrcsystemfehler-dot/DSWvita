#!/usr/bin/env python3
"""Deep Space Waifu Vita - data extractor.

Reads YOUR OWN copy of the PC game (Steam/GOG, Windows build) and writes the
folder that goes onto the Vita memory card:

    out/ux0/data/DeepSpaceWaifu/
        manifest.json   list of every extracted texture/sound/music file
        levels.json     how the Vita engine uses them (draft, editable)
        assets.txt      human-readable list with sizes and Unity paths
        gfx/  sfx/  music/  text/

Nothing from the game is ever stored in the git repository or the VPK.

Usage:
    python dsw_extract.py                       # searches Steam folders
    python dsw_extract.py --game "D:/Games/Deep Space Waifu"
    python dsw_extract.py --game ... --out out --max-size 1024
"""
from __future__ import annotations

import argparse
import io
import json
import os
import re
import shutil
import string
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Iterator

DATA_FORMAT_VERSION = 1  # must match DATA_FORMAT_VERSION in source/common.hpp
VITA_DIR = Path("ux0") / "data" / "DeepSpaceWaifu"
OUT_RATE = 48000
MUSIC_MIN_SECONDS = 20.0  # longer clips are treated as music and streamed
VITA_TEXTURE_LIMIT = 4096  # hardware limit of the Vita GPU


# --------------------------------------------------------------------------
# Finding the game


def steam_library_roots() -> list[Path]:
    roots: list[Path] = []
    if os.name == "nt":
        for env in ("ProgramFiles(x86)", "ProgramFiles"):
            base = os.environ.get(env)
            if base:
                roots.append(Path(base) / "Steam")
        for letter in string.ascii_uppercase:
            for sub in ("SteamLibrary", "Steam", "Games/Steam", "Program Files (x86)/Steam"):
                roots.append(Path(f"{letter}:/") / sub)
    else:
        home = Path.home()
        roots += [
            home / ".steam/steam",
            home / ".local/share/Steam",
            home / ".var/app/com.valvesoftware.Steam/.local/share/Steam",
            home / "Library/Application Support/Steam",
        ]
    # libraryfolders.vdf lists additional libraries
    for root in list(roots):
        vdf = root / "steamapps" / "libraryfolders.vdf"
        try:
            text = vdf.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        for match in re.finditer(r'"path"\s+"([^"]+)"', text):
            roots.append(Path(match.group(1).replace("\\\\", "\\")))
    return roots


def find_data_dir(game: Path) -> Path | None:
    """Returns the Unity '<Name>_Data' folder for a game folder (or the folder itself)."""
    if game.name.endswith("_Data") and game.is_dir():
        return game
    if not game.is_dir():
        return None
    candidates = sorted(p for p in game.iterdir() if p.is_dir() and p.name.endswith("_Data"))
    for c in candidates:
        if (c / "globalgamemanagers").exists() or (c / "mainData").exists() or (c / "data.unity3d").exists():
            return c
    return candidates[0] if candidates else None


def auto_find_game() -> Path | None:
    for root in steam_library_roots():
        common = root / "steamapps" / "common"
        if not common.is_dir():
            continue
        try:
            entries = list(common.iterdir())
        except OSError:
            continue
        for entry in entries:
            if "deep space waifu" in entry.name.lower() and find_data_dir(entry):
                return entry
    return None


# --------------------------------------------------------------------------
# Reading Unity assets


@dataclass
class Item:
    kind: str  # "image", "audio", "text"
    name: str
    container: str = ""  # Unity container path, if the asset has one
    image: object = None  # PIL.Image for images
    audio: bytes = b""  # WAV/OGG bytes as produced by UnityPy
    text: bytes = b""


def _parse(obj):
    # UnityPy >= 1.20 prefers parse_as_object(); older versions only have read().
    fn = getattr(obj, "parse_as_object", None) or obj.read
    return fn()


def collect_unity(data_dir: Path) -> Iterator[Item]:
    try:
        import UnityPy  # noqa: WPS433 (import inside function: optional dependency)
    except ImportError:
        sys.exit("UnityPy is missing. Run:  python -m pip install -r requirements.txt")

    print(f"Reading Unity data from {data_dir} ...")
    env = UnityPy.load(str(data_dir))
    containers: dict[int, str] = {}
    try:
        for path, ref in env.container.items():
            pid = getattr(ref, "path_id", None)
            if pid is None:
                pid = getattr(getattr(ref, "m_PathID", None), "real", None)
            if pid is not None:
                containers[pid] = path
    except Exception:  # container table is optional
        pass

    for obj in env.objects:
        tname = obj.type.name
        if tname not in ("Texture2D", "Sprite", "AudioClip", "TextAsset"):
            continue
        try:
            data = _parse(obj)
        except Exception as exc:  # broken or unsupported object: skip, keep going
            print(f"  skip {tname} #{obj.path_id}: {exc}")
            continue
        name = getattr(data, "m_Name", None) or getattr(data, "name", "") or f"{tname}_{obj.path_id}"
        container = containers.get(obj.path_id, "")
        try:
            if tname == "Sprite":
                yield Item("image", name, container, image=data.image)
            elif tname == "Texture2D":
                yield Item("image", name, container, image=(obj.path_id, data))
            elif tname == "AudioClip":
                for sample_name, wav in data.samples.items():
                    yield Item("audio", sample_name or name, container, audio=wav)
            elif tname == "TextAsset":
                script = getattr(data, "m_Script", b"")
                if isinstance(script, str):
                    script = script.encode("utf-8", "surrogateescape")
                yield Item("text", name, container, text=script)
        except Exception as exc:
            print(f"  skip {tname} '{name}': {exc}")


def resolve_textures(items: Iterable[Item]) -> Iterator[Item]:
    """Decodes Texture2D pixels. Textures behind a Sprite are exported too,
    because stage art is often a plain texture; exact duplicates are dropped later."""
    for item in items:
        if item.kind == "image" and isinstance(item.image, tuple):
            _, data = item.image
            try:
                item.image = data.image
            except Exception as exc:
                print(f"  skip texture '{item.name}': {exc}")
                continue
        yield item


# --------------------------------------------------------------------------
# Writing the Vita data folder


SAFE = re.compile(r"[^A-Za-z0-9_.-]+")


def safe_name(name: str) -> str:
    s = SAFE.sub("_", name).strip("._")
    return s[:80] or "unnamed"


@dataclass
class Exported:
    textures: dict[str, dict] = field(default_factory=dict)
    sounds: dict[str, dict] = field(default_factory=dict)
    music: dict[str, dict] = field(default_factory=dict)
    texts: dict[str, str] = field(default_factory=dict)


def unique(key: str, taken: dict) -> str:
    if key not in taken:
        return key
    n = 2
    while f"{key}_{n}" in taken:
        n += 1
    return f"{key}_{n}"


def export_image(item: Item, dest: Path, max_size: int, seen: dict[tuple, str], out: Exported) -> None:
    from PIL import Image

    img = item.image
    if img is None or img.width < 4 or img.height < 4:
        return
    img = img.convert("RGBA")
    orig_w, orig_h = img.size
    # A Sprite and its Texture2D often have the same name and pixels: keep one.
    fingerprint = (item.name, orig_w, orig_h, img.resize((8, 8)).tobytes())
    if fingerprint in seen:
        return
    limit = min(max_size, VITA_TEXTURE_LIMIT)
    if max(img.size) > limit:
        scale = limit / max(img.size)
        img = img.resize((max(1, round(orig_w * scale)), max(1, round(orig_h * scale))), Image.LANCZOS)
    key = unique(safe_name(item.name), out.textures)
    seen[fingerprint] = key
    rel = f"gfx/{key}.png"
    img.save(dest / rel, optimize=False, compress_level=6)
    out.textures[key] = {
        "file": rel,
        "w": img.width,
        "h": img.height,
        "orig_w": orig_w,
        "orig_h": orig_h,
        "container": item.container,
    }


def to_48k_stereo(data, rate: int):
    import numpy as np

    if data.ndim == 1:
        data = data[:, None]
    if data.shape[1] == 1:
        data = np.repeat(data, 2, axis=1)
    elif data.shape[1] > 2:
        data = data[:, :2]
    if rate != OUT_RATE and len(data) > 1:
        n_out = max(1, int(round(len(data) * OUT_RATE / rate)))
        src = np.linspace(0, len(data) - 1, n_out)
        data = np.stack([np.interp(src, np.arange(len(data)), data[:, c]) for c in range(2)], axis=1)
    return data.astype("float32")


def export_audio(item: Item, dest: Path, out: Exported) -> None:
    import soundfile as sf

    try:
        data, rate = sf.read(io.BytesIO(item.audio), dtype="float32", always_2d=True)
    except Exception as exc:
        print(f"  skip audio '{item.name}': {exc}")
        return
    if len(data) == 0:
        return
    seconds = len(data) / rate
    data = to_48k_stereo(data, rate)
    is_music = seconds >= MUSIC_MIN_SECONDS
    table = out.music if is_music else out.sounds
    key = unique(safe_name(Path(item.name).stem), {**out.music, **out.sounds})
    rel = f"{'music' if is_music else 'sfx'}/{key}.ogg"
    sf.write(dest / rel, data, OUT_RATE, format="OGG", subtype="VORBIS")
    table[key] = {"file": rel, "seconds": round(seconds, 2), "container": item.container}


def export_text(item: Item, dest: Path, out: Exported) -> None:
    key = unique(safe_name(item.name), out.texts)
    rel = f"text/{key}.txt"
    (dest / rel).write_bytes(item.text)
    out.texts[key] = rel


def export_all(items: Iterable[Item], dest: Path, max_size: int) -> Exported:
    for sub in ("gfx", "sfx", "music", "text"):
        shutil.rmtree(dest / sub, ignore_errors=True)
        (dest / sub).mkdir(parents=True, exist_ok=True)
    out = Exported()
    seen: dict[tuple, str] = {}
    count = 0
    for item in items:
        count += 1
        if count % 50 == 0:
            print(f"  {count} assets ...")
        if item.kind == "image":
            export_image(item, dest, max_size, seen, out)
        elif item.kind == "audio":
            export_audio(item, dest, out)
        elif item.kind == "text":
            export_text(item, dest, out)
    return out


# --------------------------------------------------------------------------
# levels.json draft


def _has(name: str, *words: str) -> bool:
    low = name.lower()
    return any(w in low for w in words)


def _group_key(key: str, info: dict) -> str:
    """Images of one character usually share a Unity folder, or at least the
    first part of their name (girl1_body, girl1_armor_1, ...)."""
    container = info.get("container", "")
    if "/" in container:
        return container.rsplit("/", 1)[0].lower()
    return re.split(r"[_\- ]", key, maxsplit=1)[0].lower()


def draft_levels(ex: Exported) -> dict:
    """Best guess from names and sizes. Edit levels.json by hand afterwards."""
    tex = ex.textures

    def pick(pred, prefer_large=True):
        found = [k for k, v in tex.items() if pred(k, v)]
        found.sort(key=lambda k: tex[k]["orig_w"] * tex[k]["orig_h"], reverse=prefer_large)
        return found

    backgrounds = pick(lambda k, v: v["orig_w"] >= 800 and v["orig_w"] >= 1.3 * v["orig_h"]
                       and not _has(k, "logo", "button", "ui_"))
    tall = pick(lambda k, v: v["orig_h"] >= 600 and v["orig_h"] >= v["orig_w"]
                and not _has(k, "logo", "button", "ui", "icon", "font"))
    logo = pick(lambda k, v: _has(k, "logo", "title"))
    cross = pick(lambda k, v: _has(k, "crosshair", "cross_hair", "reticle", "aim", "cursor"), False)
    enemy_imgs = pick(lambda k, v: _has(k, "enemy", "drone", "fighter", "ship", "ufo")
                      and max(v["orig_w"], v["orig_h"]) <= 700 and not _has(k, "player"), False)
    shot_imgs = pick(lambda k, v: _has(k, "bullet", "laser", "projectile", "missile", "shot", "plasma")
                     and max(v["orig_w"], v["orig_h"]) <= 400, False)

    def sound(*words):
        for k in ex.sounds:
            if _has(k, *words):
                return k
        return ""

    # Characters: tall images that share size and folder/name stem form one
    # stage. The one that looks like a base (body/nude/0) is drawn first, the
    # others are the layers that get shot away.
    groups: dict[tuple, list[str]] = {}
    for k in tall:
        v = tex[k]
        groups.setdefault((_group_key(k, v), v["orig_w"], v["orig_h"]), []).append(k)

    levels = []
    for i, (_, members) in enumerate(sorted(groups.items(), key=lambda kv: kv[0][0])):
        members.sort()
        base = next((m for m in members if _has(m, "body", "base", "nude", "naked")), members[0])
        layers = [m for m in members if m != base]
        levels.append({
            "name": f"Stage {i + 1}",
            "background": backgrounds[i % len(backgrounds)] if backgrounds else "",
            "music": list(ex.music)[i % len(ex.music)] if ex.music else "",
            "waifu": base,
            "reveal": "",
            "layers": [{"sprite": m, "x": 0, "y": 0, "hp": 25} for m in layers],
            "spawn_every": max(0.9, 2.2 - 0.1 * i),
            "max_enemies": min(8, 3 + i // 2),
            "kill_goal": 0 if layers else 12 + 2 * i,
        })
    if not levels:
        levels.append({"name": "Stage 1", "background": backgrounds[0] if backgrounds else "",
                       "music": next(iter(ex.music), ""), "waifu": "", "layers": [], "kill_goal": 15})

    enemies = [{"sprite": e, "shot_sprite": shot_imgs[0] if shot_imgs else "", "hp": 3,
                "speed": 120, "fire_every": 2.5, "score": 100, "size": 96} for e in enemy_imgs[:6]]
    if not enemies:
        enemies = [{"sprite": "", "hp": 3, "speed": 120, "fire_every": 2.5, "score": 100}]

    return {
        "_comment": "Draft written by dsw_extract.py. Names refer to manifest.json. "
                    "Edit freely; see docs/levels.md. It is not overwritten unless you pass --regen-levels.",
        "ui": {
            "title_background": backgrounds[0] if backgrounds else "",
            "title_logo": logo[0] if logo else "",
            "menu_music": next(iter(ex.music), ""),
            "crosshair": cross[0] if cross else "",
        },
        "sounds": {
            "shot": sound("shot", "shoot", "laser", "fire", "gun"),
            "hit": sound("hit", "impact"),
            "break": sound("break", "armor", "armour", "cloth", "strip"),
            "explode": sound("explo", "boom", "destroy"),
            "hurt": sound("hurt", "damage", "pain"),
            "clear": sound("win", "clear", "victory", "complete"),
            "menu": sound("click", "button", "menu", "select"),
        },
        "player": {"hp": 5},
        "enemies": enemies,
        "levels": levels,
    }


# --------------------------------------------------------------------------


def write_reports(dest: Path, ex: Exported, regen_levels: bool) -> None:
    manifest = {
        "format": DATA_FORMAT_VERSION,
        "game": "Deep Space Waifu",
        "textures": {k: v["file"] for k, v in ex.textures.items()},
        "sounds": {k: v["file"] for k, v in ex.sounds.items()},
        "music": {k: v["file"] for k, v in ex.music.items()},
        # Exported size / original size, for images that were shrunk. The Vita
        # engine uses it so that levels.json can use original game pixels.
        "scale": {k: round(v["w"] / v["orig_w"], 6) for k, v in ex.textures.items()
                  if v["w"] != v["orig_w"]},
    }
    (dest / "manifest.json").write_text(json.dumps(manifest, indent=1, sort_keys=True), encoding="utf-8")

    lines = ["# Extracted assets (name  size  unity path)", "", "## textures"]
    for k, v in sorted(ex.textures.items()):
        size = f"{v['orig_w']}x{v['orig_h']}"
        if (v["w"], v["h"]) != (v["orig_w"], v["orig_h"]):
            size += f" -> {v['w']}x{v['h']}"
        lines.append(f"{k:48} {size:22} {v['container']}")
    for title, table in (("sounds", ex.sounds), ("music", ex.music)):
        lines += ["", f"## {title}"]
        for k, v in sorted(table.items()):
            lines.append(f"{k:48} {v['seconds']:>7}s  {v['container']}")
    (dest / "assets.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    levels_path = dest / "levels.json"
    if regen_levels or not levels_path.exists():
        levels_path.write_text(json.dumps(draft_levels(ex), indent=2), encoding="utf-8")
        print(f"Wrote draft {levels_path}")
    else:
        print(f"Kept your existing {levels_path} (use --regen-levels to replace it)")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", type=Path, help="game folder (contains the *_Data folder)")
    ap.add_argument("--out", type=Path, default=Path("out"), help="output folder (default: out)")
    ap.add_argument("--max-size", type=int, default=1536,
                    help="longest side of extracted images in pixels (default 1536, Vita max 4096)")
    ap.add_argument("--regen-levels", action="store_true", help="overwrite an existing levels.json")
    args = ap.parse_args(argv)

    game = args.game or auto_find_game()
    if game is None:
        print("Could not find the game automatically. Pass it with --game \"<folder>\".")
        return 2
    data_dir = find_data_dir(game)
    if data_dir is None:
        print(f"{game} does not look like a Unity game folder (no *_Data folder).")
        return 2

    dest = args.out / VITA_DIR
    dest.mkdir(parents=True, exist_ok=True)
    ex = export_all(resolve_textures(collect_unity(data_dir)), dest, args.max_size)
    if not ex.textures:
        print("No images were found. Is this the Windows build of Deep Space Waifu?")
        return 1
    write_reports(dest, ex, args.regen_levels)

    print()
    print(f"Done: {len(ex.textures)} images, {len(ex.sounds)} sounds, {len(ex.music)} music tracks.")
    print(f"Copy the folder  {args.out / 'ux0'}  onto the Vita's ux0: (merge with the existing data folder).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
