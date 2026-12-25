#!/usr/bin/env python3
"""dsw_packs.py - packs the pictures of a finished data folder for the Vita.

Reads manifest.json, gfx/ and stages/ of --data and writes --data/packs/
(format: docs/packs.md). Opening a file costs the Vita about 0.13 s, so a
stage loads much faster from two packs than from 150 PNGs.

On Windows the pictures become DXT1/DXT5 (dsw_bc.cs, compiled by the
PowerShell that comes with Windows), which also saves memory on the Vita.
Elsewhere the packs hold the PNGs as they are.

Usage: python dsw_packs.py --data out/ux0/data/DeepSpaceWaifu
Needs Pillow.
"""
import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
STAGES = 20
PACKS = ["common", "menu"] + ["stage_%02d" % i for i in range(1, STAGES + 1)] + ["rest"]
BATCH = 400 << 20  # bytes of unpacked pictures on the disk at a time

# Pictures that look worse as DXT or whose pixels the engine reads
KEEP_PNG = {"FRONT", "GO", "OVER_81587d", "DATE_d5ce9d", "SLOW", "STAR_POWER", "GLITCH", "LIVES_BAR", "RIGHT_BAR",
            "SHOOT_S3", "button_on", "control_6", "control_8", "mouse", "PHONE_6", "girl_10_skirt_down_anim1",
            "girl_13_skirt_1", "girl_13_skirt_2", "GIRL_16_DLC_roupa_B_2", "GIRL_USA_ACC_MASK", "girl_8_BOCA"}
# Small pictures of low DXT quality stay PNG as well
SMALL_PIXELS, SMALL_DB = 4096, 33


# ------------------------------------------------------- names in the engine


def source_names(folder):
    """The strings in the engine's source that may be picture names, by the
    pack they lead to."""
    def strings(*files):
        out = []
        for f in files:
            text = (folder / f).read_text(encoding="utf-8")
            out += [x for x in re.findall(r'"([^"\\\n]+)"', text) if len(x) > 1]
        return out
    cards = re.findall(r'\{"(\w+)", (?:"(\w+)"|nullptr)', (folder / "fx.hpp").read_text(encoding="utf-8"))
    return {"common": strings("rail.cpp", "rail.hpp", "fx.hpp", "assets.cpp") +
            [x for x in strings("bikes.hpp") if x.startswith(("PLAYER_", "SHOOT"))],
            "menu": strings("menu.cpp", "ui.cpp", "language.cpp", "main.cpp", "bikes.hpp", "fx.hpp"),
            "cards": [x for pair in cards for x in pair if x]}


def engine_names():
    """from dsw_engine_names.json (release) or the source next to tools/"""
    p = HERE / "dsw_engine_names.json"
    if p.is_file():
        return json.loads(p.read_text(encoding="utf-8"))
    return source_names(HERE.parent.parent / "source")


# ------------------------------------------------------- which pack


