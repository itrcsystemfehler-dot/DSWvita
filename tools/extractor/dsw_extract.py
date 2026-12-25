#!/usr/bin/env python3
"""Deep Space Waifu Vita - the first extractor (needs "pip install UnityPy").

Players use tools/stages/dsw_build.py (Extract.bat), which makes the data of
the original stages. This one only knows single pictures and sounds; its
functions still find the game folder for dsw_build.py and write the demo data.

Reads YOUR OWN copy of the PC game (Windows build, Steam or other shop) and
writes the folder that goes onto the Vita memory card:

    out/ux0/data/DeepSpaceWaifu/
        manifest.json   every extracted texture/sound/music/font file
        levels.json     how the Vita engine uses them (draft, editable)
        assets.txt      human-readable list with sizes and Unity paths
        gfx/ sfx/ music/ fonts/ text/
        sprites.json    rect/pivot/pixels-per-unit of every sprite
    out/meta/           scene objects and script data of the game (gzip JSON,
                        stays on the PC, only for working on the engine)
    out/extract-log.txt everything that happened, including every error

The extractor never stops at a broken asset: it logs it and carries on, and
manifest.json is kept up to date while it runs. If the process gets killed
(a crash inside a native decoder, or running out of memory), the next run
skips the object that was being decoded; Extract.bat restarts automatically.

Nothing from the game is ever stored in the git repository or the VPK.

Usage:
    python dsw_extract.py                       # searches Steam folders
    python dsw_extract.py --game "D:/Games/Deep Space Waifu"
    python dsw_extract.py --game ... --out out --max-size 1024
"""
from __future__ import annotations

import argparse
import faulthandler
import gc
import io
import json
import ntpath
import os
import re
import shutil
import string
import sys
import time
import traceback
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Iterator

EXTRACTOR_VERSION = "1.1.0"
DATA_FORMAT_VERSION = 1  # must match DATA_FORMAT_VERSION in source/common.hpp
VITA_DIR = Path("ux0") / "data" / "DeepSpaceWaifu"
OUT_RATE = 48000
MUSIC_MIN_SECONDS = 20.0  # longer clips are treated as music and streamed
VITA_TEXTURE_LIMIT = 4096  # hardware limit of the Vita GPU

IMAGE_EXT = {".png", ".jpg", ".jpeg", ".bmp", ".tga", ".gif", ".webp"}
AUDIO_EXT = {".ogg", ".wav", ".mp3", ".flac", ".aif", ".aiff"}
VIDEO_EXT = {".mp4", ".webm", ".ogv", ".avi", ".mov", ".m4v"}

# Unity object types dumped into meta/ (scene layout, scripts, animation hooks)
META_TYPES = {
    "GameObject", "Transform", "RectTransform", "SpriteRenderer", "MonoBehaviour",
    "MonoScript", "Canvas", "Camera", "AudioSource", "Animator", "BoxCollider2D",
    "CircleCollider2D", "PolygonCollider2D", "ParticleSystem", "SortingGroup",
}


# --------------------------------------------------------------------------
# Logging: everything goes to the console and to out/extract-log.txt


class Log:
    def __init__(self) -> None:
        self.file = None
        self.errors = 0

    def open(self, path: Path) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        self.file = open(path, "a", encoding="utf-8")
        self.file.write("\n" + "=" * 72 + "\n" + time.strftime("%Y-%m-%d %H:%M:%S") + "\n")
        # A crash in native code (texture/audio decoders) kills Python without
        # an exception; this at least writes the Python stack to the log.
        faulthandler.enable(self.file)

    def __call__(self, msg: str = "", console: bool = True) -> None:
        if console:
            try:
                print(msg, flush=True)
            except UnicodeEncodeError:  # old Windows consoles
                print(msg.encode("ascii", "replace").decode(), flush=True)
        if self.file:
            self.file.write(msg + "\n")
            self.file.flush()

    def error(self, what: str, exc: BaseException) -> None:
        self.errors += 1
        self(f"  ! {what}: {type(exc).__name__}: {exc}", console=self.errors <= 30)
        if self.file:
            self.file.write("".join(traceback.format_exception(type(exc), exc, exc.__traceback__)))
        if self.errors == 30:
            print("  ! (further errors only in extract-log.txt)")


