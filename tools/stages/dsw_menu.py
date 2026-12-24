"""dsw_menu.py - menu layout of Deep Space Waifu for the Vita engine.

Reads MainGame_Menu.unity of an AssetRipper export (read-only) and writes
into the stages folder made by dsw_stages.py:

  menu.json     the menu canvas (positions, sizes, sprites, texts, fonts)
                plus the girls table (names, texts, stars needed)
  start.json    the first screen of MainGame_Start: language select, 18+
                disclaimer and the intro, in the same node format
  hud.json      the in-game HUD of the first stage (score, stars, special
                bar, clothes, lives, "skip intro?"), the pause menu and the
                READY?/GO! transition, in the same node format
  warning.json  the boss warning, in the same node format
  sprites.json  the menu's sprite keys are added, so that
                dsw_ripper_assets.py --sprites exports them too
  ../fonts/     the .ttf/.otf fonts the menu uses, copied from the export

With --debug DIR it also writes the full scene dumps (MainGame_Start.json,
MainGame_Menu.json, menu_summary.json) for inspection.

usage: python dsw_menu.py --export <ExportedProject> --out <stages dir>
needs dsw_stages.py next to this file.
"""
import argparse
import collections
import json
import os
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import dsw_stages as d  # noqa: E402

SCENES = ("MainGame_Start.unity", "MainGame_Menu.unity")


def rn(v, nd=2):
    if isinstance(v, float):
        r = round(v, nd)
        return int(r) if r == int(r) else r
    if isinstance(v, (list, tuple)):
        return [rn(x, nd) for x in v]
    if isinstance(v, dict):
        return {k: rn(x, nd) for k, x in v.items()}
    return v


def asset_name(idx, ref):
    if isinstance(ref, dict) and ref.get("guid"):
        if set(ref["guid"]) <= set("0ef"):
            return "builtin:%s" % ref.get("fileID")   # Unity built-in resource (e.g. Arial = 10102)
        return idx.name_of(ref["guid"])
    return None


def ui_kind(doc, fid):
    """name of a built-in UnityEngine.UI component, from its fields"""
    k = set(doc)
    if "m_Sprite" in k and "m_FillMethod" in k or ("m_Sprite" in k and "m_Type" in k):
        return "Image"
    if "m_FontData" in k:
        return "Text"
    if "m_UVRect" in k:
        return "RawImage"
    if "m_OnClick" in k:
        return "Button"
    if "m_Delegates" in k or "delegates" in k:
        return "EventTrigger"
    if "m_Content" in k and "m_Horizontal" in k:
        return "ScrollRect"
    if "m_CellSize" in k:
        return "GridLayoutGroup"
    if "m_ChildForceExpandWidth" in k:
        return {-405508275: "HorizontalLayoutGroup", 1297475563: "VerticalLayoutGroup"}.get(fid, "LayoutGroup")
    if "m_HorizontalFit" in k:
        return "ContentSizeFitter"
    if "m_AspectMode" in k:
        return "AspectRatioFitter"
    if "m_PreferredWidth" in k or "m_MinWidth" in k:
        return "LayoutElement"
    if "m_FirstSelected" in k:
        return "EventSystem"
    if "m_HorizontalAxis" in k:
        return "StandaloneInputModule"
    if "m_IsOn" in k:
        return "Toggle"
    if "m_AllowSwitchOff" in k:
        return "ToggleGroup"
    if "m_FillRect" in k and "m_MinValue" in k:
        return "Slider"
    if "m_HandleRect" in k:
        return "Scrollbar"
    if "m_Options" in k:
        return "Dropdown"
    if "m_TextComponent" in k:
        return "InputField"
    if "m_EffectColor" in k:
        return {-900027084: "Outline", 1573420865: "Shadow"}.get(fid, "Shadow")
    if "m_ShowMaskGraphic" in k:
        return "Mask"
    if "m_UiScaleMode" in k:
        return "CanvasScaler"
    if "m_IgnoreReversedGraphics" in k:
        return "GraphicRaycaster"
    if "m_Navigation" in k:
        return "Selectable"
    if not (k - d.SKIP_KEYS - {"m_PrefabParentObject", "m_PrefabInternal", "m_ObjectHideFlags"}):
        return "RectMask2D"
    return "UI%s" % fid


