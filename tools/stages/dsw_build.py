#!/usr/bin/env python3
"""Deep Space Waifu Vita - builds the complete data folder of the port.

Reads YOUR OWN copy of the PC game and writes everything the VPK loads:

    out/ux0/data/DeepSpaceWaifu/
        manifest.json, assets.txt   list of pictures and sounds
        gfx/ gfx/extra/             pictures
        sfx/ music/ fonts/
        stages/                     20 stages, menus, HUD, boss warning
        packs/                      the same pictures in the Vita's own format
    out/extract-log.txt             everything the steps printed

Usage:
    python dsw_build.py                              searches Steam folders
    python dsw_build.py "D:/Games/Deep Space Waifu"  the game folder
    python dsw_build.py "<...>/ExportedProject"      an AssetRipper export

The game is opened with AssetRipper (https://github.com/AssetRipper/AssetRipper,
GPL-3.0). If it is not found, version 2.0.0 is downloaded from its releases.
Its export is kept in work/ and used again by the next run.
The game itself is only read. Nothing from it belongs in the repository.
"""
import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import socket
import subprocess
import sys
import tarfile
import time
import urllib.error
import urllib.parse
import urllib.request
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(1, str(HERE.parent / "extractor"))  # in the repository; the release has one folder

BUILD_VERSION = "2.0.0"
VITA_DIR = Path("ux0") / "data" / "DeepSpaceWaifu"
STAGES = 20
RIPPER_URL = "https://github.com/AssetRipper/AssetRipper/releases/download/2.0.0/"
RIPPER = {("Windows", "AMD64"): ("AssetRipper_win_x64.zip",
                                 "9a7ef0e7c5c3ea5b90b4e6d855e2d98d5f7ec8c3f9e26fccbc194c6a7b01baf7"),
          ("Linux", "x86_64"): ("AssetRipper_linux_x64.tar.xz", "6f5d4352d36795b944243eb3ec790ec37dbca6d6756e52605bc8616e042d384e")}
FONTS = ("upheavtt", "YeahPapa", "MAGNETOB", "PressStart2P-Regular", "Blogger_Sans-Medium", "ERASBD")
EXTRA = ("intro_room", "splash_bg", "MONEY_RAIN", "CARD_GIRL_10", "CARD_GIRL_11", "CARD_GIRL_12", "CARD_GIRL_21")


class Stop(Exception):
    """a problem the user can read and act on"""


class Log:
    def __init__(self, path):
        path.parent.mkdir(parents=True, exist_ok=True)
        self.file = open(path, "w", encoding="utf-8")

    def __call__(self, text=""):
        try:
            print(text, flush=True)
        except UnicodeEncodeError:  # old Windows consoles
            print(text.encode("ascii", "replace").decode(), flush=True)
        self.file.write(text + "\n")
        self.file.flush()


# ------------------------------------------------------------ the source


def as_export(path):
    """the ExportedProject folder if path is one or holds one"""
    for p in (path, path / "ExportedProject"):
        if (p / "Assets").is_dir() and (p / "ProjectSettings").is_dir():
            return p
    return None


def find_source(arg):
    """-> (export folder or None, game folder or None)"""
    import dsw_extract as dx
    if arg:
        path = Path(arg.strip().strip('"'))
        if not path.exists():
            raise Stop("Not found: %s" % path)
        export = as_export(path)
        if export:
            return export, None
    else:
        path = dx.auto_find_game() or dx.ask_for_game()
        if not path:
            raise Stop("The game was not found. Drag the game folder onto Extract.bat.")
    data = dx.find_data_dir(path)
    if not data:
        raise Stop("%s is neither the game folder nor an AssetRipper export (ExportedProject)." % path)
    return None, data.parent


# ------------------------------------------------------------ AssetRipper


def get_ripper(given, work, log):
    exe = "AssetRipper.GUI.Free" + (".exe" if os.name == "nt" else "")
    if given:
        p = Path(given)
        p = p / exe if p.is_dir() else p
        if not p.is_file():
            raise Stop("AssetRipper not found: %s" % p)
        return p
    for p in (work / "AssetRipper" / exe, HERE / "AssetRipper" / exe):
        if p.is_file():
            return p
    name, digest = RIPPER.get((platform.system(), platform.machine()), (None, None))
    if not name:
        raise Stop("Please get AssetRipper 2.0.0 for this system from https://github.com/AssetRipper/AssetRipper/releases "
                   "and pass its program with --assetripper.")
    log("Downloading AssetRipper 2.0.0 ...")
    archive = work / name
    try:
        with urllib.request.urlopen(RIPPER_URL + name, timeout=60) as r, open(archive, "wb") as f:
            shutil.copyfileobj(r, f)
    except OSError as exc:
        raise Stop("Download failed (%s). Get %s%s yourself and pass the unpacked program with --assetripper."
                   % (exc, RIPPER_URL, name))
    if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        archive.unlink()
        raise Stop("The AssetRipper download is damaged. Please start again.")
    dest = work / "AssetRipper"
    dest.mkdir(exist_ok=True)
    if name.endswith(".zip"):
        with zipfile.ZipFile(archive) as z:
            z.extractall(dest)
    else:
        with tarfile.open(archive) as t:
            t.extractall(dest, filter="data")
    archive.unlink()
    (dest / exe).chmod(0o755)
    return dest / exe