log = Log()


class CrashGuard:
    """Remembers which Unity object is being decoded. If the process dies
    while decoding it (native crash, out of memory), the next run skips it."""

    def __init__(self, out_dir: Path) -> None:
        self.marker = out_dir / ".in-progress.txt"
        self.skip_file = out_dir / "skip-objects.txt"
        self.skip: set[str] = set()
        if self.skip_file.exists():
            self.skip = {line.split()[0] for line in self.skip_file.read_text(encoding="utf-8").splitlines()
                         if line.strip()}
        if self.marker.exists():
            crashed = self.marker.read_text(encoding="utf-8").strip()
            if crashed:
                key = crashed.split()[0]
                self.skip.add(key)
                with open(self.skip_file, "a", encoding="utf-8") as f:
                    f.write(crashed + "\n")
                log(f"The last run stopped while reading {crashed} - skipping it from now on.")
        if self.skip:
            log(f"{len(self.skip)} object(s) are skipped because they crashed before (see {self.skip_file.name})")

    def enter(self, key: str, desc: str) -> None:
        with open(self.marker, "w", encoding="utf-8") as f:
            f.write(f"{key} {desc}\n")

    def finish(self) -> None:
        try:
            self.marker.unlink()
        except FileNotFoundError:
            pass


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
            for sub in ("SteamLibrary", "Steam", "Games/Steam", "Games/SteamLibrary",
                        "Program Files (x86)/Steam", "Program Files/Steam"):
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
    seen, unique_roots = set(), []
    for r in roots:
        key = str(r).lower()
        if key not in seen:
            seen.add(key)
            unique_roots.append(r)
    return unique_roots


def find_data_dir(game: Path) -> Path | None:
    """Returns the Unity '<Name>_Data' folder for a game folder, its exe, or the folder itself."""
    if game.is_file():  # someone passed the .exe
        game = game.parent
    if game.name.endswith("_Data") and game.is_dir():
        return game
    if not game.is_dir():
        return None
    try:
        candidates = sorted(p for p in game.iterdir() if p.is_dir() and p.name.endswith("_Data"))
    except OSError:
        return None
    for c in candidates:
        if any((c / f).exists() for f in ("globalgamemanagers", "mainData", "data.unity3d", "resources.assets")):
            return c
    if candidates:
        return candidates[0]
    # one level deeper (e.g. a GOG/itch zip that was unpacked into a sub folder)
    for sub in sorted(p for p in game.iterdir() if p.is_dir()):
        found = next((p for p in sub.iterdir() if p.is_dir() and p.name.endswith("_Data")), None) \
            if os.access(sub, os.R_OK) else None
        if found:
            return found
    return None


def auto_find_game() -> Path | None:
    found: list[Path] = []
    for root in steam_library_roots():
        common = root / "steamapps" / "common"
        try:
            entries = list(common.iterdir())
        except OSError:
            continue
        for entry in entries:
            if "deep space waifu" in entry.name.lower() and find_data_dir(entry):
                found.append(entry)
    if not found:
        return None
    # Prefer the original game over spin-offs (Fantasy, Flat Justice, World, ...)
    found.sort(key=lambda p: (p.name.lower().strip() != "deep space waifu", len(p.name)))
    if len(found) > 1:
        log("Found several Deep Space Waifu games:")
        for p in found:
            log(f"  - {p}")
        log(f"Using: {found[0]}   (pass --game to choose another one)")
    return found[0]


def ask_for_game() -> Path | None:
    if not sys.stdin or not sys.stdin.isatty():
        return None
    log("The game was not found automatically.")
    log("Drag the game folder into this window (or type its path) and press Enter:")
    try:
        answer = input("> ").strip().strip('"').strip("'")
    except EOFError:
        return None
    return Path(answer) if answer else None


# --------------------------------------------------------------------------
# Items handed from the readers to the exporter