class Plan:
    """picture name -> pack; order[pack] = names in the order the engine asks"""

    def __init__(self, data, names):
        self.data = data
        self.names = names  # every picture there is
        self.lower = {}
        for n in sorted(names):
            self.lower.setdefault(n.lower(), n)
        self.anims = self.load("anims")["clips"]
        self.order = {p: [] for p in PACKS}
        self.place = {}

    def load(self, name):
        with open(self.data / "stages" / (name + ".json"), encoding="utf-8") as fh:
            return json.load(fh)

    def key(self, n):
        for x in (n, re.sub(r"[^A-Za-z0-9_.-]+", "_", n).strip("._")[:80]):
            x = x if x in self.names else self.lower.get(x.lower())
            if x:
                return x
        return None

    def find(self, obj, out):
        """every picture name anywhere in obj -> keys of the dict out"""
        if isinstance(obj, dict):
            for v in obj.values():
                self.find(v, out)
        elif isinstance(obj, (list, tuple, set)):
            for v in obj:
                self.find(v, out)
        elif isinstance(obj, str) and obj:
            k = self.key(obj)
            if k:
                out.setdefault(k)

    def common(self, engine):
        """bikes, shots, HUD, pause menu, boss warning, explosions"""
        g, out = self.load("game"), {}
        self.find(["Explosion2", "sprite_toonGlow_a", "particles", "mira"], out)
        bike = g["player_bikes"]["PlayerBike_MainGame_1"]
        self.find([bike[k] for k in ("stagePlayerIdle", "stagePlayerLeft", "stagePlayerRight", "stagePlayerDown")], out)
        self.find(g["enemy_bullet_pools"]["Red_Bullet"]["movement"]["ShootSpriteChanger"]["shootSprite"], out)
        for a in g["PlayerAssistent"]["arrAssistents"]:
            shot = g["player_bullet_prefabs"].get((a.get("assistentBulletPrefab") or {}).get("asset") or "")
            self.find([d.get("sprite") for d in (shot or {}).get("draw", [])
                       if not d["name"].endswith(("_Fantasy", "_Nekomimi", "_World"))], out)
        self.find([d.get("hpPlayer") for d in g["difficulty"]], out)
        self.find([g["coins"]["ScoreCoin"]["draw"][0].get("sprite"), g["reticle"]["draw"][0].get("sprite"),
                   g["ScoreManager"]["spriteStarEmpty"].get("sprite"),
                   g["ScoreManager"]["spriteStarCompleted"].get("sprite"),
                   g["PlayerSpecial"]["sprSpecialBar"][0].get("sprite")], out)
        self.find([self.load("hud"), self.load("warning")], out)
        self.find(engine["common"], out)
        return out

    def stage(self, i):
        """the pictures RailGame loads for stage i (see Stage and rail.cpp)"""
        j, out = self.load("stage_%d" % i), {}
        girl = j["girl"]
        for it in girl["draw"]:
            p = it["path"]
            if it.get("sight") or p.startswith(("Photo", "GalleryMode", "MasterAlpha")):
                continue
            if it["size"][0] > 0 and it["size"][1] > 0:
                self.find(it.get("sprite"), out)
        for x in girl["groups"]:
            if x.get("active") is not False:
                self.find([x.get("sprite"), x.get("flash_sprite")], out)
        clips = {"Spike1_CircleLeft_AI", "Spike2_Left_AI", "Spike3_Down_AI", "Spike4_Right_AI", "Spike5_CircleRight_AI"}
        for e in j["enemies"]:
            t = e.get("template", -1)
            if not 0 <= t < len(j["enemy_templates"]) or (e.get("active") is False and e.get("phase") != "boss"):
                continue
            if i <= 12 and "DLC" in (e.get("type") or ""):
                continue
            t = j["enemy_templates"][t]
            for u in t["units"]:
                self.find(u.get("sprite"), out)
                self.find([d.get("sprite") for d in t["draw"]
                           if (d["path"] == u["path"] or d["path"].startswith(u["path"] + "/")) and
                           "shadow" not in (d.get("name") or "").lower() and d.get("active") is not False][:1], out)
            for s in (t.get("anim_chain") or {}).get("states", []):
                if "loop_to" not in s and s.get("clips"):
                    clips.add(s["clips"][0])
        for c in sorted(clips):
            for tr in self.anims.get(c, {}).get("tracks", {}).values():
                self.find([k[1] for k in tr.get("sprites") or []], out)
        self.find([p.get("sprite") for p in j["powerups"]
                   if p.get("trigger") and not (i <= 12 and "DLC" in p["type"])], out)
        return out

    def put(self, names, pack):
        for n in names:
            if n not in self.place:
                self.place[n] = pack
                self.order[pack].append(n)

    def make(self, engine, extra):
        common, menu, cards = self.common(engine), {}, {}
        # the code puts the number of a lens flare together
        flares = ["FUNDO_LENS_FLARE_%d" % i for i in (1, 2, 3)]
        self.find([self.load("start"), self.load("menu"), engine["menu"], flares, sorted(extra)], menu)
        self.find(engine["cards"], cards)
        stages = [self.stage(i) for i in range(STAGES)]
        used = {}
        for s in stages:
            for n in s:
                used[n] = used.get(n, 0) + 1
        self.put([n for n in common if n not in cards or n in used], "common")
        self.put([n for s in stages for n in s if used[n] > 1], "common")
        for i, s in enumerate(stages):
            self.put(s, "stage_%02d" % (i + 1))
        self.put(menu, "menu")
        self.put(cards, "menu")
        self.put(sorted(self.names), "rest")