def calls_in(v, s, root):
    """all UnityEvent persistent calls inside a component document"""
    out = []
    if isinstance(v, dict):
        pc = v.get("m_PersistentCalls")
        if isinstance(pc, dict):
            for c in pc.get("m_Calls") or []:
                t = s.tr_of_ref(c.get("m_Target"))
                a = c.get("m_Arguments") or {}
                arg = None
                mode = c.get("m_Mode")
                if mode == 5:
                    arg = a.get("m_StringArgument")
                elif mode == 3:
                    arg = a.get("m_IntArgument")
                elif mode == 4:
                    arg = a.get("m_FloatArgument")
                elif mode == 6:
                    arg = a.get("m_BoolArgument")
                elif mode == 2:
                    o = a.get("m_ObjectArgument")
                    to = s.tr_of_ref(o) if isinstance(o, dict) and not o.get("guid") else None
                    arg = s.path_of(to) if to else asset_name(s.idx, o)
                tgt_cls = s.cls(d._fid(c.get("m_Target")))
                comp = None
                if tgt_cls == 114:
                    comp = s.script_name(d._fid(c.get("m_Target")))
                elif tgt_cls == 1:
                    comp = "GameObject"
                elif tgt_cls is not None:
                    comp = "cls%s" % tgt_cls
                e = {"target": s.path_of(t, root) if t else None, "comp": comp,
                     "method": c.get("m_MethodName")}
                if arg not in (None, ""):
                    e["arg"] = arg
                out.append(e)
        for k, x in v.items():
            if k != "m_PersistentCalls":
                out += calls_in(x, s, root)
    elif isinstance(v, list):
        for x in v:
            out += calls_in(x, s, root)
    return out