@dataclass
class Item:
    kind: str  # "image", "audio", "text", "font"
    name: str
    container: str = ""  # Unity container path or file path, if known
    image: object = None  # PIL.Image
    audio: bytes = b""  # encoded audio (WAV/OGG/...) as produced by UnityPy
    text: bytes = b""
    ref: tuple = ()  # (assets file name, path id) of the Unity object, if any
    sprite: dict | None = None  # rect/pivot/ppu of a Sprite


def ref_key(file_name: str, path_id: int) -> tuple:
    return (ntpath.basename(file_name or "").lower(), int(path_id))


# --------------------------------------------------------------------------
# Reading Unity assets


def load_environment(data_dir: Path):
    import UnityPy

    log(f"Reading Unity data from {data_dir} ...")
    try:
        env = UnityPy.load(str(data_dir))
        if env.files:
            return env
        log("  UnityPy found nothing when loading the folder at once, trying file by file")
    except Exception as exc:
        log.error("loading the whole folder failed, trying file by file", exc)

    env = UnityPy.Environment(path=str(data_dir))
    for root, _dirs, files in os.walk(data_dir):
        for f in sorted(files):
            path = os.path.join(root, f)
            if Path(f).suffix.lower() in IMAGE_EXT | AUDIO_EXT | VIDEO_EXT | {".dll", ".txt", ".json", ".xml"}:
                continue
            try:
                env.load_file(path)
            except Exception as exc:
                log.error(f"cannot read {path}", exc)
    return env


def attach_typetree_generator(env, game_dir: Path) -> None:
    """MonoBehaviour (script) data needs the game's DLLs to be readable.
    Optional: without TypeTreeGeneratorAPI only the object headers are dumped."""
    try:
        from UnityPy.helpers.TypeTreeGenerator import TypeTreeGenerator
    except Exception:
        return
    version = None
    for f in env.assets:
        version = getattr(f, "unity_version", None)
        if version:
            break
    if not version:
        return
    try:
        gen = TypeTreeGenerator(version)
        gen.load_local_game(str(game_dir))
        env.typetree_generator = gen
        log(f"Script data reader enabled (Unity {version})")
    except ImportError:
        log("Script data reader not installed (optional): script fields will be skipped")
    except Exception as exc:
        log.error("script data reader could not load the game's DLLs (optional)", exc)


def _parse(obj):
    fn = getattr(obj, "parse_as_object", None) or obj.read
    return fn()


def _container_of(obj) -> str:
    try:
        return obj.container or ""
    except Exception:
        return ""


def _vec(v, keys=("x", "y", "z", "w")):
    if v is None:
        return None
    return [round(float(getattr(v, k)), 4) for k in keys if hasattr(v, k)]


def _sprite_info(data) -> dict:
    info: dict = {}
    try:
        r = data.m_Rect
        info["rect"] = [round(r.x, 2), round(r.y, 2), round(r.width, 2), round(r.height, 2)]
    except Exception:
        pass
    for attr, key in (("m_Pivot", "pivot"), ("m_Offset", "offset"), ("m_Border", "border")):
        val = _vec(getattr(data, attr, None))
        if val:
            info[key] = val
    ppu = getattr(data, "m_PixelsToUnits", None)
    if ppu:
        info["pixels_per_unit"] = round(float(ppu), 3)
    try:
        tex = data.m_RD.texture
        info["texture_ref"] = list(ref_key(tex.assetsfile.name if tex.assetsfile else "", tex.path_id)) \
            if tex.m_FileID == 0 else None
    except Exception:
        pass
    return info


def _has_texture_data(tex) -> bool:
    if getattr(tex, "image_data", None):
        return True
    stream = getattr(tex, "m_StreamData", None)
    return bool(stream and getattr(stream, "path", "") and getattr(stream, "size", 0))