class _NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a, **k):
        return None


def ripper_export(ripper, game, work, log):
    """Runs AssetRipper without its window and lets it export the game."""
    target = work / "export"
    done = work / "export-done.json"
    data = next((p for p in sorted(game.iterdir()) if p.is_dir() and p.name.endswith("_Data")), game)
    stamp = {"game": str(game), "ripper": "2.0.0",
             "files": sum(1 for p in data.rglob("*") if p.is_file()),
             "bytes": sum(p.stat().st_size for p in data.rglob("*") if p.is_file())}
    if done.is_file() and as_export(target) and json.loads(done.read_text(encoding="utf-8")) == stamp:
        log("Using the AssetRipper export of the last run (delete %s to make a new one)" % target)
        return as_export(target)
    done.unlink(missing_ok=True)
    free = shutil.disk_usage(work).free
    need = 4 * stamp["bytes"]
    if free < need:
        raise Stop("Not enough disk space: %.0f GB are free in %s, about %.0f GB are needed."
                   % (free / 1e9, work, need / 1e9))
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    ripper_log = work / "assetripper-log.txt"
    log("Opening the game with AssetRipper. This takes a while, details are in %s" % ripper_log)
    with open(ripper_log, "w", encoding="utf-8") as out:
        # started in its own folder, where it looks for a settings file: there is none, so the defaults apply
        proc = subprocess.Popen([str(ripper.resolve()), "--headless", "--port", str(port)], stdout=out,
                                stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, cwd=str(ripper.resolve().parent))
        try:
            base = "http://127.0.0.1:%d/" % port
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), _NoRedirect)
            for _ in range(120):
                if proc.poll() is not None:
                    raise Stop("AssetRipper did not start, see %s" % ripper_log)
                try:
                    opener.open(base, timeout=5).close()
                    break
                except urllib.error.HTTPError:
                    break  # it answers
                except OSError:
                    time.sleep(1)
            else:
                raise Stop("AssetRipper does not answer, see %s" % ripper_log)

            def post(command, path):
                body = urllib.parse.urlencode({"Path": str(path)}).encode()
                t0 = time.time()
                try:
                    opener.open(base + command, body, timeout=4 * 3600).close()
                except urllib.error.HTTPError as exc:
                    if exc.code not in (301, 302, 303, 307):  # it answers with a redirect
                        raise Stop("AssetRipper: %s failed (%s), see %s" % (command, exc, ripper_log))
                except OSError as exc:
                    raise Stop("AssetRipper stopped during %s (%s), see %s" % (command, exc, ripper_log))
                log("  %s: %.0f min" % (command, (time.time() - t0) / 60))
            post("LoadFolder", game)
            post("Export/UnityProject", target.resolve())
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(20)
                except subprocess.TimeoutExpired:
                    proc.kill()
    export = as_export(target)
    if not export:
        raise Stop("AssetRipper exported nothing, see %s" % ripper_log)
    done.write_text(json.dumps(stamp), encoding="utf-8")
    return export


# ------------------------------------------------------------ the steps


def run_step(title, script, args, log):
    log("")
    log("== " + title)
    t0 = time.time()
    env = dict(os.environ, PYTHONIOENCODING="utf-8", PYTHONUNBUFFERED="1")
    p = subprocess.Popen([sys.executable, str(HERE / script)] + [str(a) for a in args], env=env,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding="utf-8",
                         errors="replace")
    for line in p.stdout:
        log("  " + line.rstrip())
    if p.wait() != 0:
        raise Stop("%s failed (see above and extract-log.txt)" % script)
    log("  done in %.0f s" % (time.time() - t0))