class Dumper:
    def __init__(self, s, anims, names):
        self.s = s
        self.idx = s.idx
        self.anims = anims
        self.names = names
        self.stats = collections.defaultdict(collections.Counter)
        self.controllers = {}

    def controller(self, guid):
        if guid in self.controllers:
            return self.controllers[guid]["name"]
        c = self.anims.controller(guid)
        if not c:
            return self.idx.name_of(guid)
        states = {}
        for sid, st in c["states"].items():
            tr = []
            for t in st["trans"]:
                x = c["trans"].get(t)
                if not x:
                    continue
                e = {"to": c["states"].get(x["dst"], {}).get("name") if not x["exit"] else "<exit>"}
                if x["cond"]:
                    e["on"] = [cd[1] for cd in x["cond"]]
                if x["has_exit"]:
                    e["exit_time"] = rn(x["exit_time"])
                if x["dur"]:
                    e["dur"] = rn(x["dur"])
                tr.append(e)
            states[st["name"]] = {"clips": self.anims._state_clips(c, sid), "speed": st["speed"]}
            if tr:
                states[st["name"]]["trans"] = tr
        anyt = []
        for t in c["any"]:
            x = c["trans"].get(t)
            if x:
                anyt.append({"to": c["states"].get(x["dst"], {}).get("name"), "on": [cd[1] for cd in x["cond"]]})
        self.controllers[guid] = {"name": c["name"],
                                  "default": c["states"].get(c["default"], {}).get("name"),
                                  "params": c["params"], "any_state": anyt, "states": states}
        return c["name"]

    def comp_info(self, cc, tid, root):
        s = self.s
        k = s.cls(cc)
        doc = s.doc(cc) or {}
        en = doc.get("m_Enabled", 1)
        if k == 114:
            scr = doc.get("m_Script") or {}
            builtin = isinstance(scr, dict) and scr.get("guid") == d.UI_DLL
            sn = ui_kind(doc, scr.get("fileID")) if builtin else (s.script_name(cc) or "?")
            self.stats["scripts"][sn] += 1
            e = {"type": sn}
            if sn == "Image" or sn == "RawImage":
                if sn == "Image":
                    e["sprite"] = self.idx.sprite_key(doc.get("m_Sprite"), self.names)
                    if e["sprite"]:
                        self.stats["sprites"][e["sprite"]] += 1
                    t = doc.get("m_Type", 0)
                    if t:
                        e["imgType"] = {1: "sliced", 2: "tiled", 3: "filled"}.get(t, t)
                    if t == 3:
                        e["fill"] = [doc.get("m_FillMethod"), rn(doc.get("m_FillAmount")), doc.get("m_FillOrigin")]
                    if doc.get("m_PreserveAspect") == 1:
                        e["preserveAspect"] = True
                else:
                    e["texture"] = asset_name(self.idx, doc.get("m_Texture"))
                col = d._col(doc.get("m_Color"))
                if col and col != [1, 1, 1, 1]:
                    e["color"] = rn(col, 3)
                m = asset_name(self.idx, doc.get("m_Material"))
                if m:
                    e["material"] = m
                    if sn == "Image" and not e.get("sprite"):
                        # an Image without sprite shows its material's main texture
                        _, _, tg = self.idx.material_texture(doc.get("m_Material"))
                        tk = self.idx.texture_key(tg, self.names) if tg else None
                        if tk:
                            e["mtex"] = tk
                if doc.get("m_RaycastTarget") == 0:
                    e["raycast"] = False
            elif sn == "Text":
                fd = doc.get("m_FontData") or {}
                font = asset_name(self.idx, fd.get("m_Font"))
                self.stats["fonts"][font] += 1
                e.update({"text": doc.get("m_Text"), "font": font, "size": fd.get("m_FontSize"),
                          "style": fd.get("m_FontStyle"), "align": fd.get("m_Alignment"),
                          "color": rn(d._col(doc.get("m_Color")), 3)})
                if fd.get("m_HorizontalOverflow") == 1:
                    e["overflow"] = True
                if fd.get("m_BestFit") == 1:
                    e["bestFit"] = [fd.get("m_MinSize"), fd.get("m_MaxSize")]
                if fd.get("m_LineSpacing", 1) != 1:
                    e["lineSpacing"] = rn(fd.get("m_LineSpacing"))
                if fd.get("m_RichText") == 0:
                    e["rich"] = False
            elif sn == "CanvasScaler":
                e.update({"mode": doc.get("m_UiScaleMode"), "refRes": rn(d._v(doc.get("m_ReferenceResolution"), 2)),
                          "match": doc.get("m_ScreenMatchMode"), "matchWH": rn(doc.get("m_MatchWidthOrHeight")),
                          "scaleFactor": rn(doc.get("m_ScaleFactor")), "refPPU": rn(doc.get("m_ReferencePixelsPerUnit"))})
            elif sn in ("Outline", "Shadow"):
                e.update({"color": rn(d._col(doc.get("m_EffectColor")), 3), "dist": rn(d._v(doc.get("m_EffectDistance"), 2))})
            else:
                if builtin and sn in ("GridLayoutGroup", "HorizontalLayoutGroup", "VerticalLayoutGroup", "LayoutGroup"):
                    pd = doc.get("m_Padding") or {}
                    e["padding"] = [pd.get("m_Left"), pd.get("m_Right"), pd.get("m_Top"), pd.get("m_Bottom")]
                    e["childAlign"] = doc.get("m_ChildAlignment")
                    sp = doc.get("m_Spacing")
                    e["spacing"] = rn(d._v(sp, 2)) if isinstance(sp, dict) else rn(sp)
                    if sn == "GridLayoutGroup":
                        e.update({"cell": rn(d._v(doc.get("m_CellSize"), 2)), "startCorner": doc.get("m_StartCorner"),
                                  "startAxis": doc.get("m_StartAxis"), "constraint": doc.get("m_Constraint"),
                                  "constraintCount": doc.get("m_ConstraintCount")})
                    else:
                        e["expand"] = [doc.get("m_ChildForceExpandWidth"), doc.get("m_ChildForceExpandHeight")]
                        e["control"] = [doc.get("m_ChildControlWidth"), doc.get("m_ChildControlHeight")]
                elif builtin and sn in ("ContentSizeFitter", "AspectRatioFitter", "LayoutElement", "Mask"):
                    e["fields"] = rn({kk: vv for kk, vv in doc.items()
                                      if isinstance(vv, (int, float)) and kk not in d.SKIP_KEYS}, 3)
                if "m_Navigation" in doc or "m_Content" in doc:
                    nav = doc.get("m_Navigation") or {}
                    if nav:
                        e["nav"] = nav.get("m_Mode")
                        for dd in ("Up", "Down", "Left", "Right"):
                            t = s.tr_of_ref(nav.get("m_SelectOn" + dd))
                            if t:
                                e.setdefault("navTo", {})[dd.lower()] = s.path_of(t, root)
                    tr = doc.get("m_Transition")
                    if tr is not None:
                        e["transition"] = tr
                        if tr == 2:
                            sp = doc.get("m_SpriteState") or {}
                            e["spriteState"] = {k2[2:]: self.idx.sprite_key(v, self.names) for k2, v in sp.items()
                                                if isinstance(v, dict) and d._fid(v) != "0"}
                        if tr == 3:
                            at = doc.get("m_AnimationTriggers") or {}
                            e["animTriggers"] = {k2[2:]: v for k2, v in at.items() if isinstance(v, str)}
                        if tr == 1:
                            cb = doc.get("m_Colors") or {}
                            e["colors"] = {k2[2:]: rn(d._col(v), 3) for k2, v in cb.items() if isinstance(v, dict)}
                    if "m_Content" in doc:   # ScrollRect
                        e["scroll"] = {"h": doc.get("m_Horizontal"), "v": doc.get("m_Vertical"),
                                       "movement": doc.get("m_MovementType"), "inertia": doc.get("m_Inertia")}
                        ct = s.tr_of_ref(doc.get("m_Content"))
                        if ct:
                            e["scroll"]["content"] = s.path_of(ct, root)
                    if "m_IsOn" in doc:
                        e["isOn"] = doc.get("m_IsOn")
                    if "m_MinValue" in doc:
                        e["range"] = [doc.get("m_MinValue"), doc.get("m_MaxValue"), doc.get("m_Value")]
                calls = calls_in({kk: vv for kk, vv in doc.items() if kk != "m_Script"}, s, root)
                if calls:
                    e["calls"] = calls
                if not builtin:
                    f = d.mb_fields(s, cc, self.names, root=root, keep_refs=True)
                    f = {kk: vv for kk, vv in f.items() if not (isinstance(vv, dict) and "m_PersistentCalls" in vv)}
                    f = shorten(f)
                    if f:
                        e["fields"] = rn(f, 3)
                elif sn.startswith("UI"):
                    # unknown UI component: list its scalar fields
                    e["fields"] = rn({kk: vv for kk, vv in doc.items()
                                      if isinstance(vv, (int, float, str)) and kk not in d.SKIP_KEYS}, 3)
        elif k == 223:
            e = {"type": "Canvas", "renderMode": doc.get("m_RenderMode"), "sort": doc.get("m_SortingOrder"),
                 "override": doc.get("m_OverrideSorting"), "pixelPerfect": doc.get("m_PixelPerfect"),
                 "planeDist": rn(doc.get("m_PlaneDistance"))}
            cam = s.tr_of_ref(doc.get("m_Camera"))
            if cam:
                e["camera"] = s.path_of(cam)
        elif k == 225:
            e = {"type": "CanvasGroup", "alpha": rn(doc.get("m_Alpha")), "interactable": doc.get("m_Interactable"),
                 "blocks": doc.get("m_BlocksRaycasts")}
        elif k == 95:
            g = (doc.get("m_Controller") or {}).get("guid")
            e = {"type": "Animator", "controller": self.controller(g) if g else None,
                 "updateMode": doc.get("m_UpdateMode")}
            if e["controller"]:
                self.stats["controllers"][e["controller"]] += 1
        elif k == 111:
            clips = [asset_name(self.idx, c) for c in (doc.get("m_Animations") or [])]
            e = {"type": "Animation", "clip": asset_name(self.idx, doc.get("m_Animation")), "clips": clips,
                 "playAuto": doc.get("m_PlayAutomatically")}
        elif k == 82:
            clip = asset_name(self.idx, doc.get("m_audioClip"))
            e = {"type": "AudioSource", "clip": clip, "playOnAwake": doc.get("m_PlayOnAwake"),
                 "loop": doc.get("Loop"), "volume": rn(doc.get("m_Volume"))}
            if clip:
                self.stats["audio"][clip] += 1
        elif k == 212:
            sp = self.idx.sprite_key(doc.get("m_Sprite"), self.names)
            e = {"type": "SpriteRenderer", "sprite": sp, "color": rn(d._col(doc.get("m_Color")), 3),
                 "order": doc.get("m_SortingOrder")}
        elif k == 20:
            e = {"type": "Camera", "ortho": doc.get("orthographic"), "size": rn(doc.get("orthographic size")),
                 "depth": doc.get("m_Depth"), "clear": doc.get("m_ClearFlags"),
                 "bg": rn(d._col(doc.get("m_BackGroundColor")), 3)}
        elif k == 198:
            e = {"type": "ParticleSystem"}
            r = s.comp(s.tr[tid]["go"], cls=199)
            if r:
                mats = [asset_name(self.idx, m) for m in (s.doc(r).get("m_Materials") or [])]
                e["materials"] = mats
        elif k in (61, 58, 60, 70):
            e = {"type": {61: "BoxCollider2D", 58: "CircleCollider2D", 60: "PolygonCollider2D", 70: "CapsuleCollider2D"}[k]}
        elif k in (4, 224, 222, 199):
            return None
        else:
            e = {"type": "cls%s" % k}
        if en == 0:
            e["enabled"] = False
        return e

    def node(self, tid, root):
        s = self.s
        t = s.tr[tid]
        g = s.go.get(t["go"], {})
        n = {"n": g.get("name")}
        if not g.get("active", True):
            n["on"] = False
        if g.get("tag") not in (None, "Untagged"):
            n["tag"] = g.get("tag")
        if t["rect"]:
            rt = {"amin": rn(t["amin"], 3), "amax": rn(t["amax"], 3), "pos": rn(t["apos"]), "sd": rn(t["sdelta"])}
            if t["pivot"] != (0.5, 0.5):
                rt["pivot"] = rn(t["pivot"], 3)
            rt["size"] = rn(s.rect_size(tid))
            n["rt"] = rt
        else:
            n["pos"] = rn(t["lpos"], 3)
        if t["lscale"] != (1.0, 1.0, 1.0):
            n["scale"] = rn(t["lscale"], 3)
        q = t["lrot"]
        if abs(q[2]) > 1e-6 or abs(q[0]) > 1e-6 or abs(q[1]) > 1e-6:
            import math
            n["rotZ"] = rn(math.degrees(2.0 * math.atan2(q[2], q[3])))
        comps = []
        for cc in g.get("comps", []):
            ci = self.comp_info(cc, tid, root)
            if ci:
                comps.append(ci)
        if comps:
            n["c"] = comps
        ch = [self.node(c, root) for c in t["children"] if c in s.tr]
        if ch:
            n["ch"] = ch
        return n