def collect_unity(env, stats: Counter, videos: list, guard: CrashGuard | None = None) -> Iterator[Item]:
    objects = list(env.objects)
    log(f"{len(objects)} Unity objects in {len(env.files)} files")
    wanted = ("Texture2D", "Sprite", "AudioClip", "TextAsset", "Font", "VideoClip")
    last_file = None
    sprites_since_clear = 0
    for n, obj in enumerate(objects, 1):
        if n % 5000 == 0:
            log(f"  {n}/{len(objects)} objects ...")
        try:
            tname = obj.type.name
        except Exception:
            continue
        if tname not in wanted:
            continue
        assets_file = obj.assets_file
        # UnityPy keeps every decoded sprite atlas of a file in memory. With
        # hundreds of files that fills the RAM, so drop it regularly.
        if assets_file is not last_file or sprites_since_clear >= 40:
            for f in (last_file, assets_file):
                cache = getattr(f, "_cache", None)
                if isinstance(cache, dict):
                    cache.clear()
            if assets_file is not last_file:
                gc.collect()
            last_file = assets_file
            sprites_since_clear = 0
        key = f"{assets_file.name}#{obj.path_id}"
        if guard and key in guard.skip:
            stats[f"{tname} skipped (crashed before)"] += 1
            continue
        stats[f"{tname} found"] += 1
        ref = ref_key(assets_file.name, obj.path_id)
        container = _container_of(obj)
        if guard:
            guard.enter(key, f"{tname} {container}")
        try:
            data = _parse(obj)
            name = getattr(data, "m_Name", None) or f"{tname}_{obj.path_id}"
            if tname == "Sprite":
                sprites_since_clear += 1
                yield Item("image", name, container, image=data.image, ref=ref, sprite=_sprite_info(data))
            elif tname == "Texture2D":
                if not _has_texture_data(data):
                    stats["Texture2D empty (no pixels, skipped)"] += 1
                    continue
                yield Item("image", name, container, image=data.image, ref=ref)
            elif tname == "AudioClip":
                samples = data.samples
                if not samples:
                    raise ValueError("no audio data")
                for sample_name, blob in samples.items():
                    yield Item("audio", sample_name or name, container, audio=blob, ref=ref)
            elif tname == "TextAsset":
                script = getattr(data, "m_Script", b"")
                if isinstance(script, str):
                    script = script.encode("utf-8", "surrogateescape")
                yield Item("text", name, container, text=bytes(script), ref=ref)
            elif tname == "Font":
                blob = bytes(bytearray(getattr(data, "m_FontData", None) or []))
                if blob:
                    yield Item("font", name, container, text=blob, ref=ref)
            elif tname == "VideoClip":
                videos.append(f"{name}  {getattr(data, 'm_OriginalPath', '')}")
        except Exception as exc:
            stats[f"{tname} failed"] += 1
            log.error(f"{tname} '{getattr(obj, 'container', '') or ''}' {key}", exc)


def collect_loose_files(data_dir: Path, stats: Counter, videos: list) -> Iterator[Item]:
    """Plain media files (mostly in StreamingAssets) that are not Unity assets."""
    from PIL import Image

    for path in sorted(data_dir.rglob("*")):
        ext = path.suffix.lower()
        if not path.is_file() or ext not in IMAGE_EXT | AUDIO_EXT | VIDEO_EXT:
            continue
        rel = path.relative_to(data_dir).as_posix()
        if ext in VIDEO_EXT:
            videos.append(rel)
            continue
        kind = "image" if ext in IMAGE_EXT else "audio"
        stats[f"loose {kind} found"] += 1
        try:
            if kind == "image":
                with Image.open(path) as im:
                    im.load()
                    yield Item("image", path.stem, rel, image=im.copy())
            else:
                yield Item("audio", path.stem, rel, audio=path.read_bytes())
        except Exception as exc:
            stats[f"loose {kind} failed"] += 1
            log.error(f"cannot read {rel}", exc)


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
    fonts: dict[str, str] = field(default_factory=dict)
    texts: dict[str, str] = field(default_factory=dict)
    refs: dict[tuple, str] = field(default_factory=dict)  # Unity object -> exported key
    sprites: dict[str, dict] = field(default_factory=dict)
    videos: list = field(default_factory=list)
    stats: Counter = field(default_factory=Counter)


def unique(key: str, *taken: dict) -> str:
    def used(k):
        return any(k.lower() in (t.lower() for t in table) for table in taken)

    if not used(key):
        return key
    n = 2
    while used(f"{key}_{n}"):
        n += 1
    return f"{key}_{n}"


