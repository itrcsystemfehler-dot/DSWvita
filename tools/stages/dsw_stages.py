#!/usr/bin/env python3
"""dsw_stages.py - convert an AssetRipper export of Deep Space Waifu into stage
data (names and numbers only) for the DSWvita engine.

Usage:
  python dsw_stages.py --export "<...>/ExportedProject" --out <dir> [--stage N ...]

Reads (never writes) the export.  Writes into --out:
  stage_<N>.json  one per stage scene (MainGame_<N>_<Girl>.unity)
  anims.json      AnimationClips used by enemy Animators of the converted stages
  game.json       global data (player, bullets, HUD, sounds, difficulty ...)

Python 3.10+, Pillow (to recognise pictures that share a name).  Contains a small parser for the subset
of YAML that Unity/AssetRipper writes.

Coordinates: canvas units of the stage's world-space Canvas ("Canvas", render
mode 2), Unity convention (y up), in the canvas root space: every RectTransform
chain is resolved up to (not including) the Canvas itself.  The camera holder
"Objects_Moving" is a child of that Canvas, so waypoints / camera positions are
already in the same space (no world conversion).  Camera speeds in the game
are world units/s (CameraMovement uses transform.position); "speed_canvas"
divides by the canvas scale.

Sprites: every reference is written as a key that is unique over the whole
export: safe_name(m_Name) for the first sprite of that name (Sprite .asset files
sorted by path, then image files), safe_name + "_" + GUID prefix for further
sprites with the same name.  dsw_keys.json keeps those keys the same for every
export (see Index._build_keys).  Each file has a "sprite_names" map key -> raw m_Name.
sprites.json maps every key used to the texture file (relative to
ExportedProject/Assets), the crop rect in its pixels (bottom-left origin),
rotation, pivot, border, ppu and the raw m_RD / m_AtlasRD fields.
"""
import argparse, json, math, os, re, sys

# ----------------------------------------------------------------------------
# helpers
# ----------------------------------------------------------------------------

def safe_name(name):
    return re.sub(r"[^A-Za-z0-9_.-]+", "_", name).strip("._")[:80]