def shorten(f, maxlen=40):
    out = {}
    for k, v in f.items():
        if isinstance(v, list) and len(v) > maxlen:
            out[k] = {"count": len(v), "first": v[:5]}
        elif isinstance(v, str) and len(v) > 400:
            out[k] = v[:400] + "..."
        else:
            out[k] = v
    return out


def girls_table(s, names):
    """GirlsManager.arrWorlds -> GirlsConfig ScriptableObjects (unlock rules, sprites, English texts)."""
    idx = s.idx
    out = []
    for mb in s.find_script("GirlsManager"):
        for w, world in enumerate((s.doc(mb) or {}).get("arrWorlds") or []):
            for i, ref in enumerate(world.get("girls") or []):
                g = (ref or {}).get("guid")
                a = idx.asset_doc(g) if g else None
                if not a:
                    out.append({"world": w, "index": i, "missing": True})
                    continue
                mat = a.get("arrCardsHDMat")
                mt = idx.material_texture(mat) if isinstance(mat, dict) and mat.get("guid") else None

                def first(k):
                    v = a.get(k) or []
                    return v[0] if v else None
                e = {"world": w, "index": i, "asset": idx.name_of(g), "girlName": a.get("girlName"),
                     "achievKey": a.get("girlAchievKey"), "saveIndex": a.get("saveIndex"),
                     "girlOrder": a.get("girlOrder"), "qntGirlOnStage": a.get("qntGirlOnStage"),
                     "useOnCards": a.get("useOnCards"), "useOnGalleryMode": a.get("useOnGalleryMode"),
                     "useOnMap": a.get("useOnMap"), "isPlayable": a.get("isPlayable"),
                     "isItUnlocked_default": a.get("isItUnlocked"), "qntStarsToUnlock": a.get("qntStarsToUnlock"),
                     "unlockByStars": a.get("unlockByStars"), "useDlcStars": a.get("useDlcStars"),
                     "canBeUnlocked_default": a.get("canBeUnlocked"),
                     "cardMaterial": mt[0] if mt else None, "cardTexture": mt[1] if mt else None,
                     "selectorSprite": idx.sprite_key(a.get("girlSelectorSprite"), names),
                     "logo": idx.sprite_key(a.get("logo"), names), "spriteLoad": a.get("spriteLoad"),
                     "isBonusStage": a.get("isBonusStage"), "dlcType": a.get("dlcType"),
                     "isFlashlightOn": a.get("isFlashlightOn"),
                     "bloodType_en": first("arrGirlBloodType"), "job_en": first("arrGirlJob"),
                     "tag_en": first("arrGirlTag"),
                     "description_en": first("arrGirlDescription")}
                out.append(e)
    return out