def export_image(item: Item, dest: Path, max_size: int, seen: dict, out: Exported) -> None:
    from PIL import Image

    img = item.image
    if img is None or img.width < 4 or img.height < 4:
        out.stats["images skipped (tiny/empty)"] += 1
        return
    img = img.convert("RGBA")
    orig_w, orig_h = img.size
    # A Sprite and its Texture2D often have the same name and pixels: keep one.
    fingerprint = (item.name.lower(), orig_w, orig_h, img.resize((8, 8)).tobytes())
    if fingerprint in seen:
        key = seen[fingerprint]
        out.stats["images deduplicated"] += 1
    else:
        limit = min(max_size, VITA_TEXTURE_LIMIT)
        if max(img.size) > limit:
            scale = limit / max(img.size)
            img = img.resize((max(1, round(orig_w * scale)), max(1, round(orig_h * scale))), Image.LANCZOS)
        key = unique(safe_name(item.name), out.textures)
        seen[fingerprint] = key
        rel = f"gfx/{key}.png"
        img.save(dest / rel, compress_level=6)
        out.textures[key] = {
            "file": rel, "w": img.width, "h": img.height,
            "orig_w": orig_w, "orig_h": orig_h, "container": item.container,
        }
        out.stats["images exported"] += 1
    if item.ref:
        out.refs[item.ref] = key
    if item.sprite is not None:
        out.sprites[key] = item.sprite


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
    return np.clip(data, -1.0, 1.0).astype("float32")


def export_audio(item: Item, dest: Path, out: Exported) -> None:
    import soundfile as sf

    data, rate = sf.read(io.BytesIO(item.audio), dtype="float32", always_2d=True)
    if len(data) == 0:
        out.stats["audio skipped (empty)"] += 1
        return
    seconds = len(data) / rate
    data = to_48k_stereo(data, rate)
    is_music = seconds >= MUSIC_MIN_SECONDS
    key = unique(safe_name(Path(item.name).stem), out.music, out.sounds)
    rel = f"{'music' if is_music else 'sfx'}/{key}.ogg"
    sf.write(dest / rel, data, OUT_RATE, format="OGG", subtype="VORBIS")
    (out.music if is_music else out.sounds)[key] = {
        "file": rel, "seconds": round(seconds, 2), "container": item.container,
    }
    if item.ref:
        out.refs[item.ref] = key
    out.stats["music exported" if is_music else "sounds exported"] += 1


def export_text(item: Item, dest: Path, out: Exported) -> None:
    key = unique(safe_name(item.name), out.texts)
    rel = f"text/{key}.txt"
    (dest / rel).write_bytes(item.text)
    out.texts[key] = rel
    if item.ref:
        out.refs[item.ref] = key
    out.stats["texts exported"] += 1


def export_font(item: Item, dest: Path, out: Exported) -> None:
    ext = ".otf" if item.text[:4] == b"OTTO" else ".ttf"
    key = unique(safe_name(item.name), out.fonts)
    rel = f"fonts/{key}{ext}"
    (dest / rel).write_bytes(item.text)
    out.fonts[key] = rel
    if item.ref:
        out.refs[item.ref] = key
    out.stats["fonts exported"] += 1


def export_all(items: Iterable[Item], dest: Path, max_size: int, out: Exported | None = None,
               checkpoint=None) -> Exported:
    """Exports every item. A broken item is logged and skipped, never fatal.
    checkpoint() is called every 100 items so that the data on disk stays usable."""
    shutil.rmtree(dest / "meta", ignore_errors=True)  # written by 1.0, now on the PC side
    for sub in ("gfx", "sfx", "music", "fonts", "text"):
        shutil.rmtree(dest / sub, ignore_errors=True)
        (dest / sub).mkdir(parents=True, exist_ok=True)
    out = out or Exported()
    seen: dict = {}
    for count, item in enumerate(items, 1):
        if checkpoint and count % 100 == 0:
            checkpoint()
        try:
            if item.kind == "image":
                export_image(item, dest, max_size, seen, out)
            elif item.kind == "audio":
                export_audio(item, dest, out)
            elif item.kind == "text":
                export_text(item, dest, out)
            elif item.kind == "font":
                export_font(item, dest, out)
        except Exception as exc:
            out.stats[f"{item.kind} export failed"] += 1
            log.error(f"exporting {item.kind} '{item.name}' ({item.container})", exc)
    return out