# ------------------------------------------------------- DXT


def powershell():
    if os.name != "nt":
        return None
    p = os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", "WindowsPowerShell", "v1.0", "powershell.exe")
    return p if os.path.isfile(p) else shutil.which("pwsh")


def encode(files, shell, tmp):
    """files: {path: (w, h)} -> {path: (codec, lz4 flag, unpacked size, bytes, dB)}"""
    raw, bc = tmp / "raw", tmp / "bc"
    out, todo, size, batches = {}, [], 0, []
    for p, (w, h) in files.items():
        if todo and size + w * h * 4 > BATCH:
            batches.append(todo)
            todo, size = [], 0
        todo.append(p)
        size += w * h * 4
    batches.append(todo)

    def quote(p):
        return "'" + str(p).replace("'", "''") + "'"

    def dump(job):
        from PIL import Image
        k, p = job
        with Image.open(p) as im:
            im = im.convert("RGBA")
        name = "%04d@%dx%d" % (k, im.width, im.height)
        (raw / (name + ".rgba")).write_bytes(im.tobytes())
        return p, name
    for n, batch in enumerate(batches, 1):
        for d in (raw, bc):
            shutil.rmtree(d, ignore_errors=True)
            d.mkdir()
        with ThreadPoolExecutor(4) as ex:
            names = list(ex.map(dump, enumerate(batch)))
        cmd = "$ErrorActionPreference='Stop'; Add-Type -Path %s; [Bc]::Run2(%s,%s)" % tuple(
            quote(p) for p in (HERE / "dsw_bc.cs", raw, bc))
        r = subprocess.run([shell, "-NoProfile", "-NonInteractive", "-Command", cmd], capture_output=True, text=True,
                           errors="replace")
        for p, name in names:
            info = bc / (name + ".txt")
            if r.returncode or not info.is_file():
                raise RuntimeError("DXT encoder: " + (r.stderr or r.stdout or "no result").strip()[-1500:])
            codec, full, packed, db = info.read_text().split("\t")
            lz = int(packed) < int(full)
            out[p] = (int(codec), int(lz), int(full), (bc / (name + (".lz4" if lz else ".bc"))).read_bytes(), float(db))
        print("pictures converted: %d of %d" % (len(out), len(files)), flush=True)
    return out


# ------------------------------------------------------- files


def write_packs(dest, plan, paths, sizes, dxt):
    """dest/*.dswp and dest/index.dswi. Two names of one file share its data."""
    files, bodies, rows, stored = [], [], [], {}
    for pack in PACKS:
        body = bytearray(16)
        for n in plan.order[pack]:
            p = paths[n]
            w, h = sizes[p]
            e = dxt.get(p)
            small = plan.place[n] != "rest" and w * h <= SMALL_PIXELS and e and e[4] < SMALL_DB
            png = not e or n in KEEP_PNG or small or (n.startswith("PLAYER_") and plan.place[n] != "rest")
            if (p, png) not in stored:
                codec, lz, size, blob = (0, 0, 0, Path(p).read_bytes()) if png else e[:4]
                body += bytes(-len(body) % 16)
                stored[p, png] = (len(body), len(blob), size or len(blob), w, h, codec, lz, len(files), zlib.crc32(blob))
                body += blob
            rows.append((n.encode(), stored[p, png]))
        files.append((pack + ".dswp").encode())
        bodies.append(body)
    build = 0
    for b in bodies:
        build = zlib.crc32(b, build)
    shutil.rmtree(dest, ignore_errors=True)
    dest.mkdir(parents=True)
    head, table, names = b"", bytearray(), bytearray()
    for f, b in zip(files, bodies):
        b[:16] = struct.pack("<4sIII", b"DSWP", 1, build, len(b))
        (dest / f.decode()).write_bytes(b)
        head += struct.pack("<28sI", f, len(b))
    for n, (off, st, size, w, h, codec, lz, fi, crc) in sorted(rows):
        table += struct.pack("<IIIIHHBBBBII", len(names), off, st, size, w, h, codec, lz, fi, 0, crc, 0)
        names += n + b"\0"
    total = 20 + len(head) + len(table) + len(names)
    (dest / "index.dswi").write_bytes(struct.pack("<4sIIHHI", b"DSWI", 1, build, len(files), len(rows), total) +
                                      head + table + names)
    print("%d pictures in %d packs, %.0f MB, %d as DXT, build %08x" %
          (len(rows), len(files), sum(map(len, bodies)) / 1e6, sum(1 for r in rows if r[1][5]), build))