def find(export, name):
    for dp, dn, fn in os.walk(os.path.join(export, "Assets")):
        if name in fn:
            return os.path.join(dp, name)
    return None


# ------------------------------------------------------------ compact output

# Subtrees the Vita menu does not use (links, particles, hidden debug parts).
SKIP_NODES = {"OtherGamesLinks", "Particles_MenuStart", "Particles_LevelSelect",
              "Graphics", "GirlsSelector", "GirlsSelector_Horizontal"}
FONTS = ("upheavtt", "YeahPapa", "MAGNETOB", "PressStart2P-Regular", "Blogger_Sans-Medium",
         "ERASBD")  # ERASBD: clothes HP number in the stages


# ScriptableSkinManager of the main game (filled by skin_table): the scene
# often holds another skin's sprite (Fantasy, Flat Justice ...), which the
# game swaps on start for nodes with SkinCheck_Sprite / _Mat / _AnimTrigger.
SKIN = {"sprites": {}, "materials": {}, "triggers": {}}


def skin_table(idx, names):
    sk = {"sprites": {}, "materials": {}, "triggers": {}}
    g = next((k for k, v in idx.guid.items() if v.endswith(os.sep + "ScriptableSkinManager.asset")), None)
    doc = (idx.asset_doc(g) if g else None) or {}
    for entry in doc.get("listSprites") or []:
        keys = [idx.sprite_key(x, names) for x in entry.get("sprite") or []]
        if keys and keys[0]:
            for k in keys[1:]:
                if k and k != keys[0]:
                    sk["sprites"][k] = keys[0]   # index 0 is the main game skin
    for entry in doc.get("listMats") or []:
        mats = entry.get("mats") or []
        if not mats:
            continue
        main = idx.material_texture(mats[0])
        tex = idx.texture_key(main[2], names) if main and main[2] else None
        for m in mats[1:]:
            other = idx.material_texture(m)
            if other and other[0] and other[0] != main[0]:
                sk["materials"][other[0]] = {"material": main[0], "texture": tex}
    for entry in doc.get("listTriggers") or []:
        tr = entry.get("triggers") or []
        for t in tr[1:]:
            if t and t != tr[0]:
                sk["triggers"][t] = tr[0]
    return sk


# Materials whose look comes from a shader effect: their texture alone looks wrong.
EFFECT_MATERIALS = ("Prismatic", "Distortion", "Glitch", "Blur", "KOBOLD")


def ref_path(v):
    """scene reference -> path for Ui::find ("MainMenu/...", "UnlockGirl/...")"""
    r = v.get("ref") if isinstance(v, dict) else None
    if not isinstance(r, str):
        return None
    for pre in ("Canvas/Menu/", "Canvas/Objects_Moving/Events/"):
        if r.startswith(pre):
            return r[len(pre):]
    return None