# --------------------------------------------------------------------------
# meta/: scene objects and script data, so that future engine versions can
# place sprites exactly like the PC game without running the extractor again.


def _jsonable(value, resolve, depth=0):
    if depth > 40:
        return "..."
    if isinstance(value, dict):
        if set(value) >= {"m_FileID", "m_PathID"} and len(value) <= 3:
            return resolve(value["m_FileID"], value["m_PathID"])
        return {str(k): _jsonable(v, resolve, depth + 1) for k, v in value.items()}
    if isinstance(value, (list, tuple)):
        if len(value) > 2000:
            return f"<{len(value)} values>"
        return [_jsonable(v, resolve, depth + 1) for v in value]
    if isinstance(value, (bytes, bytearray, memoryview)):
        return f"<{len(value)} bytes>"
    if isinstance(value, float):
        return round(value, 5)
    if isinstance(value, (str, int, bool)) or value is None:
        return value
    return str(value)


def dump_meta(env, meta_dir: Path, out: Exported) -> None:
    """Writes meta/objects/<file>.json.gz with every scene object of interest,
    with references turned into readable names (exported asset keys,
    object names, script class names)."""
    import gzip

    log(f"Writing scene and script data to {meta_dir} ...")
    shutil.rmtree(meta_dir, ignore_errors=True)
    names: dict[tuple, str] = {}
    by_file: dict[str, list] = {}
    for obj in env.objects:
        try:
            tname = obj.type.name
        except Exception:
            continue
        if tname not in META_TYPES:
            continue
        by_file.setdefault(obj.assets_file.name, []).append(obj)
        if tname in ("GameObject", "MonoScript"):
            try:
                d = obj.parse_as_dict()
                label = d.get("m_ClassName") if tname == "MonoScript" else d.get("m_Name")
                names[ref_key(obj.assets_file.name, obj.path_id)] = f"{tname}:{label}"
            except Exception:
                pass

    (meta_dir / "objects").mkdir(parents=True, exist_ok=True)
    total = 0
    for file_name, objs in by_file.items():
        assets_file = objs[0].assets_file
        externals = [ntpath.basename(e.path) for e in getattr(assets_file, "externals", [])]

        def resolve(file_id, path_id, _file=file_name, _ext=externals):
            if not path_id:
                return None
            target = _file if file_id == 0 else (_ext[file_id - 1] if 0 < file_id <= len(_ext) else "?")
            key = ref_key(target, path_id)
            if key in out.refs:
                return f"asset:{out.refs[key]}"
            return names.get(key, f"ref:{key[0]}#{path_id}")

        entries = []
        for obj in objs:
            tname = obj.type.name
            entry = {"id": obj.path_id, "type": tname}
            try:
                entry.update(_jsonable(obj.parse_as_dict(), resolve))
            except Exception as exc:
                if tname == "MonoBehaviour":
                    try:  # without the script reader only the header is readable
                        head = obj.parse_monobehaviour_head()
                        entry["m_Name"] = getattr(head, "m_Name", "")
                        for attr in ("m_GameObject", "m_Script"):
                            p = getattr(head, attr, None)
                            if p is not None:
                                entry[attr] = resolve(p.m_FileID, p.path_id)
                        entry["fields"] = "unavailable (script data reader not installed)"
                    except Exception as exc2:
                        entry["error"] = str(exc2)
                else:
                    entry["error"] = str(exc)
            entries.append(entry)
        total += len(entries)
        path = meta_dir / "objects" / f"{safe_name(file_name)}.json.gz"
        with gzip.open(path, "wt", encoding="utf-8") as f:
            json.dump(entries, f, ensure_ascii=False)
    log(f"  {total} objects from {len(by_file)} files")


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
        for k in sorted(ex.sounds):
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

    music = sorted(ex.music)
    levels = []
    for i, (_, members) in enumerate(sorted(groups.items(), key=lambda kv: kv[0][0])):
        members.sort()
        base = next((m for m in members if _has(m, "body", "base", "nude", "naked")), members[0])
        layers = [m for m in members if m != base]
        levels.append({
            "name": f"Stage {i + 1}",
            "background": backgrounds[i % len(backgrounds)] if backgrounds else "",
            "music": music[i % len(music)] if music else "",
            "waifu": base,
            "reveal": "",
            "layers": [{"sprite": m, "x": 0, "y": 0, "hp": 25} for m in layers],
            "spawn_every": round(max(0.9, 2.2 - 0.1 * i), 2),
            "max_enemies": min(8, 3 + i // 2),
            "kill_goal": 0 if layers else 12 + 2 * i,
        })
    if not levels:
        levels.append({"name": "Stage 1", "background": backgrounds[0] if backgrounds else "",
                       "music": music[0] if music else "", "waifu": "", "layers": [], "kill_goal": 15})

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
            "menu_music": music[0] if music else "",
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


def write_manifest(dest: Path, ex: Exported) -> None:
    manifest = {
        "format": DATA_FORMAT_VERSION,
        "extractor": EXTRACTOR_VERSION,
        "game": "Deep Space Waifu",
        "textures": {k: v["file"] for k, v in ex.textures.items()},
        "sounds": {k: v["file"] for k, v in ex.sounds.items()},
        "music": {k: v["file"] for k, v in ex.music.items()},
        "fonts": dict(ex.fonts),
        "texts": dict(ex.texts),
        # Exported size / original size, for images that were shrunk. The Vita
        # engine uses it so that levels.json can use original game pixels.
        "scale": {k: round(v["w"] / v["orig_w"], 6) for k, v in ex.textures.items()
                  if v["w"] != v["orig_w"]},
    }
    tmp = dest / "manifest.json.tmp"
    tmp.write_text(json.dumps(manifest, indent=1, sort_keys=True), encoding="utf-8")
    os.replace(tmp, dest / "manifest.json")


def write_levels(dest: Path, ex: Exported, overwrite: bool) -> bool:
    levels_path = dest / "levels.json"
    if overwrite or not levels_path.exists():
        levels_path.write_text(json.dumps(draft_levels(ex), indent=2), encoding="utf-8")
        return True
    return False


def write_reports(dest: Path, ex: Exported, regen_levels: bool) -> None:
    write_manifest(dest, ex)
    (dest / "sprites.json").write_text(json.dumps(ex.sprites, indent=1), encoding="utf-8")

    lines = [f"# Extracted assets (dsw_extract {EXTRACTOR_VERSION}): name  size  unity path", "", "## textures"]
    for k, v in sorted(ex.textures.items()):
        size = f"{v['orig_w']}x{v['orig_h']}"
        if (v["w"], v["h"]) != (v["orig_w"], v["orig_h"]):
            size += f" -> {v['w']}x{v['h']}"
        lines.append(f"{k:48} {size:22} {v['container']}")
    for title, table in (("sounds", ex.sounds), ("music", ex.music)):
        lines += ["", f"## {title}"]
        for k, v in sorted(table.items()):
            lines.append(f"{k:48} {v['seconds']:>7}s  {v['container']}")
    lines += ["", "## fonts"] + sorted(ex.fonts)
    lines += ["", "## texts"] + sorted(ex.texts)
    if ex.videos:
        lines += ["", "## videos (not extracted, the Vita engine does not play video)"] + ex.videos
    lines += ["", "## statistics"] + [f"{k}: {v}" for k, v in sorted(ex.stats.items())]
    (dest / "assets.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    if write_levels(dest, ex, regen_levels):
        log(f"Wrote draft {dest / 'levels.json'}")
    else:
        log(f"Kept your existing {dest / 'levels.json'} (use --regen-levels to replace it)")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", type=Path, help="game folder (contains the *_Data folder), its .exe or the _Data folder")
    ap.add_argument("--out", type=Path, default=Path("out"), help="output folder (default: out)")
    ap.add_argument("--max-size", type=int, default=1536,
                    help="longest side of extracted images in pixels (default 1536, Vita max 4096)")
    ap.add_argument("--regen-levels", action="store_true", help="overwrite an existing levels.json")
    ap.add_argument("--no-meta", action="store_true", help="skip the scene/script dump in out/meta/")
    args = ap.parse_args(argv)

    log.open(args.out / "extract-log.txt")
    log(f"Deep Space Waifu Vita extractor {EXTRACTOR_VERSION}  (Python {sys.version.split()[0]})")
    try:
        import PIL
        import soundfile
        import UnityPy
        log(f"UnityPy {UnityPy.__version__}, Pillow {PIL.__version__}, libsndfile {soundfile.__libsndfile_version__}")
    except ImportError as exc:
        log(f"Missing Python package: {exc.name}. Run:  python -m pip install -r requirements.txt")
        return 2

    game = args.game
    if game is not None:
        game = Path(str(game).strip().strip('"'))
    else:
        game = auto_find_game() or ask_for_game()
    if game is None:
        log("Could not find the game. Pass it with --game \"<folder>\" or drag the folder onto Extract.bat.")
        return 2
    data_dir = find_data_dir(game)
    if data_dir is None:
        log(f"{game} does not look like a Unity game folder (no *_Data folder inside).")
        return 2
    game_dir = data_dir.parent
    log(f"Game folder: {game_dir}")

    dest = args.out / VITA_DIR
    dest.mkdir(parents=True, exist_ok=True)
    guard = CrashGuard(args.out)
    ex = Exported()
    started = time.time()
    # A levels.json drafted during this run may be replaced by the final draft;
    # one the user already had is only replaced with --regen-levels.
    own_draft = args.regen_levels or not (dest / "levels.json").exists()

    def checkpoint():
        try:
            write_manifest(dest, ex)
            if own_draft:
                write_levels(dest, ex, overwrite=True)
        except Exception as exc:
            log.error("checkpoint", exc)

    try:
        env = load_environment(data_dir)
        if not args.no_meta:
            attach_typetree_generator(env, game_dir)

        def all_items():
            yield from collect_unity(env, ex.stats, ex.videos, guard)
            guard.finish()
            yield from collect_loose_files(data_dir, ex.stats, ex.videos)

        export_all(all_items(), dest, args.max_size, ex, checkpoint)
        write_reports(dest, ex, own_draft)  # Vita data complete before the optional part
        if args.no_meta:
            pass
        elif "META" in guard.skip:
            log("Skipping out/meta: it crashed in an earlier run (delete skip-objects.txt to retry).")
        else:
            guard.enter("META", "scene/script dump")
            try:
                dump_meta(env, args.out / "meta", ex)
            except Exception as exc:
                log.error("writing out/meta failed (the Vita data is still complete)", exc)
    except KeyboardInterrupt:
        log("Interrupted - writing what was exported so far.")
    except Exception as exc:
        log.error("unexpected error - writing what was exported so far", exc)
    finally:
        # Always leave a usable manifest.json behind. Only a crash of the
        # process itself leaves the marker, so the next run skips that object.
        guard.finish()
        write_reports(dest, ex, own_draft)

    log()
    log("Summary:")
    for k, v in sorted(ex.stats.items()):
        log(f"  {k:32} {v}")
    log(f"  {'errors':32} {log.errors}")
    log(f"  {'time':32} {time.time() - started:.0f} s")
    log()
    if not ex.textures:
        log("No images were exported - see extract-log.txt. Is this the Windows build of the game?")
        return 1
    log(f"Done: {len(ex.textures)} images, {len(ex.sounds)} sounds, {len(ex.music)} music tracks, "
        f"{len(ex.fonts)} fonts.")
    log(f"Copy the folder  {(args.out / 'ux0').resolve()}  onto the Vita's ux0:")
    log("  so that this file exists:  ux0:data/DeepSpaceWaifu/manifest.json")
    if log.errors:
        log(f"{log.errors} assets could not be read; details in {args.out / 'extract-log.txt'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