def check(data):
    """What the engine needs but the folder does not have (list of texts)."""
    bad = []

    def load(rel):
        try:
            with open(data / rel, encoding="utf-8") as fh:
                return json.load(fh)
        except (OSError, ValueError) as exc:
            bad.append("%s: %s" % (rel, exc))
            return {}
    man = load("manifest.json")
    tex = man.get("textures", {})
    audio = {k.lower() for part in ("sounds", "music") for k in man.get(part, {})}
    for part in ("textures", "sounds", "music"):
        if not man.get(part):
            bad.append("manifest.json: no " + part)
        bad += ["missing file: " + rel for rel in sorted(set(man.get(part, {}).values()))
                if not (data / rel).is_file()]
    for name in ["game", "anims", "menu", "start", "hud", "warning"] + ["stage_%d" % i for i in range(STAGES)]:
        doc = load("stages/%s.json" % name)
        if name in ("start", "hud", "warning", "menu") and not doc.get("nodes"):
            bad.append("stages/%s.json: no nodes" % name)
        if name == "game":
            # one effect of the original has no clip
            for s in (doc.get("sounds", {}).get("effects") or {}).values():
                c = s.get("clip") if isinstance(s, dict) else None
                if c and re.sub(r"[^A-Za-z0-9_.-]+", "_", c).strip("._").lower() not in audio:
                    bad.append("sound missing: " + c)
    bad += ["picture missing: " + k for k in sorted(load("stages/sprites.json").get("sprites", {})) if k not in tex]
    from dsw_stages import load_key_table
    bad += ["picture missing: " + k for k in sorted(load_key_table().get("others", {})) if k not in tex]
    bad += ["gfx/extra: %s.png missing" % k for k in EXTRA if not (data / "gfx" / "extra" / (k + ".png")).is_file()]
    have = {p.stem for p in (data / "fonts").glob("*.*")} if (data / "fonts").is_dir() else set()
    bad += ["font missing: " + f for f in FONTS if f not in have]
    return bad


def build(export, out, a, log):
    final = out / VITA_DIR
    part = out / "building"  # the old result stays until the new one is complete
    if part.exists():
        shutil.rmtree(part)
    stages = part / "stages"
    part.mkdir(parents=True)
    run_step("1/5 Stages", "dsw_stages.py", ["--export", export, "--out", stages], log)
    run_step("2/5 Menus, HUD and fonts", "dsw_menu.py", ["--export", export, "--out", stages], log)
    run_step("3/5 Pictures, sounds and music", "dsw_ripper_assets.py",
             ["--export", export, "--out", part, "--sprites", stages / "sprites.json"], log)
    run_step("4/5 Intro room, start screen and phone cards", "dsw_extras.py", ["--export", export, "--out", part], log)
    if a.no_packs:
        log("\n== 5/5 Picture packs: left out")
    else:
        run_step("5/5 Picture packs", "dsw_packs.py", ["--data", part], log)
    log("\n== Check")
    bad = check(part)
    for b in bad:
        log("  ! " + b)
    if bad:
        raise Stop("%d things are missing. The unfinished data is in %s." % (len(bad), part))
    if final.exists():
        shutil.rmtree(final)
    final.parent.mkdir(parents=True, exist_ok=True)
    os.replace(part, final)
    files = [p for p in final.rglob("*") if p.is_file()]
    log("  complete: %d files, %.0f MB" % (len(files), sum(p.stat().st_size for p in files) / 1e6))
    return final


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("source", nargs="?", help="game folder or AssetRipper export; default: search Steam")
    ap.add_argument("--out", type=Path, default=Path("out"))
    ap.add_argument("--work", type=Path, default=Path("work"), help="folder for AssetRipper and its export")
    ap.add_argument("--assetripper", help="AssetRipper program or folder (default: download)")
    ap.add_argument("--no-packs", action="store_true", help="single pictures only (the Vita loads slower)")
    a = ap.parse_args()
    a.out, a.work = a.out.resolve(), a.work.resolve()
    log = Log(a.out / "extract-log.txt")
    log("Deep Space Waifu Vita data %s  (Python %s, %s)" % (BUILD_VERSION, platform.python_version(), platform.platform()))
    t0 = time.time()
    try:
        export, game = find_source(a.source)
        if not export:
            log("Game folder: %s" % game)
            a.work.mkdir(parents=True, exist_ok=True)
            export = ripper_export(get_ripper(a.assetripper, a.work, log), game, a.work, log)
        for own in (a.out, a.work):
            if own == export or export in own.parents:
                raise Stop("%s lies inside the export. Please choose another folder." % own)
        log("Export: %s" % export)
        final = build(export, a.out, a, log)
    except Stop as exc:
        log("\nERROR: %s" % exc)
        return 1
    log("\nFinished in %.0f min: %s" % ((time.time() - t0) / 60, final))
    return 0


if __name__ == "__main__":
    sys.exit(main())