def sprite_list(lst):
    return [(x.get("sprite") or "") if isinstance(x, dict) else "" for x in (lst or [])]


def script_fx(o, t, fl):
    """the small script driven animations of the menu -> keys the engine plays"""
    if t == "ShootSpriteChanger" and fl.get("shootSprite"):
        o["frames"] = {"dt": fl.get("timeChange", 0.1), "loop": fl.get("loop", 1),
                       "hide": fl.get("disableOnEnd", 0), "sp": sprite_list(fl.get("shootSprite"))}
    elif t == "ImageLerpColor" and isinstance(fl.get("gradient"), dict):
        g = fl["gradient"]
        o["lerp"] = {"ck": g.get("color_keys") or [], "ak": g.get("alpha_keys") or [],
                     "d": fl.get("duration", 1), "loop": fl.get("isLoop", 1)}
    elif t == "BtnAnimations_ScaleCurve":
        mx, my = fl.get("minMaxX") or [1, 1], fl.get("minMaxY") or [1, 1]
        o["bscale"] = [mx[-1], my[-1]]
        tp = ref_path(fl.get("transf"))
        if tp:
            o["bscale_to"] = tp
    elif t == "BtnAnimations_Sprite":
        o["bsprite"] = {"to": ref_path(fl.get("imgSprite")), "sp": sprite_list(fl.get("sprites"))}
    elif t == "BtnAnimations_Color" and fl.get("colors"):
        o["bcolor"] = {"to": ref_path(fl.get("imgSprite")), "c": fl.get("colors")}
    elif t == "UiMiddlePrismAnim":
        o["uv"] = fl.get("v2Speed") or [0, 0]


def compact(n):
    """one node of the dump -> the small form the Vita engine reads"""
    if n.get("n") in SKIP_NODES:
        return None
    types = [c.get("type") for c in n.get("c", [])]
    if "ParticleSystem" in types:
        return None
    o = {"n": n.get("n")}
    mtex = None
    if n.get("on") is False:
        o["on"] = 0
    rt = n.get("rt")
    if rt:
        o["p"] = rt.get("pos", [0, 0])
        o["s"] = rt.get("size", [0, 0])
        if rt.get("amin") != rt.get("amax") or rt.get("amin") not in (None, [0.5, 0.5]):
            o["am"] = [rt.get("amin"), rt.get("amax")]
        if rt.get("pivot"):
            o["pv"] = rt["pivot"]
    else:
        p = n.get("pos") or [0, 0, 0]
        o["p"] = p[:2]
    sc = n.get("scale")
    if sc:
        o["k"] = sc[:2]
    if n.get("rotZ"):
        o["r"] = n["rotZ"]
    skin = any(t and t.startswith("SkinCheck_") for t in types)
    for c in n.get("c", []):
        t = c.get("type")
        if t == "Image" and c.get("enabled", True):
            o["img"] = c.get("sprite") or ""
            if skin:
                o["img"] = SKIN["sprites"].get(o["img"], o["img"])
            mat = c.get("material") or ""
            if skin and mat in SKIN["materials"]:
                m = SKIN["materials"][mat]
                if not o["img"] and m.get("texture"):
                    mtex = (m["texture"], m["material"])
            elif not o["img"] and c.get("mtex"):
                mtex = (c["mtex"], mat)
            if c.get("color"):
                o["col"] = c["color"]
            if c.get("fill"):
                o["fill"] = c["fill"][1]
        elif t == "Text" and c.get("enabled", True):
            txt = c.get("text")
            o["t"] = {"t": "" if txt is None else str(txt), "f": c.get("font"), "z": c.get("size"),
                      "a": c.get("align"), "c": c.get("color")}
            if c.get("lineSpacing"):
                o["t"]["ls"] = c["lineSpacing"]
            if c.get("overflow"):
                o["t"]["ho"] = 1
        elif t in ("Outline", "Shadow") and c.get("enabled", True) and "t" in o:
            o["t"]["o"] = c.get("color")
        elif t == "CanvasGroup" and c.get("alpha", 1) != 1:
            o["a"] = c.get("alpha")
        elif t == "Mask":
            o["mask"] = 1
            if not (c.get("fields") or {}).get("m_ShowMaskGraphic", 1):
                o.pop("img", None)
        elif t == "Button":
            o["btn"] = 1
            nav = {k[0]: ref_path({"ref": v}) for k, v in (c.get("navTo") or {}).items()}
            nav = {k: v for k, v in nav.items() if v}
            if nav:
                o["nav"] = nav   # explicit neighbours (u/d/l/r), used on the world map
        elif t == "SpriteRenderer" and c.get("enabled", True) and "img" not in o:
            o["img"] = c.get("sprite") or ""
            if c.get("color") and c["color"] != [1, 1, 1, 1]:
                o["col"] = c["color"]
            o["sr"] = 1
        elif t == "Animator" and c.get("controller"):
            o["anim"] = c["controller"]
        elif t == "Canvas" and c.get("override"):
            o["so"] = c.get("sort") or 0   # drawn above everything of a lower order
        elif t == "SkinCheck_AnimTrigger":
            vals = [v for v in (c.get("fields") or {}).values() if isinstance(v, str)]
            trig = next((SKIN["triggers"].get(v, v) for v in vals
                         if v in SKIN["triggers"] or v in SKIN["triggers"].values()), None)
            if trig is None and len(set(SKIN["triggers"].values())) == 1:
                trig = next(iter(SKIN["triggers"].values()))
            if trig:
                o["trig"] = trig   # fired on the node's Animator when it starts
        elif c.get("fields") and c.get("enabled", True):
            script_fx(o, t, c["fields"])
    if mtex and o.get("img") == "" and not any(k in mtex[1] for k in EFFECT_MATERIALS):
        o["img"] = mtex[0]   # material texture (e.g. the stars); with "uv" the engine scrolls it
    # MenuPhoneDistortion_Mat only bends the picture behind it; its WAVES
    # texture is a normal map and must not be drawn.
    if "mask" in o and "img" in o and o["img"] == "":
        o.pop("img")
    ch = [x for x in (compact(c) for c in n.get("ch", [])) if x]
    if ch:
        o["ch"] = ch
    return o