def verify(dest, names):
    """reads the packs back as the engine does; returns what is wrong"""
    index = (dest / "index.dswi").read_bytes()
    magic, version, build, nfiles, nrows, total = struct.unpack_from("<4sIIHHI", index)
    bad = [] if (magic, version, total) == (b"DSWI", 1, len(index)) else ["index.dswi: wrong header"]
    packs, found = [], []
    for i in range(nfiles):
        f, size = struct.unpack_from("<28sI", index, 20 + 32 * i)
        body = (dest / f.rstrip(b"\0").decode()).read_bytes()
        if len(body) != size or struct.unpack_from("<4sIII", body) != (b"DSWP", 1, build, size):
            bad.append("%s: wrong header" % f.rstrip(b"\0").decode())
        packs.append(body)
    rows = 20 + 32 * nfiles
    for i in range(nrows):
        at, off, st, size, w, h, codec, lz, fi, _, crc, _ = struct.unpack_from("<IIIIHHBBBBII", index, rows + 32 * i)
        at += rows + 32 * nrows
        name = index[at:index.index(b"\0", at)].decode()
        found.append(name)
        blob = packs[fi][off:off + st]
        blocks = ((w + 3) // 4) * ((h + 3) // 4)
        if len(blob) != st or zlib.crc32(blob) != crc or size != {0: size, 1: 8 * blocks, 3: 16 * blocks}[codec]:
            bad.append("%s: damaged" % name)
        elif not lz and st != size or codec == 0 and blob[:4] != b"\x89PNG":
            bad.append("%s: wrong data" % name)
    if found != sorted(names, key=str.encode):
        bad.append("the names in the index are not those of the data folder")
    return bad


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--data", type=Path, help="finished data folder (.../ux0/data/DeepSpaceWaifu)")
    ap.add_argument("--png", action="store_true", help="no DXT, pack the PNGs as they are")
    ap.add_argument("--write-names", type=Path, metavar="FILE",
                    help="only write dsw_engine_names.json from ../../source (for the release)")
    a = ap.parse_args(argv)
    if a.write_names:
        a.write_names.write_text(json.dumps(source_names(HERE.parent.parent / "source")), encoding="utf-8")
        return 0
    if not a.data:
        ap.error("--data is missing")
    from PIL import Image
    Image.MAX_IMAGE_PIXELS = None
    with open(a.data / "manifest.json", encoding="utf-8") as fh:
        paths = {k: str(a.data / v) for k, v in json.load(fh)["textures"].items()}
    extra = {p.stem: str(p) for p in (a.data / "gfx" / "extra").glob("*.png") if p.stem not in paths}
    paths.update(extra)
    sizes = {}
    for p in sorted(set(paths.values())):
        with Image.open(p) as im:
            sizes[p] = im.size
    plan = Plan(a.data, set(paths))
    plan.make(engine_names(), extra)
    shell = None if a.png else powershell()
    if not shell and not a.png:
        print("DXT needs Windows PowerShell: the packs get the PNGs as they are")
    dxt = {}
    if shell:
        with tempfile.TemporaryDirectory(dir=a.data.parent) as tmp:
            dxt = encode(sizes, shell, Path(tmp))
    dest = a.data / "packs"
    write_packs(dest, plan, paths, sizes, dxt)
    bad = verify(dest, paths)
    for b in bad:
        print("! " + b, file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