def rnd(v, nd=3):
    """round floats recursively (for compact JSON)"""
    if isinstance(v, float):
        if math.isinf(v) or math.isnan(v):
            return None if math.isnan(v) else (1e9 if v > 0 else -1e9)
        r = round(v, nd)
        return 0.0 if r == 0 else r
    if isinstance(v, dict):
        return {k: rnd(x, nd) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [rnd(x, nd) for x in v]
    return v


def dump_json(path, obj):
    with open(path, "w", encoding="utf-8") as fh:
        json.dump(rnd(obj), fh, ensure_ascii=False, separators=(",", ":"))
    return os.path.getsize(path)

# ----------------------------------------------------------------------------
# minimal Unity-YAML parser
# ----------------------------------------------------------------------------

_NUM_INT = re.compile(r"^-?\d+$")
_NUM_FLT = re.compile(r"^-?(\d+\.?\d*|\.\d+)([eE][-+]?\d+)?$")


def _split_top(s, sep=","):
    out, depth, cur, q = [], 0, [], None
    for ch in s:
        if q:
            cur.append(ch)
            if ch == q:
                q = None
            continue
        if ch in "'\"":
            q = ch
        elif ch in "{[":
            depth += 1
        elif ch in "}]":
            depth -= 1
        if ch == sep and depth == 0:
            out.append("".join(cur))
            cur = []
        else:
            cur.append(ch)
    if cur:
        out.append("".join(cur))
    return [x.strip() for x in out if x.strip()]


def scalar(s, key=None):
    s = s.strip()
    if s == "":
        return None
    if s[0] == "{" and s.endswith("}"):
        d = {}
        for part in _split_top(s[1:-1]):
            if ":" in part:
                k, v = part.split(":", 1)
                k = k.strip()
                d[k] = scalar(v, k)
        return d
    if s[0] == "[" and s.endswith("]"):
        return [scalar(x) for x in _split_top(s[1:-1])]
    if s[0] == "'" and s.endswith("'") and len(s) >= 2:
        return s[1:-1].replace("''", "'")
    if s[0] == '"' and s.endswith('"') and len(s) >= 2:
        try:
            return json.loads(s)
        except Exception:
            return s[1:-1]
    if key == "guid":
        return s
    if _NUM_INT.match(s):
        return int(s)
    if _NUM_FLT.match(s):
        return float(s)
    if s in ("Infinity", "+Infinity"):
        return float("inf")
    if s == "-Infinity":
        return float("-inf")
    if s == "NaN":
        return float("nan")
    return s


def _lines_for_parse(raw):
    out = []
    for l in raw:
        if not l.strip():
            continue
        ind = len(l) - len(l.lstrip(" "))
        out.append([ind, l.strip()])
    return out


def _is_seq(c):
    return c == "-" or c.startswith("- ")


def _key_split(c):
    if c.endswith(":") and not c.startswith(("{", "[", "'", '"')):
        return c[:-1], ""
    i = c.find(": ")
    if i > 0 and not c.startswith(("{", "[", "'", '"')):
        return c[:i], c[i + 2:]
    return None, None


def _consume_scalar(L, idx, indent, text):
    """value text may continue on following lines (quoted or plain)."""
    idx += 1
    if text[:1] in "'\"":
        q = text[0]
        while not (len(text) > 1 and text.endswith(q)) and idx < len(L):
            text += " " + L[idx][1]
            idx += 1
    else:
        while idx < len(L) and L[idx][0] > indent and not text.startswith(("{", "[")):
            text += " " + L[idx][1]
            idx += 1
    return text, idx


def _parse_node(L, idx, indent):
    if idx >= len(L):
        return None, idx
    if _is_seq(L[idx][1]) and L[idx][0] == indent:
        return _parse_seq(L, idx, indent)
    return _parse_map(L, idx, indent)


def _parse_map(L, idx, indent):
    d = {}
    while idx < len(L) and L[idx][0] == indent and not _is_seq(L[idx][1]):
        k, rest = _key_split(L[idx][1])
        if k is None:
            idx += 1
            continue
        if rest != "":
            rest, idx = _consume_scalar(L, idx, indent, rest)
            d[k] = scalar(rest, k)
        else:
            idx += 1
            if idx < len(L) and (L[idx][0] > indent or (L[idx][0] == indent and _is_seq(L[idx][1]))):
                d[k], idx = _parse_node(L, idx, L[idx][0])
            else:
                d[k] = None
    return d, idx


def _parse_seq(L, idx, indent):
    items = []
    while idx < len(L) and L[idx][0] == indent and _is_seq(L[idx][1]):
        c = L[idx][1][2:] if L[idx][1] != "-" else ""
        k, rest = _key_split(c) if c else (None, None)
        if k is not None and not c.startswith(("{", "[")):
            L[idx] = [indent + 2, c]
            v, idx = _parse_map(L, idx, indent + 2)
            items.append(v)
        elif c == "":
            idx += 1
            if idx < len(L) and L[idx][0] > indent:
                v, idx = _parse_node(L, idx, L[idx][0])
                items.append(v)
            else:
                items.append(None)
        else:
            c, idx = _consume_scalar(L, idx, indent, c)
            items.append(scalar(c))
    return items, idx


def parse_doc(raw_lines):
    """raw_lines: lines of one document after the '--- !u!' header."""
    L = _lines_for_parse(raw_lines)
    if not L:
        return {}
    v, _ = _parse_map(L, 0, L[0][0])
    if len(v) == 1:
        return next(iter(v.values())) or {}
    return v


_DOC = re.compile(r"^--- !u!(\d+) &(-?\d+)")


def split_docs(path):
    docs = {}
    order = []
    cur = None
    with open(path, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            if line.startswith("--- "):
                m = _DOC.match(line)
                if m:
                    cur = [int(m.group(1)), []]
                    docs[m.group(2)] = cur
                    order.append(m.group(2))
                    continue
            if cur is not None:
                cur[1].append(line.rstrip("\r\n"))
    return docs, order


def _field(raw, name):
    pre = "  " + name + ":"
    for l in raw:
        if l.startswith(pre):
            return l[len(pre):].strip()
    return None


def _fid(v):
    if isinstance(v, dict):
        return str(v.get("fileID", 0))
    return "0"

# ----------------------------------------------------------------------------
# export-wide index: guid -> path, sprites, materials
# ----------------------------------------------------------------------------

UI_DLL = "f5f67c52d1564df4a8936ccd202a3bd8"
UI_FIDS = {-765806418: "Image", 708705254: "Text", 1297475563: "Button",
           1980459831: "CanvasScaler", 1301386320: "GraphicRaycaster",
           1392445389: "EventSystem", -98529514: "RawImage", -1200242548: "Mask",
           -113659843: "Slider", 2109663825: "Toggle", -900027084: "Outline",
           1573420865: "Shadow", -2061169968: "VerticalLayoutGroup",
           -405508275: "HorizontalLayoutGroup", 1741964061: "ContentSizeFitter",
           -1862395651: "Selectable", 1679637790: "GridLayoutGroup"}


IMAGE_EXT = (".png", ".jpg", ".jpeg", ".tga", ".psd", ".bmp", ".exr", ".tif", ".tiff")
_NUM = r"([-\d.eE+]+)"


def _render_data(block, idx):
    """m_RD / m_AtlasRD block text -> dict (texture guid, textureRect, ...)"""
    if not block:
        return None
    tex = re.search(r"\n    texture: \{fileID: (-?\d+)(?:, guid: (\w+))?", block)
    tr = re.search(r"\n    textureRect:\s+serializedVersion: 2\s+x: " + _NUM + r"\s+y: " + _NUM +
                   r"\s+width: " + _NUM + r"\s+height: " + _NUM, block)
    tro = re.search(r"\n    textureRectOffset: \{x: " + _NUM + ", y: " + _NUM + r"\}", block)
    aro = re.search(r"\n    atlasRectOffset: \{x: " + _NUM + ", y: " + _NUM + r"\}", block)
    sr = re.search(r"\n    settingsRaw: (\d+)", block)
    uv = re.search(r"\n    uvTransform: \{x: " + _NUM + ", y: " + _NUM + ", z: " + _NUM + ", w: " + _NUM + r"\}", block)
    raw = int(sr.group(1)) if sr else 0
    g = tex.group(2) if tex and tex.group(1) != "0" else None
    return {"texture_guid": g,
            "textureRect": [float(x) for x in tr.groups()] if tr else None,
            "textureRectOffset": [float(x) for x in tro.groups()] if tro else None,
            "atlasRectOffset": [float(x) for x in aro.groups()] if aro else None,
            "settingsRaw": raw,
            # SpriteSettings bitfield: packed (bit 0), packingMode (bit 1), packingRotation (bits 2-5), meshType (bit 6)
            "packed": raw & 1, "packingMode": (raw >> 1) & 1, "rotation": (raw >> 2) & 15, "meshType": (raw >> 6) & 1,
            "uvTransform": [float(x) for x in uv.groups()] if uv else None}


def _strip_guid(rd):
    if not rd:
        return None
    return {k: v for k, v in rd.items() if k != "texture_guid"}


def load_key_table():
    """dsw_keys.json, or {} if it is not there (keys then follow the export)"""
    p = os.path.join(os.path.dirname(os.path.abspath(__file__)), "dsw_keys.json")
    if not os.path.isfile(p):
        return {}
    with open(p, encoding="utf-8") as fh:
        return json.load(fh)


class Index:
    def __init__(self, export):
        self.export = export
        self.assets = os.path.join(export, "Assets")
        self.guid = {}
        for dp, dn, fn in os.walk(self.assets):
            for f in fn:
                if not f.endswith(".meta"):
                    continue
                p = os.path.join(dp, f)
                try:
                    with open(p, encoding="utf-8", errors="replace") as fh:
                        for line in fh:
                            if line.startswith("guid:"):
                                self.guid[line.split()[1]] = p[:-5]
                                break
                except OSError:
                    pass
        self._sprites = {}
        self._mats = {}
        self._assets = {}
        self.used_sprites = {}
        self._keys = None
        self._images = {}

    # -- unique, deterministic keys over the whole export --------------------
    def _build_keys(self):
        """safe_name(name) for the first sprite/texture of that name (sorted by
        path: Sprite .asset files first, then image files), safe_name + '_' +
        guid prefix for every further one with the same name.

        AssetRipper makes new random GUIDs for every export, but the engine
        knows some of these keys by name. dsw_keys.json (next to this file)
        holds the keys of the export the engine was written for, with a
        fingerprint of each picture, so that every export gets the same keys."""
        groups, order = {}, []
        for _, rel, g, nm in self.key_candidates():
            k = safe_name(nm) or "sprite"
            if k not in groups:
                groups[k] = []
                order.append(k)
            groups[k].append(g)
        known = load_key_table().get("sprites", {})
        keys, taken = {}, {e[0] for v in known.values() for e in v}
        for k in order:
            todo = groups[k]
            if k in known:
                todo = self._known_keys(todo, known[k], keys)
                if todo:
                    print("keys: %d new picture(s) named %s" % (len(todo), k), file=sys.stderr)
            for g in todo:
                x = k
                if x in taken:
                    n = 6
                    while ("%s_%s" % (k, g[:n])) in taken:
                        n += 2
                    x = "%s_%s" % (k, g[:n])
                taken.add(x)
                keys[g] = x
        self._keys = keys

    def key_candidates(self):
        """(0 sprite | 1 image file, path below Assets, guid, name), sorted"""
        cands = []
        for g, p in self.guid.items():
            ext = os.path.splitext(p)[1].lower()
            rel = os.path.relpath(p, self.assets).replace("\\", "/")
            if ext == ".asset":
                try:
                    with open(p, encoding="utf-8", errors="replace") as fh:
                        head = fh.read(800)
                except OSError:
                    continue
                if "--- !u!213 " not in head:
                    continue
                m = re.search(r"\n  m_Name: (.*)", head)
                nm = str(scalar(m.group(1))) if m else os.path.splitext(os.path.basename(p))[0]
                cands.append((0, rel, g, nm))
            elif ext in IMAGE_EXT:
                cands.append((1, rel, g, os.path.splitext(os.path.basename(p))[0]))
        cands.sort()
        return cands

    def _known_keys(self, guids, table, keys):
        """Give the pictures of one name their keys from the table: same pixels
        and geometry first, then same pixels, then same geometry. Returns the
        guids that are not in the table."""
        prints = {g: self.fingerprint(g) for g in guids}
        free, todo = list(table), list(guids)
        for same in (lambda e, f: e[1] == f[0] and e[2] == f[1], lambda e, f: e[1] == f[0],
                     lambda e, f: e[2] == f[1]):
            rest = []
            for g in todo:
                e = next((e for e in free if prints[g][0] and same(e, prints[g])), None)
                if e is None:
                    rest.append(g)
                    continue
                keys[g] = e[0]
                free.remove(e)
            todo = rest
        return todo

    def fingerprint(self, guid):
        """[hash of the visible pixels, geometry] of a sprite or an image file;
        neither depends on GUIDs or file names. Needs Pillow."""
        from dsw_ripper_assets import crop_sprite, pixel_hash
        s = self._sprite_info(guid)
        if not s:
            return [None, None]
        if s["kind"] == "texture":
            img = self._image(self.guid[guid])
            return [pixel_hash(img), "%dx%d" % img.size]
        use = s["atlas_rd"] or s["rd"] or {}
        rect = use.get("textureRect")
        tex = self.guid.get(use.get("texture_guid"))
        geo = ",".join("%.1f" % v for v in (rect or []) + (s["rect"] or []) + [s["ppu"] or 0])
        if not rect or not tex or not os.path.isfile(tex):
            return [None, geo]
        rd = {"rect": rect, "offset": use.get("textureRectOffset") or [0.0, 0.0],
              "settings": use.get("settingsRaw", 0)}
        full = s["rect"] or [0, 0, rect[2], rect[3]]
        return [pixel_hash(crop_sprite(self._image(tex), rd, full[2], full[3])[0]), geo]

    def _image(self, path):
        from PIL import Image
        Image.MAX_IMAGE_PIXELS = None
        if path not in self._images:
            if len(self._images) > 6:
                self._images.clear()
            with Image.open(path) as im:
                self._images[path] = im.convert("RGBA")
        return self._images[path]

    def key_of(self, guid):
        if self._keys is None:
            self._build_keys()
        return self._keys.get(guid) or safe_name(self.name_of(guid) or guid)

    def path(self, guid):
        return self.guid.get(guid)

    def name_of(self, guid):
        p = self.guid.get(guid)
        if not p:
            return None
        return os.path.splitext(os.path.basename(p))[0]

    def rel(self, guid):
        p = self.guid.get(guid)
        return os.path.relpath(p, self.assets).replace("\\", "/") if p else None

    def sprite(self, ref):
        """ref: {'fileID':21300000,'guid':..} -> sprite info dict or None"""
        if not isinstance(ref, dict) or not ref.get("guid"):
            return None
        g = ref["guid"]
        if g not in self._sprites:
            info = self._sprite_info(g)
            if info:
                info["key"] = self.key_of(g)
                info["guid"] = g
            self._sprites[g] = info
        return self._sprites[g]

    def _sprite_info(self, g):
        p = self.guid.get(g)
        info = None
        if p and p.endswith(".asset"):
            try:
                txt = open(p, encoding="utf-8", errors="replace").read()
            except OSError:
                txt = ""
            if "\nSprite:" in txt:
                i_rd = txt.find("\n  m_RD:")
                i_at = txt.find("\n  m_AtlasRD:")
                head = txt[:i_rd] if i_rd > 0 else txt
                nm = re.search(r"\n  m_Name: (.*)", head)
                r = re.search(r"m_Rect:\s+serializedVersion: 2\s+x: ([-\d.eE]+)\s+y: ([-\d.eE]+)\s+width: ([-\d.eE]+)\s+height: ([-\d.eE]+)", head)
                ppu = re.search(r"m_PixelsToUnits: ([-\d.eE]+)", head)
                piv = re.search(r"m_Pivot: \{x: ([-\d.eE]+), y: ([-\d.eE]+)\}", head)
                bd = re.search(r"m_Border: \{x: ([-\d.eE]+), y: ([-\d.eE]+), z: ([-\d.eE]+), w: ([-\d.eE]+)\}", head)
                rd = _render_data(txt[i_rd:i_at] if 0 < i_rd < i_at else txt[i_rd:] if i_rd > 0 else "", self)
                ard = _render_data(txt[i_at:] if i_at > 0 else "", self)
                name = scalar(nm.group(1)) if nm else self.name_of(g)
                use = ard if ard and ard.get("texture_guid") else rd
                info = {"name": str(name),
                        "texture": self.name_of(use["texture_guid"]) if use and use.get("texture_guid") else None,
                        "rect": [float(x) for x in r.groups()] if r else None,
                        "ppu": float(ppu.group(1)) if ppu else None,
                        "pivot": [float(x) for x in piv.groups()] if piv else None,
                        "border": [float(x) for x in bd.groups()] if bd else None,
                        "kind": "sprite", "file": self.rel(g), "rd": rd,
                        "atlas_rd": ard if ard and ard.get("texture_guid") else None,
                        "crop_from": "m_AtlasRD" if use is ard else "m_RD"}
        elif p and os.path.splitext(p)[1].lower() in IMAGE_EXT:
            info = {"name": self.name_of(g), "texture": self.name_of(g), "rect": None, "ppu": None, "pivot": None,
                    "border": None, "kind": "texture", "file": self.rel(g)}
        return info

    def sprite_key(self, ref, names=None):
        s = self.sprite(ref)
        if not s:
            return None
        if names is not None:
            names[s["key"]] = s["name"]
        self.used_sprites[s["key"]] = s
        return s["key"]

    def material_texture(self, ref):
        """material ref -> (material name, main texture name, main texture guid)"""
        if not isinstance(ref, dict) or not ref.get("guid"):
            return None, None, None
        g = ref["guid"]
        if g in self._mats:
            return self._mats[g]
        p = self.guid.get(g)
        res = (self.name_of(g), None, None)
        if p and p.endswith(".mat"):
            try:
                txt = open(p, encoding="utf-8", errors="replace").read()
                m = re.search(r"_MainTex:\s+m_Texture: \{fileID: -?\d+(?:, guid: (\w+))?", txt)
                if m and m.group(1):
                    res = (self.name_of(g), self.name_of(m.group(1)), m.group(1))
            except OSError:
                pass
        self._mats[g] = res
        return res

    def texture_key(self, guid, names=None):
        """plain (non-sprite) texture referenced directly, e.g. by a material"""
        s = self.sprite({"fileID": 2800000, "guid": guid})
        if not s:
            return None
        if names is not None:
            names[s["key"]] = s["name"]
        self.used_sprites[s["key"]] = s
        return s["key"]

    def sprites_json(self):
        out = {}
        for k in sorted(self.used_sprites):
            s = self.used_sprites[k]
            e = {"name": s["name"], "kind": s.get("kind"), "asset": s.get("file")}
            if s.get("kind") == "sprite":
                use = s["atlas_rd"] if s.get("atlas_rd") else s.get("rd")
                e.update({"texture": self.rel(use["texture_guid"]) if use and use.get("texture_guid") else None,
                          "rect": use.get("textureRect") if use else None,
                          "rect_origin": "bottom-left, pixels of the texture file",
                          "rotation": use.get("rotation") if use else 0,
                          "crop_from": s.get("crop_from"),
                          "sprite_rect": s.get("rect"), "pivot": s.get("pivot"), "border": s.get("border"),
                          "ppu": s.get("ppu"),
                          "m_RD": _strip_guid(s.get("rd")), "m_AtlasRD": _strip_guid(s.get("atlas_rd"))})
            else:
                e.update({"texture": s.get("file"), "rect": None})
            out[k] = e
        return out

    def asset_doc(self, guid):
        """first document of a single-doc asset (.asset, .anim)"""
        if guid in self._assets:
            return self._assets[guid]
        p = self.guid.get(guid)
        d = None
        if p and os.path.exists(p):
            docs, order = split_docs(p)
            if order:
                d = parse_doc(docs[order[0]][1])
        self._assets[guid] = d
        return d

# ----------------------------------------------------------------------------
# a parsed scene / prefab
# ----------------------------------------------------------------------------

class Scene:
    def __init__(self, path, idx):
        self.idx = idx
        self.path = path
        self.raw, self.order = split_docs(path)
        self._parsed = {}
        self.go = {}
        self.tr = {}
        for did in self.order:
            cls, raw = self.raw[did]
            if cls == 1:
                comps = []
                on = False
                for l in raw:
                    if l.startswith("  m_Component:"):
                        on = True
                        continue
                    if on:
                        if l.startswith("  - "):
                            m = re.search(r"fileID: (-?\d+)", l)
                            if m:
                                comps.append(m.group(1))
                        else:
                            break
                self.go[did] = {"name": str(scalar(_field(raw, "m_Name") or "") or ""),
                                "active": _field(raw, "m_IsActive") == "1",
                                "tag": _field(raw, "m_TagString"), "comps": comps}
            elif cls in (4, 224):
                d = self.doc(did)
                self.tr[did] = {
                    "rect": cls == 224, "go": _fid(d.get("m_GameObject")),
                    "father": _fid(d.get("m_Father")),
                    "children": [_fid(c) for c in (d.get("m_Children") or [])],
                    "lpos": _v(d.get("m_LocalPosition"), 3), "lrot": _v(d.get("m_LocalRotation"), 4, (0, 0, 0, 1)),
                    "lscale": _v(d.get("m_LocalScale"), 3, (1, 1, 1)),
                    "amin": _v(d.get("m_AnchorMin"), 2, (0.5, 0.5)), "amax": _v(d.get("m_AnchorMax"), 2, (0.5, 0.5)),
                    "apos": _v(d.get("m_AnchoredPosition"), 2), "sdelta": _v(d.get("m_SizeDelta"), 2),
                    "pivot": _v(d.get("m_Pivot"), 2, (0.5, 0.5))}
        self.go_tr = {t["go"]: tid for tid, t in self.tr.items()}
        self._mat = {}
        self._size = {}

    # -- documents
    def doc(self, did):
        did = str(did)
        if did not in self._parsed:
            r = self.raw.get(did)
            self._parsed[did] = parse_doc(r[1]) if r else None
        return self._parsed[did]

    def cls(self, did):
        r = self.raw.get(str(did))
        return r[0] if r else None

    def script_name(self, did):
        d = self.doc(did)
        s = d.get("m_Script") if d else None
        if not isinstance(s, dict):
            return None
        g = s.get("guid")
        if g == UI_DLL:
            return UI_FIDS.get(s.get("fileID"), "UI%s" % s.get("fileID"))
        return self.idx.name_of(g) if g else None

    def comps(self, goid, cls=None, script=None):
        out = []
        for c in self.go.get(goid, {}).get("comps", []):
            k = self.cls(c)
            if k is None:
                continue
            if cls is not None and k != cls:
                continue
            if script is not None and (k != 114 or self.script_name(c) != script):
                continue
            out.append(c)
        return out

    def comp(self, goid, cls=None, script=None):
        c = self.comps(goid, cls, script)
        return c[0] if c else None

    def mb_go(self, did):
        return _fid(self.doc(did).get("m_GameObject"))

    def find_script(self, script):
        res = []
        for did in self.order:
            if self.raw[did][0] == 114 and self.script_name(did) == script:
                res.append(did)
        return res

    # -- hierarchy
    def name(self, tid):
        return self.go.get(self.tr[tid]["go"], {}).get("name", "?")

    def tr_of_go(self, goid):
        return self.go_tr.get(str(goid))

    def tr_of_ref(self, ref):
        """{'fileID':x} pointing to a GO, transform or component -> transform id"""
        f = _fid(ref)
        if f == "0" or f not in self.raw:
            return None
        k = self.raw[f][0]
        if k in (4, 224):
            return f
        if k == 1:
            return self.go_tr.get(f)
        d = self.doc(f)
        return self.go_tr.get(_fid(d.get("m_GameObject"))) if d else None

    def path_of(self, tid, stop=None):
        parts = []
        while tid and tid != "0" and tid in self.tr and tid != stop:
            parts.append(self.name(tid))
            tid = self.tr[tid]["father"]
        return "/".join(reversed(parts))

    def roots(self):
        return [t for t, v in self.tr.items() if v["father"] == "0"]

    def child(self, tid, name):
        for c in self.tr[tid]["children"]:
            if c in self.tr and self.name(c) == name:
                return c
        return None

    def find_path(self, path, start=None):
        parts = path.split("/")
        cands = self.roots() if start is None else [start]
        if start is None:
            cur = [t for t in cands if self.name(t) == parts[0]]
            parts = parts[1:]
        else:
            cur = cands
        for p in parts:
            nxt = []
            for t in cur:
                nxt += [c for c in self.tr[t]["children"] if c in self.tr and self.name(c) == p]
            cur = nxt
        return cur[0] if cur else None

    def walk(self, tid):
        yield tid
        for c in self.tr[tid]["children"]:
            if c in self.tr:
                yield from self.walk(c)

    def active_in(self, tid, stop=None):
        """active state of tid and its ancestors below stop (stop excluded)"""
        while tid and tid != "0" and tid in self.tr and tid != stop:
            if not self.go.get(self.tr[tid]["go"], {}).get("active", True):
                return False
            tid = self.tr[tid]["father"]
        return True

    # -- geometry
    def rect_size(self, tid):
        if tid in self._size:
            return self._size[tid]
        t = self.tr[tid]
        if not t["rect"]:
            s = (0.0, 0.0)
        else:
            f = t["father"]
            ps = self.rect_size(f) if f in self.tr and self.tr[f]["rect"] else (0.0, 0.0)
            s = (ps[0] * (t["amax"][0] - t["amin"][0]) + t["sdelta"][0],
                 ps[1] * (t["amax"][1] - t["amin"][1]) + t["sdelta"][1])
        self._size[tid] = s
        return s

    def anchor_pos(self, tid):
        """local position computed from anchors (for validation)"""
        t = self.tr[tid]
        f = t["father"]
        if not t["rect"] or f not in self.tr or not self.tr[f]["rect"]:
            return None
        ps = self.rect_size(f)
        pp = self.tr[f]["pivot"]
        ax = -pp[0] * ps[0] + ps[0] * (t["amin"][0] + (t["amax"][0] - t["amin"][0]) * t["pivot"][0]) + t["apos"][0]
        ay = -pp[1] * ps[1] + ps[1] * (t["amin"][1] + (t["amax"][1] - t["amin"][1]) * t["pivot"][1]) + t["apos"][1]
        return ax, ay

    def local_mat(self, tid):
        t = self.tr[tid]
        q = t["lrot"]
        ang = 2.0 * math.atan2(q[2], q[3])
        c, s = math.cos(ang), math.sin(ang)
        sx, sy = t["lscale"][0], t["lscale"][1]
        return (c * sx, s * sx, -s * sy, c * sy, t["lpos"][0], t["lpos"][1])

    def mat(self, tid, root):
        """2D affine (a,b,c,d,tx,ty) from tid local space to root local space"""
        key = (tid, root)
        if key in self._mat:
            return self._mat[key]
        if tid == root or tid not in self.tr:
            m = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
        else:
            pm = self.mat(self.tr[tid]["father"], root) if self.tr[tid]["father"] != "0" else (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
            m = _mul(pm, self.local_mat(tid))
        self._mat[key] = m
        return m

    def rect_in(self, tid, root):
        """center, size, rot(deg), flip of tid's rect in root space"""
        w, h = self.rect_size(tid)
        pv = self.tr[tid]["pivot"]
        lc = ((0.5 - pv[0]) * w, (0.5 - pv[1]) * h)
        m = self.mat(tid, root)
        cx = m[0] * lc[0] + m[2] * lc[1] + m[4]
        cy = m[1] * lc[0] + m[3] * lc[1] + m[5]
        sx = math.hypot(m[0], m[1])
        sy = math.hypot(m[2], m[3])
        rot = math.degrees(math.atan2(m[1], m[0]))
        det = m[0] * m[3] - m[1] * m[2]
        flip = det < 0
        if flip:
            # put the mirror on x, keep rotation from the y axis
            rot = math.degrees(math.atan2(-m[2], m[3]))
        return [cx, cy], [w * sx, h * sy], _norm_deg(rot), flip

    def point_in(self, tid, root, p):
        m = self.mat(tid, root)
        return [m[0] * p[0] + m[2] * p[1] + m[4], m[1] * p[0] + m[3] * p[1] + m[5]]

    def scale_in(self, tid, root):
        m = self.mat(tid, root)
        return math.hypot(m[0], m[1]), math.hypot(m[2], m[3])

    def sort_order(self, tid):
        """effective canvas sortingOrder (nearest override canvas)"""
        while tid and tid != "0" and tid in self.tr:
            c = self.comp(self.tr[tid]["go"], cls=223)
            if c:
                d = self.doc(c)
                if d.get("m_OverrideSorting") == 1 or self.tr[tid]["father"] == "0":
                    return d.get("m_SortingOrder", 0)
            tid = self.tr[tid]["father"]
        return 0


def _v(d, n, default=None):
    if not isinstance(d, dict):
        return tuple(default) if default else tuple([0.0] * n)
    keys = "xyzw"[:n]
    return tuple(float(d.get(k, 0) or 0) for k in keys)


def _mul(a, b):
    return (a[0] * b[0] + a[2] * b[1], a[1] * b[0] + a[3] * b[1],
            a[0] * b[2] + a[2] * b[3], a[1] * b[2] + a[3] * b[3],
            a[0] * b[4] + a[2] * b[5] + a[4], a[1] * b[4] + a[3] * b[5] + a[5])


def _norm_deg(a):
    a = (a + 180.0) % 360.0 - 180.0
    return 0.0 if abs(a) < 1e-4 else a


def _col(c):
    if not isinstance(c, dict):
        return None
    return [float(c.get(k, 0) or 0) for k in "rgba"]

# ----------------------------------------------------------------------------
# value cleaning (MonoBehaviour fields -> json)
# ----------------------------------------------------------------------------

SKIP_KEYS = {"m_ObjectHideFlags", "m_PrefabParentObject", "m_PrefabInternal", "m_GameObject",
             "m_Enabled", "m_EditorHideFlags", "m_Script", "m_Name", "m_EditorClassIdentifier",
             "m_CorrespondingSourceObject", "m_PrefabInstance", "m_PrefabAsset", "serializedVersion"}


def clean(v, scn, names, root=None):
    """resolve references: sprite -> key, asset -> name, local object -> path"""
    idx = scn.idx
    if isinstance(v, dict):
        if "fileID" in v and len(v) <= 3 and set(v) <= {"fileID", "guid", "type"}:
            if v.get("guid"):
                s = idx.sprite(v) if v.get("fileID") == 21300000 else None
                if s:
                    return {"sprite": idx.sprite_key(v, names)}
                return {"asset": idx.name_of(v["guid"])}
            f = str(v.get("fileID", 0))
            if f == "0":
                return None
            t = scn.tr_of_ref(v)
            return {"ref": scn.path_of(t, root) if t else f}
        if set(v) == {"r", "g", "b", "a"}:
            return _col(v)
        if set(v) <= {"x", "y", "z", "w"} and v:
            return [float(v[k]) for k in "xyzw" if k in v]
        if "key0" in v and "ctime0" in v:
            return gradient(v)
        if "m_Curve" in v and "m_PreInfinity" in v:
            return [[k.get("time"), k.get("value")] for k in (v.get("m_Curve") or [])]
        return {k: clean(x, scn, names, root) for k, x in v.items() if k not in SKIP_KEYS}
    if isinstance(v, list):
        return [clean(x, scn, names, root) for x in v]
    return v


def mb_fields(scn, did, names, root=None, keep_refs=True):
    d = scn.doc(did) or {}
    out = {}
    for k, v in d.items():
        if k in SKIP_KEYS:
            continue
        cv = clean(v, scn, names, root)
        if not keep_refs and isinstance(cv, dict) and "ref" in cv:
            continue
        out[k] = cv
    return out


def gradient(g):
    nc = int(g.get("m_NumColorKeys", 0) or 0)
    na = int(g.get("m_NumAlphaKeys", 0) or 0)
    ck = [[g["ctime%d" % i] / 65535.0] + _col(g["key%d" % i])[:3] for i in range(nc)]
    ak = [[g["atime%d" % i] / 65535.0, _col(g["key%d" % i])[3]] for i in range(na)]
    return {"color_keys": ck, "alpha_keys": ak, "mode": g.get("m_Mode", 0)}

# ----------------------------------------------------------------------------
# images / draw items
# ----------------------------------------------------------------------------

def image_item(scn, tid, root, names, rel_root=None, extra=None):
    goid = scn.tr[tid]["go"]
    img = scn.comp(goid, script="Image")
    if not img:
        return None
    d = scn.doc(img)
    c, s, r, flip = scn.rect_in(tid, root)
    it = {"name": scn.name(tid), "sprite": scn.idx.sprite_key(d.get("m_Sprite"), names),
          "center": c, "size": s, "rot": r, "color": _col(d.get("m_Color")) or [1, 1, 1, 1]}
    if flip:
        it["flip"] = True
    if d.get("m_PreserveAspect") == 1:
        it["preserveAspect"] = True
    t = d.get("m_Type", 0)
    if t:
        it["type"] = {1: "sliced", 2: "tiled", 3: "filled"}.get(t, t)
        if t == 3:
            it["fill"] = {"method": d.get("m_FillMethod"), "amount": d.get("m_FillAmount"),
                          "origin": d.get("m_FillOrigin"), "clockwise": d.get("m_FillClockwise")}
    mat = d.get("m_Material")
    if isinstance(mat, dict) and mat.get("guid"):
        it["material"] = scn.idx.name_of(mat["guid"])
    if d.get("m_Enabled", 1) != 1:
        it["enabled"] = False
    if not scn.active_in(tid, rel_root):
        it["active"] = False
    so = scn.sort_order(tid)
    if so:
        it["sort"] = so
    if rel_root is not None:
        it["path"] = scn.path_of(tid, rel_root)
    if extra:
        it.update(extra)
    return it


MARKER_SCRIPTS = ("EnemiesTriggerToStart", "EnemiesTriggerToEnd", "WaypointsConfig", "MiniBossActive")


def draw_list(scn, top, root, names, rel_root=None, tagger=None):
    """Images under top in draw order.  Editor-only markers are skipped:
    trigger boxes (their Image is disabled in Start) and disabled Images
    without a sprite (cannon positions)."""
    items = []
    for i, tid in enumerate(scn.walk(top)):
        goid = scn.tr[tid]["go"]
        if any(scn.comp(goid, script=m) for m in MARKER_SCRIPTS):
            continue
        img = scn.comp(goid, script="Image")
        if img and scn.doc(img).get("m_Enabled", 1) != 1 and _fid(scn.doc(img).get("m_Sprite")) == "0":
            continue
        ex = tagger(tid) if tagger else None
        it = image_item(scn, tid, root, names, rel_root, ex)
        if it:
            it["_i"] = i
            items.append(it)
    items.sort(key=lambda x: (x.get("sort", 0), x["_i"]))
    for it in items:
        del it["_i"]
    return items


def box_collider(scn, tid, root, resize_to_rect=False):
    c = scn.comp(scn.tr[tid]["go"], cls=61)
    if c:
        d = scn.doc(c)
        size = _v(d.get("m_Size"), 2)
        if resize_to_rect:
            size = scn.tr[tid]["sdelta"]
        off = _v(d.get("m_Offset"), 2)
        sx, sy = scn.scale_in(tid, root)
        out = {"center": scn.point_in(tid, root, off), "size": [size[0] * sx, size[1] * sy]}
        if d.get("m_Enabled", 1) != 1:
            out["enabled"] = False
        return out
    c = scn.comp(scn.tr[tid]["go"], cls=58)
    if c:
        d = scn.doc(c)
        off = _v(d.get("m_Offset"), 2)
        sx, sy = scn.scale_in(tid, root)
        out = {"center": scn.point_in(tid, root, off), "radius": float(d.get("m_Radius", 0)) * max(sx, sy)}
        if d.get("m_Enabled", 1) != 1:
            out["enabled"] = False
        return out
    return None

# ----------------------------------------------------------------------------
# particles
# ----------------------------------------------------------------------------

def _mm(c):
    if not isinstance(c, dict):
        return None
    st = c.get("minMaxState", 0)
    if st == 3:
        return [c.get("minScalar"), c.get("scalar")]
    return c.get("scalar")


SHAPE_TYPES = {0: "sphere", 1: "sphere_shell", 2: "hemisphere", 3: "hemisphere_shell", 4: "cone", 5: "box",
               6: "mesh", 7: "cone_shell", 8: "cone_volume", 9: "cone_volume_shell", 10: "circle",
               11: "circle_edge", 12: "edge", 13: "mesh_renderer", 14: "skinned_mesh", 15: "box_shell",
               16: "box_edge", 17: "donut", 18: "rectangle", 19: "sprite", 20: "sprite_renderer"}


def _shape(sh):
    r = sh.get("radius")
    if isinstance(r, dict):
        r = r.get("value", _mm(r))
    a = sh.get("arc")
    if isinstance(a, dict):
        a = a.get("value")
    out = {"type": SHAPE_TYPES.get(sh.get("type"), sh.get("type")), "radius": r, "angle": sh.get("angle"),
           "arc": a, "length": sh.get("length")}
    for k, n in (("m_Scale", "scale"), ("m_Position", "position"), ("m_Rotation", "rotation")):
        if isinstance(sh.get(k), dict):
            out[n] = [sh[k].get(c) for c in "xyz"]
    if "boxX" in sh:
        out["scale"] = [sh.get("boxX"), sh.get("boxY"), sh.get("boxZ")]
    return out


def particle_info(scn, tid, root, names):
    goid = scn.tr[tid]["go"]
    ps = scn.comp(goid, cls=198)
    if not ps:
        return None
    d = scn.doc(ps)
    im = d.get("InitialModule") or {}
    em = d.get("EmissionModule") or {}
    sh = d.get("ShapeModule") or {}
    uv = d.get("UVModule") or {}
    sc = im.get("startColor") or {}
    out = {"name": scn.name(tid), "center": scn.point_in(tid, root, (0, 0)),
           "duration": d.get("lengthInSec"), "loop": d.get("looping") == 1,
           "lifetime": _mm(im.get("startLifetime")), "speed": _mm(im.get("startSpeed")),
           "size": _mm(im.get("startSize")), "max": im.get("maxNumParticles"),
           "rate": _mm(em.get("rateOverTime") or em.get("rate")),
           "color": _col(sc.get("maxColor")), "color_min": _col(sc.get("minColor")) if sc.get("minMaxState") in (2, 3) else None,
           "shape": _shape(sh) if sh.get("enabled") else None}
    bursts = em.get("m_Bursts") or []
    if bursts:
        out["bursts"] = [[b.get("time"), _mm(b.get("countCurve")) if isinstance(b.get("countCurve"), dict) else b.get("minCount")] for b in bursts if isinstance(b, dict)]
    if uv.get("enabled"):
        out["tiles"] = [uv.get("tilesX"), uv.get("tilesY")]
        if uv.get("mode") == 1:
            out["uv_sprites"] = [scn.idx.sprite_key(s.get("sprite"), names) for s in (uv.get("sprites") or []) if isinstance(s, dict)]
    r = scn.comp(goid, cls=199)
    if r:
        rd = scn.doc(r)
        out["sort"] = rd.get("m_SortingOrder", 0)
        out["render_mode"] = rd.get("m_RenderMode")
        mats = rd.get("m_Materials") or []
        if mats:
            mn, tx, tg = scn.idx.material_texture(mats[0])
            out["material"] = mn
            out["texture"] = tx
            if tg:
                out["texture_key"] = scn.idx.texture_key(tg, names)
    if not scn.active_in(tid, root):
        out["active"] = False
    return {k: v for k, v in out.items() if v is not None}

# ----------------------------------------------------------------------------
# animator controllers and clips
# ----------------------------------------------------------------------------

class Anims:
    def __init__(self, idx):
        self.idx = idx
        self.ctrl = {}
        self.clips = {}          # clip name -> parsed json
        self.names = {}

    def controller(self, guid):
        if guid in self.ctrl:
            return self.ctrl[guid]
        p = self.idx.path(guid)
        res = None
        if p and p.endswith(".controller") and os.path.exists(p):
            docs, order = split_docs(p)
            P = {k: parse_doc(v[1]) for k, v in docs.items()}
            K = {k: v[0] for k, v in docs.items()}
            states = {}
            for k, d in P.items():
                if K[k] == 1102:
                    mot = d.get("m_Motion") or {}
                    states[k] = {"name": d.get("m_Name"), "speed": d.get("m_Speed", 1),
                                 "motion": mot.get("guid") if isinstance(mot, dict) else None,
                                 "motion_local": _fid(mot) if isinstance(mot, dict) and not mot.get("guid") else None,
                                 "trans": [_fid(t) for t in (d.get("m_Transitions") or [])]}
            trans = {}
            for k, d in P.items():
                if K[k] in (1101, 1109):
                    trans[k] = {"dst": _fid(d.get("m_DstState")), "exit": d.get("m_IsExit") == 1,
                                "has_exit": d.get("m_HasExitTime") == 1, "exit_time": d.get("m_ExitTime"),
                                "dur": d.get("m_TransitionDuration"),
                                "cond": [[c.get("m_ConditionMode"), c.get("m_ConditionEvent"), c.get("m_EventTreshold")] for c in (d.get("m_Conditions") or [])]}
            blend = {}
            for k, d in P.items():
                if K[k] == 206:
                    blend[k] = {"param": d.get("m_BlendParameter"),
                                "children": [[(c.get("m_Motion") or {}).get("guid"), c.get("m_Threshold")] for c in (d.get("m_Childs") or [])]}
            sm_any, default = [], None
            for k, d in P.items():
                if K[k] == 1107:
                    sm_any += [_fid(t) for t in (d.get("m_AnyStateTransitions") or [])]
                    if default is None:
                        default = _fid(d.get("m_DefaultState"))
            params = []
            for k, d in P.items():
                if K[k] == 91:
                    params = [[p.get("m_Name"), p.get("m_Type")] for p in (d.get("m_AnimatorParameters") or [])]
            res = {"name": self.idx.name_of(guid), "states": states, "trans": trans, "any": sm_any,
                   "default": default, "blend": blend, "params": params}
        self.ctrl[guid] = res
        return res

    def _state_clips(self, c, sid):
        st = c["states"].get(sid)
        if not st:
            return []
        if st["motion"]:
            return [self.clip_name(st["motion"])]
        if st["motion_local"] and st["motion_local"] in c["blend"]:
            return [self.clip_name(g) for g, _ in c["blend"][st["motion_local"]]["children"] if g]
        return []

    def chain(self, ctrl_guid, trigger):
        """follow trigger from the default/any state, then unconditional transitions"""
        c = self.controller(ctrl_guid)
        if not c:
            return None
        start = []
        cand = list(c["any"])
        if c["default"] in c["states"]:
            cand += c["states"][c["default"]]["trans"]
        for t in cand:
            tr = c["trans"].get(t)
            if tr and any(cd[1] == trigger for cd in tr["cond"]):
                start.append(tr["dst"])
        if not start and trigger in ("", None):
            start = [c["default"]]
        if not start:
            return {"controller": c["name"], "trigger": trigger, "states": []}
        seq, seen, sid = [], set(), start[0]
        while sid and sid in c["states"] and sid not in seen:
            seen.add(sid)
            st = c["states"][sid]
            nxt, branches = None, []
            for t in st["trans"]:
                tr = c["trans"].get(t)
                if not tr:
                    continue
                if not tr["cond"] and not tr["exit"]:
                    if nxt is None:
                        nxt = tr["dst"]
                        exit_time = tr["exit_time"] if tr["has_exit"] else None
                else:
                    branches.append({"on": [cd[1] for cd in tr["cond"]],
                                     "to": c["states"].get(tr["dst"], {}).get("name")})
            e = {"state": st["name"], "clips": self._state_clips(c, sid), "speed": st["speed"]}
            if nxt:
                e["next_exit_time"] = exit_time
            if branches:
                e["branches"] = branches
            seq.append(e)
            sid = nxt
            if sid in seen:
                seq.append({"loop_to": c["states"][sid]["name"]})
        return {"controller": c["name"], "trigger": trigger, "states": seq}

    def all_clips(self, ctrl_guid):
        c = self.controller(ctrl_guid)
        if not c:
            return []
        out = []
        for sid in c["states"]:
            out += [x for x in self._state_clips(c, sid) if x]
        return out

    def clip_name(self, guid):
        d = self.idx.asset_doc(guid)
        if not d:
            return None
        n = d.get("m_Name") or self.idx.name_of(guid)
        if n not in self.clips:
            self.clips[n] = self._convert(d)
        return n

    def _convert(self, d):
        idx = self.idx
        st = d.get("m_AnimationClipSettings") or {}
        tracks = {}

        def tr(path):
            return tracks.setdefault(path or "", {})

        for fc in d.get("m_FloatCurves") or []:
            keys = (fc.get("curve") or {}).get("m_Curve") or []
            attr = fc.get("attribute") or ""
            kk = [[k.get("time"), k.get("value"), k.get("inSlope"), k.get("outSlope")] for k in keys]
            t = tr(fc.get("path"))
            a = {"m_AnchoredPosition.x": "x", "m_AnchoredPosition.y": "y",
                 "m_LocalPosition.x": "lx", "m_LocalPosition.y": "ly",
                 "localEulerAnglesRaw.z": "rot", "m_LocalEulerAnglesHint.z": "rot",
                 "m_LocalScale.x": "sx", "m_LocalScale.y": "sy",
                 "m_Color.r": "r", "m_Color.g": "g", "m_Color.b": "b", "m_Color.a": "a",
                 "m_Alpha": "alpha", "m_IsActive": "active", "m_Enabled": "enabled",
                 "m_SizeDelta.x": "w", "m_SizeDelta.y": "h", "m_FillAmount": "fill"}.get(attr)
            if a is None:
                if "Euler" in attr and (attr.endswith(".x") or attr.endswith(".y")):
                    continue
                t.setdefault("other", {})[attr] = kk
                continue
            if a == "rot" and "rot" in t:
                continue
            t[a] = kk
        for name, fld in (("m_PositionCurves", "lp"), ("m_EulerCurves", "eu"), ("m_ScaleCurves", "sc")):
            for vc in d.get(name) or []:
                keys = (vc.get("curve") or {}).get("m_Curve") or []
                t = tr(vc.get("path"))
                comp = {"lp": (("lx", "x"), ("ly", "y")), "eu": (("rot", "z"),), "sc": (("sx", "x"), ("sy", "y"))}[fld]
                for dst, ax in comp:
                    if dst in t:
                        continue
                    t[dst] = [[k.get("time"), (k.get("value") or {}).get(ax), (k.get("inSlope") or {}).get(ax),
                               (k.get("outSlope") or {}).get(ax)] for k in keys]
        for pc in d.get("m_PPtrCurves") or []:
            keys = pc.get("curve") or []
            vals = []
            for k in keys:
                v = k.get("value")
                key = idx.sprite_key(v, self.names) if isinstance(v, dict) and v.get("fileID") == 21300000 else None
                vals.append([k.get("time"), key if key else (idx.name_of(v.get("guid")) if isinstance(v, dict) and v.get("guid") else None)])
            tr(pc.get("path"))["sprites"] = vals
        out_tracks = {}
        for path, t in tracks.items():
            o = {}
            if "x" in t or "y" in t:
                o["pos"] = _merge_xy(t.get("x"), t.get("y"))
                o["curves"] = {k: t[k] for k in ("x", "y") if k in t}
                o["linear"] = all(_is_linear(t[k]) for k in ("x", "y") if k in t)
            if "lx" in t or "ly" in t:
                o["lpos"] = _merge_xy(t.get("lx"), t.get("ly"))
            if "rot" in t:
                o["rot"] = [[k[0], k[1]] for k in t["rot"]]
                if not _is_linear(t["rot"]):
                    o.setdefault("curves", {})["rot"] = t["rot"]
            if "sx" in t or "sy" in t:
                o["scale"] = _merge_xy(t.get("sx"), t.get("sy"))
            for k in ("sprites",):
                if k in t:
                    o[k] = t[k]
            col = {k: t[k] for k in ("r", "g", "b", "a", "alpha", "fill", "w", "h") if k in t}
            if col:
                o["color"] = {k: [[x[0], x[1]] for x in v] for k, v in col.items()}
            for k in ("active", "enabled"):
                if k in t:
                    o[k] = [[x[0], x[1]] for x in t[k]]
            if "other" in t:
                o["other"] = {k: [[x[0], x[1]] for x in v] for k, v in t["other"].items()}
            out_tracks[path] = o
        # primary track = animated position with most keys
        prim = None
        for p, o in out_tracks.items():
            if "pos" in o and (prim is None or len(o["pos"]) > len(out_tracks[prim]["pos"])):
                prim = p
        ev = [[e.get("time"), e.get("functionName"), e.get("floatParameter"), e.get("intParameter"),
               e.get("data") or ""] for e in (d.get("m_Events") or [])]
        res = {"length": float(st.get("m_StopTime", 0) or 0) - float(st.get("m_StartTime", 0) or 0),
               "loop": st.get("m_LoopTime") == 1, "rate": d.get("m_SampleRate")}
        if prim is not None:
            res["path"] = prim
            res["pos"] = out_tracks[prim]["pos"]
            for k in ("rot", "scale", "sprites"):
                if k in out_tracks[prim]:
                    res[k] = out_tracks[prim][k]
        if "sprites" not in res:
            for p, o in out_tracks.items():
                if "sprites" in o:
                    res["sprites_path"] = p
                    res["sprites"] = o["sprites"]
                    break
        res["events"] = ev
        res["tracks"] = out_tracks
        return res


def _hermite(k0, k1, t):
    t0, v0, _, o0 = k0
    t1, v1, i1, _ = k1
    dt = t1 - t0
    if dt <= 0:
        return v1
    if o0 is None or i1 is None or math.isinf(o0) or math.isinf(i1):
        return v0
    s = (t - t0) / dt
    h00 = 2 * s ** 3 - 3 * s ** 2 + 1
    h10 = s ** 3 - 2 * s ** 2 + s
    h01 = -2 * s ** 3 + 3 * s ** 2
    h11 = s ** 3 - s ** 2
    return h00 * v0 + h10 * o0 * dt + h01 * v1 + h11 * i1 * dt


def _eval(keys, t):
    if not keys:
        return None
    if t <= keys[0][0]:
        return keys[0][1]
    for a, b in zip(keys, keys[1:]):
        if a[0] <= t <= b[0]:
            return _hermite(a, b, t)
    return keys[-1][1]


def _merge_xy(kx, ky):
    times = sorted(set([k[0] for k in (kx or [])] + [k[0] for k in (ky or [])]))
    return [[t, _eval(kx, t) if kx else None, _eval(ky, t) if ky else None] for t in times]


def _is_linear(keys, eps=1e-3):
    for a, b in zip(keys, keys[1:]):
        dt = b[0] - a[0]
        if dt <= 0:
            continue
        sl = (b[1] - a[1]) / dt
        for s in (a[3], b[2]):
            if s is None or math.isinf(s):
                return False
            if abs(s - sl) > eps * max(1.0, abs(sl)):
                return False
    return True

# ----------------------------------------------------------------------------
# stage conversion
# ----------------------------------------------------------------------------

SHOOT_FLAGS = ["red_MultipleBullets", "red_SingleBullets", "blue_MultipleBullets", "blue_SingleBullets",
               "blue_bulletLayser", "blue_PINGPONG_Bullets", "green_singleBullets", "big_LayserBOSS",
               "divider_Layser", "xvulcan_bullets", "armory_Shoot", "blue_Layser", "red_Layser",
               "bulletTrail", "bulletSmallTrail", "useDogBullets", "randomPositionShoot"]


def shoot_summary(f):
    kinds = [k for k in SHOOT_FLAGS if f.get(k) == 1]
    color = None
    if any(k.startswith("red") for k in kinds):
        color = "red"
    elif any(k.startswith("blue") for k in kinds):
        color = "blue"
    elif any(k.startswith("green") for k in kinds):
        color = "green"
    count, off = None, None
    if f.get("red_MultipleBullets") == 1:
        count, off = f.get("red_quantBullets"), f.get("red_offAngle")
    elif f.get("blue_MultipleBullets") == 1:
        count, off = f.get("blue_quantBullets"), f.get("blue_offAngle")
    elif f.get("bulletSmallTrail") == 1:
        count, off = f.get("smallTrail_quantBullets"), f.get("smallTrail_offAngle")
    elif f.get("big_LayserBOSS") == 1:
        count, off = f.get("bigLaserQnt"), f.get("bigLaserAngle")
    elif f.get("divider_Layser") == 1:
        count, off = f.get("dividerQntShoots"), f.get("dividerAngle")
    elif kinds:
        count = 1
    s = {"kinds": kinds, "color": color, "count": count, "offAngle": off,
         "aimed": f.get("player_isTarget") == 1, "volley": f.get("shoot_isVolley") == 1,
         "volley_count": f.get("quantVolley"), "intervalShot": f.get("intervalShot"),
         "fast": f.get("isBlueFast") == 1, "big": f.get("isBlueBig") == 1,
         "hard_bullet_mult": f.get("hardModeBulletMultiply"), "hard_interval_mult": f.get("hardModeIntervalMultiply"),
         "boss": f.get("isItBoss") == 1}
    if f.get("randomPositionShoot") == 1:
        s["random_angle"] = f.get("minMaxAngle")
    if f.get("xvulcan_bullets") == 1:
        s["xvulcan"] = {"x": f.get("minMax_x"), "y": f.get("minMax_y")}
    if f.get("imgColor") and f.get("imgColor") != [0, 0, 0, 0]:
        s["bullet_color"] = f.get("imgColor")
    return s


RE_IDX = re.compile(r"\s*\(\d+\)$")


def type_name(n):
    return RE_IDX.sub("", n).lstrip("_").strip()


class StageBuilder:
    def __init__(self, scn, index, girl, anims, scene_name):
        self.s = scn
        self.idx = scn.idx
        self.anims = anims
        self.names = {}
        self.index = index
        self.girl_name = girl
        self.scene_name = scene_name
        self.warn = []
        self.canvas = None
        for r in scn.roots():
            c = scn.comp(scn.tr[r]["go"], cls=223)
            if c and scn.doc(c).get("m_RenderMode") == 2 and scn.name(r) == "Canvas":
                self.canvas = r
        if self.canvas is None:
            raise RuntimeError("world-space Canvas not found")
        self.canvas_scale = scn.tr[self.canvas]["lscale"][0]
        self.cam_holder = scn.find_path("Objects_Moving", self.canvas)
        lm = scn.find_script("LoadLevelManager")
        self.llm = scn.doc(lm[0]) if lm else {}

    def ref(self, key):
        return self.s.tr_of_ref(self.llm.get(key)) if self.llm else None

    # ---- waypoints
    def waypoints(self, holder):
        s = self.s
        out = []
        if not holder:
            return out
        for c in s.tr[holder]["children"]:
            if c not in s.tr:
                continue
            wc = s.comp(s.tr[c]["go"], script="WaypointsConfig")
            f = s.doc(wc) if wc else {}
            ctr, _, _, _ = s.rect_in(c, self.canvas)
            sp = float(f.get("speedToNextWaypoint", 1) or 0)
            w = {"name": s.name(c), "pos": ctr, "speed": sp, "speed_canvas": sp / self.canvas_scale,
                 "wait": f.get("timeToStopHere", 0)}
            for k in ("stopOnlyTheFirstTime", "activeBoss", "endStageWhenInThisWaypoint"):
                if f.get(k) == 1:
                    w[k] = True
            out.append(w)
        return out

    # ---- girl
    def girl(self):
        s = self.s
        g = self.ref("girl")
        if g is None:
            cm = s.find_script("GirlsClothesMain")
            g = s.tr_of_go(s.mb_go(cm[0])) if cm else None
        if g is None:
            self.warn.append("girl not found")
            return None
        groups, gid_of, pieces_of = [], {}, {}
        main = s.comp(s.tr[g]["go"], script="GirlsClothesMain")
        order = []
        if main:
            for r in s.doc(main).get("_GirlsClothesGroup") or []:
                t = s.tr_of_ref(r)
                if t:
                    order.append(t)
        for t in s.walk(g):
            if s.comp(s.tr[t]["go"], script="GirlsClothesGroup") and t not in order:
                order.append(t)
        for i, t in enumerate(order):
            gid_of[t] = i
        pid = 0
        piece_of = {}
        for t in order:
            mb = s.comp(s.tr[t]["go"], script="GirlsClothesGroup")
            f = s.doc(mb)
            parts = []
            for r in f.get("clothesParts") or []:
                pt = s.tr_of_ref(r)
                if pt is None:
                    continue
                pmb = s.comp(s.tr[pt]["go"], script="GirlsClothes")
                pf = s.doc(pmb) if pmb else {}
                piece_of[pt] = pid
                p = {"id": pid, "name": s.name(pt), "hp": pf.get("thisHp"),
                     "collider": box_collider(s, pt, self.canvas, pf.get("shoulResizeCollider", 1) == 1),
                     "flash_sprite": None}
                if pf.get("changeParentSprite") == 1:
                    p["changeParentSprite"] = self.idx.sprite_key(pf.get("spriteToChange"), self.names)
                if pf.get("changeColor") == 1:
                    p["changeColor"] = {"normal": _col(pf.get("normalColor")), "damage": _col(pf.get("damageColor"))}
                if _fid(pf.get("skirtToDisable")) != "0":
                    st = s.tr_of_ref(pf.get("skirtToDisable"))
                    p["skirtToDisable"] = s.path_of(st, g) if st else None
                if _fid(pf.get("dependencePart")) != "0":
                    dt = s.tr_of_ref(pf.get("dependencePart"))
                    p["dependencePart"] = s.path_of(dt, g) if dt else None
                if not s.active_in(pt, g):
                    p["active"] = False
                parts.append(p)
                pid += 1
            unlocks = [gid_of.get(s.tr_of_ref(r)) for r in (f.get("whoDepends") or [])]
            grp = {"id": gid_of[t], "name": s.name(t), "hp": f.get("thisHp"),
                   "collider": box_collider(s, t, self.canvas, f.get("autoResizeCollider", 1) == 1),
                   "depends": [], "unlocks": [u for u in unlocks if u is not None],
                   "quantDependences": f.get("quantDependences", 0),
                   "under": f.get("isUnderCloth") == 1, "neverDisable": f.get("neverDisable") == 1,
                   "endGameOnDestroyThis": f.get("endGameOnDestroyThis") == 1,
                   "dateOverOnGentleman": f.get("dateOverOnGentleman") == 1,
                   "whoDependsOnDisable": f.get("whoDependsOnDisable") == 1,
                   "useSight": f.get("useSight") == 1, "flash_time": f.get("animTimes"),
                   "sprite": self.idx.sprite_key(f.get("defaultSprite"), self.names),
                   "flash_sprite": self.idx.sprite_key(f.get("flashSprite"), self.names),
                   "pieces": parts}
            if _fid(f.get("dependencePart")) != "0":
                dt = s.tr_of_ref(f.get("dependencePart"))
                grp["dependencePart"] = s.path_of(dt, g) if dt else None
            if not s.active_in(t, g):
                grp["active"] = False
            groups.append(grp)
        for grp in groups:
            for u in grp["unlocks"]:
                groups[u]["depends"].append(grp["id"])

        def tagger(tid):
            gg, pp, cur = -1, -1, tid
            while cur and cur != "0" and cur in s.tr:
                if pp < 0 and cur in piece_of:
                    pp = piece_of[cur]
                if cur in gid_of:
                    gg = gid_of[cur]
                    break
                if cur == g:
                    break
                cur = s.tr[cur]["father"]
            ex = {"group": gg, "piece": pp}
            if s.comp(s.tr[tid]["go"], script="ClothSight") or "Sight" in s.name(tid):
                ex["sight"] = True
            return ex

        draw = draw_list(s, g, self.canvas, self.names, rel_root=g, tagger=tagger)
        ctr, size, rot, _ = s.rect_in(g, self.canvas)
        gs = s.find_script("GirlSpriteSystem")
        out = {"name": s.name(g), "center": ctr, "size": size, "draw": draw, "groups": groups}
        photo = s.tr_of_ref((s.doc(main) or {}).get("girlPhoto")) if main else None
        if photo:
            out["photo"] = s.name(photo)
        if gs:
            out["sprite_system"] = mb_fields(s, gs[0], self.names, keep_refs=False)
        # other images next to the girl (LensFlare etc.)
        holder = s.tr[g]["father"]
        extra = []
        for c in s.tr[holder]["children"]:
            if c != g and c in s.tr:
                extra += draw_list(s, c, self.canvas, self.names)
        if extra:
            out["extra"] = extra
        return out

    # ---- enemies
    def enemy(self, h, phase):
        s = self.s
        goid = s.tr[h]["go"]
        name = s.name(h)
        ctr = s.point_in(h, self.canvas, (0, 0))
        units = []
        for t in s.walk(h):
            ec = s.comp(s.tr[t]["go"], script="EnemyController")
            if not ec:
                continue
            f = s.doc(ec)
            sprite, shadow = None, False
            for u in s.walk(t):
                img = s.comp(s.tr[u]["go"], script="Image")
                if not img:
                    continue
                d = s.doc(img)
                if "shadow" in s.name(u).lower():
                    shadow = True
                    continue
                if sprite is None and d.get("m_Sprite") and _fid(d.get("m_Sprite")) != "0" and d.get("m_Enabled", 1) == 1:
                    sprite = self.idx.sprite_key(d.get("m_Sprite"), self.names)
            c, sz, r, _ = s.rect_in(t, self.canvas)
            un = {"name": s.name(t), "path": s.path_of(t, h), "hp": f.get("enemyHP"), "score": f.get("thisEnemyScoreValue"),
                  "boss": f.get("isBoss") == 1, "miniboss": f.get("isMiniBoss") == 1,
                  "anim_trigger": f.get("animTriggerToStart") or None, "sprite": sprite, "shadow": shadow,
                  "center": c, "collider": box_collider(s, t, self.canvas)}
            for k in ("stoppedInStage", "isFollowCameraSamePos", "isFollowCameraPosZero", "respawnEnemies",
                      "haveDeathAnimation", "damageToBoss", "isTurret"):
                if f.get(k) == 1:
                    un[k] = True
            if not s.active_in(t, h):
                un["active"] = False
            units.append(un)
        trig = None
        for t in s.walk(h):
            tc = s.comp(s.tr[t]["go"], script="EnemiesTriggerToStart")
            if tc:
                f = s.doc(tc)
                trig = box_collider(s, t, self.canvas) or {}
                trig.update({"name": s.name(t), "delay": f.get("delay", 0)})
                for k in ("isStopped", "isTurret", "isInstantied"):
                    if f.get(k) == 1:
                        trig[k] = True
                bi = s.tr_of_ref(f.get("boxItem"))
                if bi:
                    trig["boxItem"] = s.path_of(bi, h)
                break
        attacks = []
        for t in s.walk(h):
            for sc in s.comps(s.tr[t]["go"], script="ShootEnemySystem"):
                f = mb_fields(s, sc, self.names, keep_refs=False)
                a = shoot_summary(f)
                a["path"] = s.path_of(t, h)
                a["center"] = s.point_in(t, self.canvas, (0, 0))

                attacks.append(a)
        multi = s.comp(goid, script="MultyCannon")
        parts = []
        for t in s.walk(h):
            ch = s.comp(s.tr[t]["go"], script="CannonsHP")
            if ch:
                f = mb_fields(s, ch, self.names, keep_refs=False)
                img = s.comp(s.tr[t]["go"], script="Image")
                c, sz, r, _ = s.rect_in(t, self.canvas)
                parts.append({"name": s.name(t), "path": s.path_of(t, h),
                              "hp": f.get("cannonHP", f.get("hp", f.get("thisHp"))),
                              "center": c, "size": sz, "rot": r,
                              "sprite": self.idx.sprite_key(s.doc(img).get("m_Sprite"), self.names) if img else None,
                              "collider": box_collider(s, t, self.canvas),
                              "active": s.active_in(t, h), "raw": {k: v for k, v in f.items() if not isinstance(v, dict)}})
        anim = None
        an = s.comp(goid, cls=95)
        ctrl_guid = None
        if an:
            cref = s.doc(an).get("m_Controller") or {}
            ctrl_guid = cref.get("guid") if isinstance(cref, dict) else None
        trig_name = next((u["anim_trigger"] for u in units if u["anim_trigger"]), None)
        if ctrl_guid:
            anim = self.anims.chain(ctrl_guid, trig_name)
            self.anims.all_clips(ctrl_guid)   # convert every clip of the controller
        # animators on sub-objects (damage flash, cannon holders)
        sub_anims = []
        for t in s.walk(h):
            if t == h:
                continue
            a2 = s.comp(s.tr[t]["go"], cls=95)
            if a2:
                cref = s.doc(a2).get("m_Controller") or {}
                if isinstance(cref, dict) and cref.get("guid"):
                    sub_anims.append({"path": s.path_of(t, h), "controller": self.idx.name_of(cref["guid"]),
                                      "clips": self.anims.all_clips(cref["guid"])})
        draw = draw_list(s, h, self.canvas, self.names, rel_root=h)
        nodes = {}
        for t in s.walk(h):
            if t != h and s.tr[t]["rect"]:
                nodes[s.path_of(t, h)] = [s.tr[t]["apos"][0], s.tr[t]["apos"][1]]
        main = units[0] if units else {}
        e = {"name": name, "type": type_name(name), "phase": phase, "center": ctr,
             "active": s.active_in(h, s.tr[h]["father"]),
             "sprite": main.get("sprite"), "shadow": main.get("shadow", False),
             "hp": main.get("hp"), "score": main.get("score"), "boss": main.get("boss", False),
             "miniboss": main.get("miniboss", False),
             "trigger": trig, "anim": anim["states"][0]["clips"][0] if anim and anim["states"] and anim["states"][0].get("clips") else None,
             "anim_chain": anim, "units": units, "attack": attacks, "parts": parts,
             "draw": draw}
        if multi:
            e["multy_cannon"] = {k: v for k, v in mb_fields(s, multi, self.names, keep_refs=False).items() if not isinstance(v, (dict, list))}
        if sub_anims:
            e["sub_anims"] = sub_anims
        # initial anchoredPosition of animated nodes (clips write absolute values)
        animated = set()
        if anim:
            for st in anim["states"]:
                for cn in st.get("clips", []):
                    cl = self.anims.clips.get(cn)
                    if cl:
                        animated |= set(cl["tracks"].keys())
        e["anim_nodes"] = {p: v for p, v in nodes.items() if p in animated}
        if "" in animated:
            e["anim_nodes"][""] = list(s.tr[h]["apos"])
        return e

    def enemies(self):
        s = self.s
        out, misc, pw = [], [], []
        for key, phase in (("enemies", "level"), ("boss", "boss")):
            h = self.ref(key)
            if h is None:
                self.warn.append("LoadLevelManager.%s missing" % key)
                continue
            for c in s.tr[h]["children"]:
                if c not in s.tr:
                    continue
                self._classify(c, phase, out, misc, pw)
        refs = s.find_path("Objects_Stopped/[Holder] Enemies/Refs/MiniBosses", self.canvas)
        if refs is None:
            hold = s.find_path("Objects_Stopped", self.canvas)
            if hold:
                for t in s.walk(hold):
                    if s.name(t) == "MiniBosses":
                        refs = t
                        break
        if refs:
            for c in s.tr[refs]["children"]:
                if c in s.tr:
                    self._classify(c, "summon", out, misc, pw)
        sp = []
        for mb in s.find_script("MinibossSpawnPoints"):
            t = s.tr_of_go(s.mb_go(mb))
            sp.append({"name": s.name(t), "path": s.path_of(t, self.canvas),
                       "points": [s.point_in(c, self.canvas, (0, 0)) for c in s.tr[t]["children"] if c in s.tr]})
        return out, misc, pw, sp

    def _classify(self, c, phase, out, misc, pw):
        s = self.s
        has_ec = any(s.comp(s.tr[t]["go"], script="EnemyController") for t in s.walk(c))
        pus = [t for t in s.walk(c) if s.comp(s.tr[t]["go"], script="PowerUpColorClap")]
        name = s.name(c)
        if pus:
            for t in pus:
                img = s.comp(s.tr[t]["go"], script="Image")
                key = self.idx.sprite_key(s.doc(img).get("m_Sprite"), self.names) if img else None
                nm = s.name(t)
                typ = nm.split("PowerUp_")[-1] if "PowerUp_" in nm else (name.lstrip("_").replace("Pw", "", 1) if name.startswith("_Pw") else nm)
                trig = None
                for u in s.walk(c):
                    if s.comp(s.tr[u]["go"], script="EnemiesTriggerToStart"):
                        trig = box_collider(s, u, self.canvas)
                c2, sz, _, _ = s.rect_in(t, self.canvas)
                pw.append({"type": type_name(typ), "carrier": name if has_ec else None, "holder": name,
                           "phase": phase, "center": c2, "size": sz, "sprite": key,
                           "collider": box_collider(s, t, self.canvas), "trigger": trig})
        if has_ec:
            out.append(self.enemy(c, phase))
        elif not pus:
            comps = []
            for t in s.walk(c):
                for cc in s.go[s.tr[t]["go"]]["comps"]:
                    if s.cls(cc) == 114:
                        comps.append(s.script_name(cc))
            misc.append({"name": name, "phase": phase, "center": s.point_in(c, self.canvas, (0, 0)),
                         "scripts": sorted(set(x for x in comps if x and x not in ("Image",))),
                         "collider": box_collider(s, c, self.canvas)})

    # ---- background
    def background(self):
        s = self.s
        out = []
        cam = None
        if self.cam_holder:
            for t in s.walk(self.cam_holder):
                if s.comp(s.tr[t]["go"], cls=20):
                    cam = t
                    break
        if cam is None:
            return out
        for c in s.tr[cam]["children"]:
            if c not in s.tr:
                continue
            nm = s.name(c)
            if nm not in ("BackgroundLerpColor", "Stars") and "Background" not in nm and "Star" not in nm:
                continue
            for t in s.walk(c):
                it = image_item(s, t, self.cam_holder, self.names)
                if it:
                    it["camera"] = True
                    lc = s.comp(s.tr[t]["go"], script="ImageLerpColor")
                    if lc:
                        f = mb_fields(s, lc, self.names, keep_refs=False)
                        it["lerp_color"] = {k: f.get(k) for k in ("gradient", "duration", "isLoop", "random") if k in f}
                    so = s.sort_order(t)
                    it["sort"] = so
                    out.append(it)
                p = particle_info(s, t, self.cam_holder, self.names)
                if p:
                    p["camera"] = True
                    p["kind"] = "particles"
                    p["layer"] = nm
                    r = s.tr[c]["lrot"]
                    p["holder_rot"] = _norm_deg(math.degrees(2 * math.atan2(r[2], r[3])))
                    p["holder_size"] = list(s.rect_size(c))
                    out.append(p)
        return out

    def camera(self):
        s = self.s
        cam = {"start": list(s.tr[self.cam_holder]["lpos"][:2]) if self.cam_holder else None,
               "view": [16, 9], "canvas_scale": self.canvas_scale}
        for t in s.walk(self.cam_holder):
            cc = s.comp(s.tr[t]["go"], cls=20)
            if cc:
                d = s.doc(cc)
                cam.update({"fov": d.get("field of view"), "ortho": d.get("orthographic") == 1,
                            "z": s.tr[t]["lpos"][2], "near": d.get("near clip plane"), "far": d.get("far clip plane")})
                break
        cm = s.find_script("CameraMovement")
        if cm:
            f = mb_fields(s, cm[0], self.names, keep_refs=False)
            cam["movement"] = {k: v for k, v in f.items() if isinstance(v, (int, float, str, bool))}
        return cam

    def free_scroll(self):
        s = self.s
        for mb in s.find_script("EndStageMapAndPlayerReset"):
            d = s.doc(mb)
            if "thisStageMinMaxX" in d:
                x = _v(d.get("thisStageMinMaxX"), 2)
                y = _v(d.get("thisStageMinMaxY"), 2)
                res = {"min": [x[0], y[0]], "max": [x[1], y[1]], "speed": d.get("cameraSpeed"),
                       "space": "Objects_Moving.localPosition (canvas units)", "source": "thisStageMinMax"}
                px, py = d.get("playerMinMaxX"), d.get("playerMinMaxY")
                if isinstance(px, list) and px and isinstance(py, list) and py:
                    # EndStageMapAndPlayerReset uses playerMinMaxX/Y[Go.currentGirl] when the array is not empty
                    lv = [{"min": [a.get("x"), b.get("x")], "max": [a.get("y"), b.get("y")]} for a, b in zip(px, py)]
                    i = self.index if self.index < len(lv) else 0
                    res.update({"min": lv[i]["min"], "max": lv[i]["max"], "source": "playerMinMax[%d]" % i,
                                "per_girl_index": lv,
                                "note": "array indexed by Go.currentGirl at runtime; entry chosen = stage index if in range, else 0 (uncertain)"})
                return res
        return None

    def music(self):
        s = self.s
        res = [{"key": "GameSound*", "when": "stage", "rule": "OnStartGirlStage: random GameSound0..4 (DLC-gated, not the current track)"}]
        b = self.ref("boss")
        if b:
            mt = s.comp(s.tr[b]["go"], script="MainTrackBossSound")
            if mt:
                res.append({"key": s.doc(mt).get("bossSound"), "when": "boss"})
        res.append({"key": "EndBossLevel*", "when": "boss_dead", "rule": "SoundManager.arrEndbossClips random"})
        return res

    def validate(self):
        """count RectTransforms whose stored localPosition disagrees with anchors"""
        s = self.s
        bad, n = 0, 0
        for t in s.walk(self.canvas):
            ap = s.anchor_pos(t)
            if ap is None:
                continue
            n += 1
            lp = s.tr[t]["lpos"]
            if abs(ap[0] - lp[0]) > 0.01 or abs(ap[1] - lp[1]) > 0.01:
                bad += 1
        return {"rects_checked": n, "localpos_vs_anchor_mismatch": bad}

    def build(self):
        s = self.s
        wp = {"intro": self.waypoints(self.ref("initialWaypoint")),
              "level": self.waypoints(self.ref("stageWaypoint")),
              "boss": self.waypoints(self.ref("bossWaypoint")), "boss_loops": True}
        enemies, misc, pw, sp = self.enemies()
        enemies, templates = make_templates(enemies)
        res = {"format": 1, "index": self.index, "girl": self.girl_name, "scene": self.scene_name,
               "space": "canvas root units, y up; Objects_Moving is under the Canvas so camera/waypoints need no conversion; speed = world units/s, speed_canvas = speed/canvas_scale",
               "music": self.music(), "camera": self.camera(), "waypoints": wp,
               "free_scroll": self.free_scroll(), "background": self.background(),
               "girl_layers": self.girl(), "enemies": enemies, "enemy_templates": templates,
               "powerups": pw,
               "miniboss_spawn_points": sp, "triggers_misc": misc,
               "validation": self.validate()}
        res["girl_name"] = self.girl_name
        # the brief names the girl object "girl"; keep the display name as girl_name
        res["girl"] = res.pop("girl_layers")
        if self.warn:
            res["warnings"] = self.warn
        res["sprite_names"] = dict(sorted(self.names.items()))
        return res

TEMPLATE_KEYS = ("units", "attack", "parts", "draw", "anim_chain", "sub_anims", "anim_nodes", "multy_cannon")


def _relative(v, o):
    """shift every 'center' [x,y] by -o (recursive)"""
    if isinstance(v, dict):
        out = {}
        for k, x in v.items():
            if k == "center" and isinstance(x, list) and len(x) == 2:
                out[k] = [x[0] - o[0], x[1] - o[1]]
            else:
                out[k] = _relative(x, o)
        return out
    if isinstance(v, list):
        return [_relative(x, o) for x in v]
    return v


def make_templates(enemies):
    """move the per-type structure of each enemy into a shared template whose
    centers are relative to the enemy holder position ('center' of the enemy)."""
    templates, keymap, out = [], {}, []
    for e in enemies:
        t = {k: e[k] for k in TEMPLATE_KEYS if k in e}
        t = _relative(t, e["center"])
        sig = json.dumps(rnd(t), sort_keys=True)
        if sig not in keymap:
            keymap[sig] = len(templates)
            t2 = {"id": len(templates), "type": e["type"]}
            t2.update(t)
            templates.append(t2)
        e2 = {k: v for k, v in e.items() if k not in TEMPLATE_KEYS}
        e2["template"] = keymap[sig]

        out.append(e2)
    return out, templates

# ----------------------------------------------------------------------------
# game.json
# ----------------------------------------------------------------------------

def prefab_particles(idx, guid, names):
    p = idx.path(guid)
    if not p or not os.path.exists(p):
        return None
    pf = Scene(p, idx)
    res = []
    for r in pf.roots():
        for t in pf.walk(r):
            pi = particle_info(pf, t, r, names)
            if pi:
                res.append(pi)
            it = image_item(pf, t, r, names) if pf.tr[t]["rect"] else None
            if it:
                res.append(it)
            sr = pf.comp(pf.tr[t]["go"], cls=212)
            if sr:
                k = idx.sprite_key(pf.doc(sr).get("m_Sprite"), names)
                if k:
                    res.append({"name": pf.name(t), "sprite": k, "kind": "SpriteRenderer"})
            an = pf.comp(pf.tr[t]["go"], cls=95)
            if an:
                cref = pf.doc(an).get("m_Controller") or {}
                if isinstance(cref, dict) and cref.get("guid"):
                    res.append({"name": pf.name(t), "animator": idx.name_of(cref["guid"])})
    return {"prefab": idx.name_of(guid), "items": res}


def build_game(idx, stage_scene, menu_scene, anims):
    names = {}
    g = {"format": 1}
    s = stage_scene
    canvas = None
    for r in s.roots():
        if s.name(r) == "Canvas":
            canvas = r
    # player bikes
    bikes = {}
    adir = os.path.join(idx.assets, "MonoBehaviour")
    for f in sorted(os.listdir(adir)) if os.path.isdir(adir) else []:
        if f.startswith("PlayerBike_") and f.endswith(".asset"):
            docs, order = split_docs(os.path.join(adir, f))
            d = parse_doc(docs[order[0]][1])
            bikes[f[:-6]] = {k: [idx.sprite_key(x, names) for x in (v or [])] for k, v in d.items()
                             if isinstance(v, list) and k not in SKIP_KEYS}
            bikes[f[:-6]].update({k: v for k, v in d.items() if isinstance(v, int) and k not in SKIP_KEYS})
    g["player_bikes"] = bikes
    pb = s.find_script("PlayerBike")
    if pb:
        g["player_bike_select"] = mb_fields(s, pb[0], names, keep_refs=False)
    # player config
    for nm in ("PlayerMovement", "PlayerShoot", "PlayerSpecial", "PlayerAssistent", "DamageManager",
               "ScoreManager", "PlayerMovementFriction", "PlayerCollider"):
        mbs = s.find_script(nm)
        if mbs:
            f = mb_fields(s, mbs[0], names, keep_refs=False)
            g[nm] = _strip_lists(f)
    # player sprite tree
    sp = s.find_path("Objects_Moving/Objects_MovingGroup/s_Player", canvas) if canvas else None
    if sp:
        g["player_draw"] = local_draw(s, sp, names)
        an = s.comp(s.tr[sp]["go"], cls=95)
        if an:
            g["player_animator"] = idx.name_of((s.doc(an).get("m_Controller") or {}).get("guid"))
    # player bullet prefabs
    pbs = {}
    gdir = os.path.join(idx.assets, "GameObject")
    for f in sorted(os.listdir(gdir)) if os.path.isdir(gdir) else []:
        if f.endswith(".prefab") and (f.startswith("PlayerBullet") or f.startswith("BulletPlayer") or f.startswith("AssistentBullet")):
            pf = Scene(os.path.join(gdir, f), idx)
            info = {"draw": [], "fields": {}}
            for r in pf.roots():
                info["draw"] += draw_list(pf, r, r, names, rel_root=r)
                for t in pf.walk(r):
                    bc = pf.comp(pf.tr[t]["go"], script="BulletPlayerController")
                    if bc:
                        info["fields"] = {k: v for k, v in mb_fields(pf, bc, names, keep_refs=False).items()
                                          if isinstance(v, (int, float, str))}
                    col = box_collider(pf, t, r)
                    if col and "collider" not in info:
                        info["collider"] = col
            pbs[f[:-7]] = info
    g["player_bullet_prefabs"] = pbs
    # player bullets instanced in the scene (speed overrides)
    inst = {}
    for mb in s.find_script("BulletPlayerController"):
        t = s.tr_of_go(s.mb_go(mb))
        path = RE_IDX.sub("", s.path_of(t, canvas))
        d = s.doc(mb)
        key = (path, d.get("bulletspeed"))
        inst.setdefault(key, 0)
        inst[key] += 1
    g["player_bullets_in_scene"] = [{"path": k[0], "bulletspeed": k[1], "count": v} for k, v in inst.items()]
    # enemy bullet pools
    hb = s.find_path("Objects_Moving/Objects_MovingGroup/Holder_BulletEnemy", canvas) if canvas else None
    pools = {}
    if hb:
        for c in s.tr[hb]["children"]:
            if c not in s.tr:
                continue
            kids = [k for k in s.tr[c]["children"] if k in s.tr]
            first = kids[0] if kids else c
            fields = scripts_of(s, first, names)
            varying = {}
            for k2 in kids[1:]:
                for sn, fl in scripts_of(s, k2, names).items():
                    for fk, fv in fl.items():
                        if isinstance(fv, (int, float)) and fields.get(sn, {}).get(fk) != fv:
                            varying.setdefault("%s.%s" % (sn, fk), set()).add(fv)
            if varying:
                for vk, vs in varying.items():
                    sn, fk = vk.split(".", 1)
                    vs.add(fields.get(sn, {}).get(fk))
                fields["_varying_in_pool"] = {k: sorted(x for x in v if x is not None) for k, v in varying.items()}
            col = None
            for t in s.walk(first):
                col = box_collider(s, t, first) or col
                if col:
                    break
            pools[s.name(c)] = {"count": len(kids), "first": s.name(first),
                                "draw": local_draw(s, first, names),
                                "movement": fields, "collider": col}
    g["enemy_bullet_pools"] = pools
    sei = s.find_script("ShootEnemyIndexController")
    if sei:
        f = mb_fields(s, sei[0], names, root=canvas)
        g["enemy_bullet_index"] = {k: (len(v) if isinstance(v, list) else v) for k, v in f.items()}
    # coins / score
    hs = s.find_path("Objects_Moving/Objects_MovingGroup/Holder_Stars", canvas) if canvas else None
    if hs:
        kinds = {}
        for k in s.tr[hs]["children"]:
            if k not in s.tr:
                continue
            tn = type_name(s.name(k))
            if tn not in kinds:
                kinds[tn] = {"count": 0, "first": s.name(k), "draw": local_draw(s, k, names),
                             "scripts": scripts_of(s, k, names)}
            kinds[tn]["count"] += 1
        g["coins"] = kinds
    # explosions
    ce = s.find_script("CallExplosion")
    if ce:
        ex = {}
        for k, v in (s.doc(ce[0]) or {}).items():
            if k not in SKIP_KEYS and isinstance(v, dict) and v.get("guid"):
                ex[k] = prefab_particles(idx, v["guid"], names)
        g["explosions"] = ex
    # reticles
    cs = s.find_script("ClothSight")
    if cs:
        t = s.tr_of_go(s.mb_go(cs[0]))
        g["reticle"] = {"draw": local_draw(s, t, names, root=canvas),
                        "fields": mb_fields(s, cs[0], names, keep_refs=False)}
    # HUD
    hud = s.find_path("Objects_Moving/Objects_MovingGroup/HUD", canvas) if canvas else None
    if hud:
        g["hud_draw"] = draw_list(s, hud, s.tr[hud]["father"], names, rel_root=hud)
    for nm in ("WarningBoss_Main",):
        t = s.find_path("Objects_Moving/Objects_MovingGroup/" + nm, canvas) if canvas else None
        if t:
            g[nm] = draw_list(s, t, s.tr[t]["father"], names, rel_root=t)
    # difficulty
    if menu_scene:
        dm = menu_scene.find_script("DificultyManager")
        if dm:
            arr = (menu_scene.doc(dm[0]) or {}).get("arrDif") or []
            g["difficulty"] = [{"index": i, "name": a.get("name"), "playerLife": a.get("playerLife"),
                                "pointMultiplier": a.get("pointMultiplier"),
                                "hpPlayer": idx.sprite_key(a.get("hpPlayer"), names)} for i, a in enumerate(arr)]
    # sounds
    sm = s.find_script("SoundManager")
    if sm:
        d = s.doc(sm[0])
        g["sounds"] = {"mainTrackVolume": d.get("mainTrackVolume"), "effectsVolume": d.get("effectsVolume"),
                       "effects": {e.get("keyword"): {"clip": idx.name_of((e.get("clip") or {}).get("guid")) if isinstance(e.get("clip"), dict) else None,
                                                      "file": idx.rel((e.get("clip") or {}).get("guid")) if isinstance(e.get("clip"), dict) else None,
                                                      "volume": e.get("volume")} for e in (d.get("arrSoundEffects") or [])},
                       "tracks": {e.get("keywordAudioMainTrack"): {"clip": idx.name_of((e.get("audioMainTrack") or {}).get("guid")),
                                                                   "file": idx.rel((e.get("audioMainTrack") or {}).get("guid")),
                                                                   "dlcType": e.get("dlcType")} for e in (d.get("arrSoundTrack") or [])},
                       "end_boss": [idx.name_of(x.get("guid")) for x in (d.get("arrEndbossClips") or []) if isinstance(x, dict)]}
    g["music_rule"] = "stage: OnStartGirlStage plays 'GameSound'+Random(0,5) (skips current clip and uninstalled DLC tracks); boss: Enemies_BossLevelN MainTrackBossSound.bossSound"
    g["sprite_names"] = dict(sorted(names.items()))
    return g


def local_draw(s, k, names, root=None):
    """draw list of k's subtree including k's own scale/rotation, centered on k
    (root: space whose scale applies, default k's parent)"""
    root = root or s.tr[k]["father"]
    o = s.point_in(k, root, (0, 0))
    return _relative(draw_list(s, k, root, names, rel_root=k), o)


def compact_fields(f):
    """keep scalars, vectors/colors and sprite lists; drop object references"""
    out = {}
    for k, v in f.items():
        if isinstance(v, (int, float, str)) and v != "":
            out[k] = v
        elif isinstance(v, dict) and "sprite" in v:
            out[k] = v["sprite"]
        elif isinstance(v, list) and v and all(isinstance(x, (int, float)) for x in v):
            out[k] = v
        elif isinstance(v, list) and v and all(isinstance(x, dict) and "sprite" in x for x in v if x is not None):
            out[k] = [x["sprite"] if x else None for x in v]
        elif isinstance(v, dict) and ("color_keys" in v):
            out[k] = v
    return out


def scripts_of(s, tid, names):
    """all MonoBehaviours (except UI) on the subtree of tid -> {script: fields}"""
    res = {}
    for t in s.walk(tid):
        for cc in s.go[s.tr[t]["go"]]["comps"]:
            if s.cls(cc) != 114:
                continue
            sn = s.script_name(cc)
            if not sn or sn in UI_FIDS.values():
                continue
            fl = compact_fields(mb_fields(s, cc, names, keep_refs=False))
            if fl:
                res.setdefault(sn, fl)
    return res


def _strip_lists(f, maxlen=64):
    out = {}
    for k, v in f.items():
        if isinstance(v, list) and len(v) > maxlen:
            out[k] = {"count": len(v), "first": v[:3]}
        else:
            out[k] = v
    return out

# ----------------------------------------------------------------------------
# main
# ----------------------------------------------------------------------------

STAGE_RE = re.compile(r"^MainGame_(\d+)_(.+)\.unity$")


def find_scenes(export):
    res, menu = {}, None
    for dp, dn, fn in os.walk(os.path.join(export, "Assets", "Scenes")):
        for f in fn:
            m = STAGE_RE.match(f)
            if m:
                res[int(m.group(1))] = (os.path.join(dp, f), m.group(2), f[:-6])
            elif f == "MainGame_Menu.unity":
                menu = os.path.join(dp, f)
    return res, menu


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--export", required=True, help="AssetRipper ExportedProject directory")
    ap.add_argument("--out", required=True, help="output directory (created)")
    ap.add_argument("--stage", type=int, action="append", help="stage index (repeatable); default all")
    ap.add_argument("--no-game", action="store_true", help="skip game.json")
    a = ap.parse_args(argv)
    export = os.path.abspath(a.export)
    if not os.path.isdir(os.path.join(export, "Assets")):
        ap.error("no Assets folder in --export")
    out = os.path.abspath(a.out)
    if out.startswith(os.path.join(export, "")):
        ap.error("--out must not be inside the export")
    os.makedirs(out, exist_ok=True)
    print("indexing", export, flush=True)
    idx = Index(export)
    anims = Anims(idx)
    scenes, menu_path = find_scenes(export)
    todo = sorted(a.stage) if a.stage else sorted(scenes)
    sizes = {}
    first_scene = None
    for n in todo:
        if n not in scenes:
            print("stage %d: scene not found" % n, file=sys.stderr)
            continue
        path, girl, sname = scenes[n]
        print("stage %d: %s" % (n, sname), flush=True)
        scn = Scene(path, idx)
        sb = StageBuilder(scn, n, girl, anims, sname)
        data = sb.build()
        sizes["stage_%d.json" % n] = dump_json(os.path.join(out, "stage_%d.json" % n), data)
        if first_scene is None:
            first_scene = scn
        else:
            del scn
    # anims.json
    anim_out = {"format": 1,
                "note": "pos keys are [t,x,y] of RectTransform.anchoredPosition of the track path (relative to the Animator object), absolute values, not offsets; x or y null = that axis is not animated. curves: [t,value,inSlope,outSlope] (Unity Hermite). Sprite PPtr curves -> sprite keys. events: [t,function,float,int,string].",
                "clips": anims.clips, "sprite_names": dict(sorted(anims.names.items()))}
    sizes["anims.json"] = dump_json(os.path.join(out, "anims.json"), anim_out)
    if not a.no_game:
        if first_scene is None and scenes:
            k = sorted(scenes)[0]
            first_scene = Scene(scenes[k][0], idx)
        menu = Scene(menu_path, idx) if menu_path else None
        game = build_game(idx, first_scene, menu, anims)
        sizes["game.json"] = dump_json(os.path.join(out, "game.json"), game)
    sp = idx.sprites_json()
    sizes["sprites.json"] = dump_json(os.path.join(out, "sprites.json"),
                                      {"format": 1, "note": "key -> texture file (relative to ExportedProject/Assets), "
                                       "rect [x,y,w,h] in pixels of that file with bottom-left origin, rotation = "
                                       "SpriteSettings packingRotation (0 none, 1 flipH, 2 flipV, 3 rot180, 4 rot90). "
                                       "kind 'texture' = whole image file.", "sprites": sp})
    print("sprites.json: %d keys (%d atlas crops)" % (len(sp), sum(1 for v in sp.values() if v.get("rect"))))
    for k, v in sizes.items():
        print("%-16s %9d bytes" % (k, v))
    return 0


if __name__ == "__main__":
    sys.exit(main())