def find_node(roots, path):
    parts = path.split("/")
    nodes = roots
    cur = None
    for p in parts:
        cur = next((x for x in nodes if x.get("n") == p), None)
        if cur is None:
            return None
        nodes = cur.get("ch", [])
    return cur


def write_start(export, idx, anims, names, out, debug=None):
    """MainGame_Start -> start.json: the language select (first screen of the
    game), the 18+ disclaimer and the intro that leads to the main menu.
    A flag calls LanguageManager.ChangeLanguage(i) (0 English, 1 Japanese,
    2 Russian, 3 Chinese, 4 Portuguese BR, 5 Korean), hides LanguageSelect and
    fires "Intro" on the Menu animator; its clip ends with LoadMenuScene."""
    p = find(export, "MainGame_Start.unity")
    if not p:
        print("start: MainGame_Start.unity not found", file=sys.stderr)
        return
    s = d.Scene(p, idx)
    dm = Dumper(s, anims, names)
    roots = sorted(s.roots(), key=lambda t: s.order.index(t) if t in s.order else 0)
    tree = [dm.node(t, None) for t in roots]
    if debug:
        d.dump_json(os.path.join(debug, "MainGame_Start.json"), {"scene": "MainGame_Start", "roots": tree,
                                                                   "animators": dm.controllers})
    start = {"format": 1, "nodes": {}, "animators": {v["name"]: v for v in dm.controllers.values()}}
    for path in ("Canvas/LanguageSelect", "Canvas/Menu"):
        node = find_node(tree, path)
        if node is None:
            print("start: %s not found" % path, file=sys.stderr)
            continue
        start["nodes"][path.split("/")[-1]] = compact(node)
    used = {c for a in start["animators"].values() for st in (a.get("states") or {}).values()
            for c in st.get("clips") or []}
    start["clips"] = {k: v for k, v in anims.clips.items() if k in used}
    size = d.dump_json(os.path.join(out, "start.json"), start)
    print("start.json: %d bytes" % size)


def find_named(nodes, name):
    """Depth-first search for the first node with this name."""
    for x in nodes:
        if x.get("n") == name:
            return x
        r = find_named(x.get("ch", []), name)
        if r is not None:
            return r
    return None


def first_stage(export):
    for dp, dn, fn in os.walk(os.path.join(export, "Assets")):
        for f in sorted(fn):
            if f.startswith("MainGame_0_") and f.endswith(".unity"):
                return os.path.join(dp, f)
    return None


def write_hud(export, idx, anims, names, out):
    """Parts of the first stage that every stage scene has in the same form:
    hud.json      the HUD, the pause menu and the READY?/GO! transition; the
                  engine fills in score, stars, special bar, clothes and lives
    warning.json  the boss warning"""
    p = first_stage(export)
    if not p:
        print("hud: MainGame_0_*.unity not found", file=sys.stderr)
        return
    s = d.Scene(p, idx)
    dm = Dumper(s, anims, names)
    roots = sorted(s.roots(), key=lambda t: s.order.index(t) if t in s.order else 0)
    tree = [dm.node(t, None) for t in roots]
    base = "Canvas/Objects_Moving/Objects_MovingGroup/"
    # the pause menu sits in Canvas/Objects_Moving/Events
    write_parts(os.path.join(out, "hud.json"), os.path.basename(p), tree, dm, anims,
                {"HUD": base + "HUD", "BtnSkipIntro": base + "BtnSkipIntro",
                 "Pause_Main": "Canvas/Objects_Moving/Events/Pause_Main",
                 "Transition_Main": "Canvas/Objects_Moving/Events/Transition_Main"})
    write_parts(os.path.join(out, "warning.json"), os.path.basename(p), tree, dm, anims,
                {"WarningBoss_Main": base + "WarningBoss_Main"})


def write_parts(path, scene, tree, dm, anims, paths):
    """the named subtrees of a scene with the animators and clips they use"""
    part = {"format": 1, "scene": scene, "nodes": {}, "animators": {}, "clips": {}}
    what = os.path.basename(path)
    for name, where in paths.items():
        node = find_node(tree, where) or find_named(tree, name)
        if node is None:
            print("%s: %s not found" % (what, name), file=sys.stderr)
            continue
        part["nodes"][name] = compact(node)
    ctrls = set()

    def anims_of(n):
        if n.get("anim"):
            ctrls.add(n["anim"])
        for c in n.get("ch", []):
            anims_of(c)
    for n in part["nodes"].values():
        anims_of(n)
    part["animators"] = {v["name"]: v for v in dm.controllers.values() if v["name"] in ctrls}
    used = {c for a in part["animators"].values() for st in (a.get("states") or {}).values()
            for c in st.get("clips") or []}
    part["clips"] = {k: v for k, v in anims.clips.items() if k in used}
    print("%s: %d bytes" % (what, d.dump_json(path, part)))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--export", required=True, help="the ExportedProject folder of AssetRipper")
    ap.add_argument("--out", required=True, help="stages folder (menu.json and sprites.json go here)")
    ap.add_argument("--fonts", help="folder for the fonts (default: <out>/../fonts)")
    ap.add_argument("--debug", help="also write the full scene dumps into this folder")
    a = ap.parse_args()
    export, out = a.export, a.out
    os.makedirs(out, exist_ok=True)
    idx = d.Index(export)
    anims = d.Anims(idx)
    p = find(export, "MainGame_Menu.unity")
    if not p:
        sys.exit("MainGame_Menu.unity not found in " + export)
    s = d.Scene(p, idx)
    names = {}
    SKIN.update(skin_table(idx, names))
    print("skins: %d sprites, %d materials, %d triggers swapped to the main game skin"
          % (len(SKIN["sprites"]), len(SKIN["materials"]), len(SKIN["triggers"])))
    dm = Dumper(s, anims, names)
    roots = sorted(s.roots(), key=lambda t: s.order.index(t) if t in s.order else 0)
    tree = [dm.node(t, None) for t in roots]
    girls = girls_table(s, names)
    if a.debug:
        os.makedirs(a.debug, exist_ok=True)
        d.dump_json(os.path.join(a.debug, "MainGame_Menu.json"), {"scene": "MainGame_Menu", "roots": tree,
                                                                  "animators": dm.controllers})
        d.dump_json(os.path.join(a.debug, "menu_summary.json"), {"girls": girls})

    menu = {"format": 1, "girls": girls, "nodes": {},
            "animators": {v["name"]: v for v in dm.controllers.values()},
            "clips": anims.clips}
    for path in ("Canvas/Menu/MainMenu", "Canvas/Objects_Moving/Events/UnlockGirl"):
        node = find_node(tree, path)
        if node is None:
            print("menu: %s not found" % path, file=sys.stderr)
            continue
        menu["nodes"][path.split("/")[-1]] = compact(node)
    size = d.dump_json(os.path.join(out, "menu.json"), menu)
    print("menu.json: %d bytes, %d girls" % (size, len(girls)))
    write_start(export, idx, anims, names, out, a.debug)
    write_hud(export, idx, anims, names, out)

    # sprites used by the menu -> sprites.json (same keys as dsw_stages.py)
    sp_path = os.path.join(out, "sprites.json")
    doc = {}
    if os.path.isfile(sp_path):
        with open(sp_path, encoding="utf-8") as f:
            doc = json.load(f)
    # dsw_stages.py writes {"format", "note", "sprites": {key: ...}}
    if not isinstance(doc.get("sprites"), dict):
        doc = {"format": 1, "sprites": {}}
    sj = doc["sprites"]
    added = 0
    for k, v in idx.sprites_json().items():
        if k not in sj:
            sj[k] = v
            added += 1
    d.dump_json(sp_path, doc)
    print("sprites.json: %d menu sprites added (%d keys)" % (added, len(sj)))

    fonts_out = a.fonts or os.path.join(os.path.dirname(os.path.abspath(out)), "fonts")
    os.makedirs(fonts_out, exist_ok=True)
    copied = 0
    for dp, dn, fn in os.walk(os.path.join(export, "Assets")):
        for f in fn:
            base, ext = os.path.splitext(f)
            if ext.lower() in (".ttf", ".otf") and base in FONTS:
                shutil.copyfile(os.path.join(dp, f), os.path.join(fonts_out, base + ext.lower()))
                copied += 1
    print("fonts: %d copied to %s" % (copied, fonts_out))
    if copied < len(FONTS):
        print("fonts missing: the menu falls back to the system font for them", file=sys.stderr)


if __name__ == "__main__":
    main()
