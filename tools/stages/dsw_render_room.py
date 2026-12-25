#!/usr/bin/env python3
"""Pre-render the 3D room of the Neko Climax intro (MainGame_Start,
Canvas/Menu/TransitionWave/BG_Black/AssetsTubeLife) to a flat picture, as the
Vita engine draws no meshes.  Reads only the export; writes into --out.

  dsw_render_room.py --export <ExportedProject> --out <folder> [--fov 30]

Tiny software rasteriser (numpy): legacy diffuse shading
(texture * _Color * (ambient + lambert of the scene's directional light)),
nearest texture filtering, z-buffer, supersampling.
"""
import argparse, os, re, sys
import numpy as np
from PIL import Image

DOC = re.compile(r"^--- !u!(\d+) &(-?\d+)", re.M)


def parse_docs(text):
    """Very small YAML reader: returns {fileID: (classID, lines)}."""
    docs = {}
    ms = list(DOC.finditer(text))
    for i, m in enumerate(ms):
        end = ms[i + 1].start() if i + 1 < len(ms) else len(text)
        docs[int(m.group(2))] = (int(m.group(1)), text[m.end():end])
    return docs


def field(body, name):
    m = re.search(r"^\s*" + re.escape(name) + r":\s*(.*)$", body, re.M)
    return m.group(1).strip() if m else None


def vec(s):
    return {k: float(v) for k, v in re.findall(r"(\w+):\s*(-?[\d.eE+-]+)", s)}


def ref(s):
    m = re.search(r"fileID:\s*(-?\d+)(?:,\s*guid:\s*(\w+))?", s or "")
    return (int(m.group(1)), m.group(2)) if m else (0, None)


def quat_mat(q):
    x, y, z, w = q["x"], q["y"], q["z"], q["w"]
    return np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                     [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                     [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])


def guid_map(assets):
    gm = {}
    for dp, dn, fn in os.walk(assets):
        for f in fn:
            if f.endswith(".meta"):
                with open(os.path.join(dp, f), encoding="utf-8", errors="ignore") as fh:
                    m = re.search(r"^guid:\s*(\w+)", fh.read(400), re.M)
                if m:
                    gm[m.group(1)] = os.path.join(dp, f[:-5])
    return gm


def load_mesh(path):
    with open(path, encoding="utf-8") as f:
        t = f.read()
    ib = bytes.fromhex(field(t, "m_IndexBuffer") or "")
    fmt32 = (field(t, "m_IndexFormat") or "0") == "1"
    idx = np.frombuffer(ib, dtype="<u4" if fmt32 else "<u2").astype(np.int64)
    vc = int(field(t, "m_VertexCount"))
    data = bytes.fromhex(field(t, "_typelessdata") or "")
    ch = re.findall(r"- stream: (\d+)\s+offset: (\d+)\s+format: (\d+)\s+dimension: (\d+)", t)
    ch = [tuple(map(int, c)) for c in ch]
    if any(c[0] != 0 or (c[3] and c[2] != 0) for c in ch):
        raise ValueError("unsupported vertex layout in " + path)
    stride = len(data) // vc
    raw = np.frombuffer(data, dtype=np.uint8).reshape(vc, stride)

    def chan(i):
        s, off, fm, dim = ch[i]
        if dim == 0:
            return None
        return raw[:, off:off + 4 * dim].copy().view("<f4").reshape(vc, dim).astype(np.float64)
    subs = [(int(a), int(b), int(c)) for a, b, c in
            re.findall(r"firstByte: (\d+)\s+indexCount: (\d+)\s+topology: \d+\s+baseVertex: (\d+)", t)]
    isz = 4 if fmt32 else 2
    tris = [idx[fb // isz: fb // isz + n].reshape(-1, 3) + bv for fb, n, bv in subs]
    return chan(0), chan(1), chan(3), tris


def load_material(path, gm):
    with open(path, encoding="utf-8") as f:
        t = f.read()
    tex = None
    m = re.search(r"_MainTex:\s*\n\s*m_Texture:\s*(\{[^}]*\})\s*\n\s*m_Scale:\s*(\{[^}]*\})\s*\n\s*m_Offset:\s*(\{[^}]*\})", t)
    scale, offset = (1.0, 1.0), (0.0, 0.0)
    if m:
        fid, g = ref(m.group(1))
        if g and g in gm and os.path.isfile(gm[g]):
            tex = gm[g]
        sc, of = vec(m.group(2)), vec(m.group(3))
        scale, offset = (sc.get("x", 1), sc.get("y", 1)), (of.get("x", 0), of.get("y", 0))
    c = re.search(r"_Color:\s*(\{[^}]*\})", t)
    col = vec(c.group(1)) if c else {"r": 1, "g": 1, "b": 1, "a": 1}
    e = re.search(r"_EmissionColor:\s*(\{[^}]*\})", t)
    em = vec(e.group(1)) if e else {"r": 0, "g": 0, "b": 0}
    sh = ref(field(t, "m_Shader"))[0]
    if sh == 10703:
        # built-in Mobile/Diffuse: texture * lighting only, no tint, no emission
        col = {"r": 1, "g": 1, "b": 1}
        em = {"r": 0, "g": 0, "b": 0}
    return {"name": field(t, "m_Name"), "tex": tex, "shader": sh, "scale": scale, "offset": offset,
            "color": np.array([col["r"], col["g"], col["b"]]), "emis": np.array([em["r"], em["g"], em["b"]])}


def find_scene(assets):
    for dp, _dn, fn in os.walk(assets):
        if "MainGame_Start.unity" in fn:
            return os.path.join(dp, "MainGame_Start.unity")
    return None


def render(export, out, fov=30, w=960, h=544, ss=3, name="intro_room"):
    """writes <out>/<name>.png and returns a report (objects, place of the TV sign)"""
    assets = os.path.join(export, "Assets")
    scene = find_scene(assets)
    if not scene:
        raise FileNotFoundError("MainGame_Start.unity not found in " + export)
    with open(scene, encoding="utf-8") as f:
        docs = parse_docs(f.read())
    gm = guid_map(assets)

    go = {}      # gameobject id -> (name, active, [component ids])
    tr = {}      # transform id -> dict
    comp_of = {}
    for fid, (cls, body) in docs.items():
        if cls == 1:
            comps = [int(x) for x in re.findall(r"component: \{fileID: (-?\d+)\}", body)]
            go[fid] = (field(body, "m_Name"), field(body, "m_IsActive") == "1", comps)
            for c in comps:
                comp_of[c] = fid
        elif cls in (4, 224):
            tr[fid] = {"go": ref(field(body, "m_GameObject"))[0],
                       "father": ref(field(body, "m_Father"))[0],
                       "pos": vec(field(body, "m_LocalPosition")),
                       "rot": vec(field(body, "m_LocalRotation")),
                       "scale": vec(field(body, "m_LocalScale"))}
    tr_of_go = {t["go"]: k for k, t in tr.items()}
    cache = {}

    def world(tid):
        if tid in cache:
            return cache[tid]
        t = tr[tid]
        M = np.eye(4)
        M[:3, :3] = quat_mat(t["rot"]) * np.array([t["scale"]["x"], t["scale"]["y"], t["scale"]["z"]])
        M[:3, 3] = [t["pos"]["x"], t["pos"]["y"], t["pos"]["z"]]
        if t["father"] and t["father"] in tr:
            M = world(t["father"]) @ M
        cache[tid] = M
        return M

    def path_of(tid):
        names = []
        while tid and tid in tr:
            names.append(go[tr[tid]["go"]][0])
            tid = tr[tid]["father"]
        return "/".join(reversed(names))

    def active(tid):
        while tid and tid in tr:
            if not go[tr[tid]["go"]][1] and go[tr[tid]["go"]][0] != "BG_Black":
                return False   # BG_Black is switched on by the intro clip
            tid = tr[tid]["father"]
        return True

    # camera and light
    cam = light = None
    for fid, (cls, body) in docs.items():
        if cls == 20 and cam is None:
            g = ref(field(body, "m_GameObject"))[0]
            if go[g][0] == "Main Camera":
                cam = (tr_of_go[g], body)
        if cls == 108:
            g = ref(field(body, "m_GameObject"))[0]
            if field(body, "m_Type") == "1":
                light = (tr_of_go[g], body)
    Mc = world(cam[0])
    lcol = vec(field(light[1], "m_Color"))
    lint = float(field(light[1], "m_Intensity"))
    Ml = world(light[0])
    ldir = -Ml[:3, :3] @ np.array([0, 0, 1.0])
    ldir /= np.linalg.norm(ldir)
    with open(scene, encoding="utf-8") as f:
        st = f.read()
    amb = vec(re.search(r"m_AmbientSkyColor:\s*(\{[^}]*\})", st).group(1))
    ambient = np.array([amb["r"], amb["g"], amb["b"]])
    lightc = np.array([lcol["r"], lcol["g"], lcol["b"]]) * lint

    # camera basis (Unity: looks along +z, y up, left-handed)
    cpos = Mc[:3, 3]
    R = Mc[:3, :3] / np.linalg.norm(Mc[:3, :3], axis=0)
    W, H = w * ss, h * ss
    f = (H / 2) / np.tan(np.radians(fov) / 2)

    def project(P):
        q = (P - cpos) @ R            # camera space
        z = q[:, 2]
        return np.stack([W / 2 + q[:, 0] * f / z, H / 2 - q[:, 1] * f / z, z], 1)

    color = np.zeros((H, W, 3))
    zbuf = np.full((H, W), np.inf)
    tex_cache = {}
    report = {"fov": fov, "size": [w, h], "camera": cpos.round(3).tolist(), "objects": []}

    for fid, (cls, body) in docs.items():
        if cls != 33:
            continue
        g = ref(field(body, "m_GameObject"))[0]
        tid = tr_of_go[g]
        p = path_of(tid)
        if "/AssetsTubeLife/" not in p or not active(tid):
            continue
        mr = next((c for c in go[g][2] if docs.get(c, (0,))[0] == 23), None)
        if mr is None:
            continue
        mrb = docs[mr][1]
        if field(mrb, "m_Enabled") != "1":
            continue
        mats = [ref(x)[1] for x in re.findall(r"- (\{fileID: \d+, guid: \w+, type: \d+\})",
                                              mrb.split("m_Materials:")[1].split("m_StaticBatchInfo")[0])]
        mg = ref(field(body, "m_Mesh"))[1]
        if mg not in gm:
            print("mesh missing for", p, file=sys.stderr)
            continue
        V, N, UV, tris = load_mesh(gm[mg])
        M = world(tid)
        Pw = V @ M[:3, :3].T + M[:3, 3]
        Nw = N @ np.linalg.inv(M[:3, :3]) if N is not None else np.zeros_like(V)
        Nw /= np.maximum(np.linalg.norm(Nw, axis=1, keepdims=True), 1e-9)
        S = project(Pw)
        shade = ambient + np.maximum(0, Nw @ ldir)[:, None] * lightc
        report["objects"].append({"path": p.split("/AssetsTubeLife/")[1], "mesh": os.path.basename(gm[mg]),
                                  "materials": [], "triangles": int(sum(len(t) for t in tris))})
        for si, T in enumerate(tris):
            mgid = mats[min(si, len(mats) - 1)] if mats else None
            mat = load_material(gm[mgid], gm) if mgid in gm else None
            report["objects"][-1]["materials"].append(
                {"material": mat["name"] if mat else None,
                 "texture": os.path.basename(mat["tex"]) if mat and mat["tex"] else None})
            tex = None
            if mat and mat["tex"]:
                if mat["tex"] not in tex_cache:
                    with Image.open(mat["tex"]) as im:
                        tex_cache[mat["tex"]] = np.asarray(im.convert("RGB"), dtype=np.float64) / 255
                tex = tex_cache[mat["tex"]]
            base = mat["color"] if mat else np.ones(3)
            emis = mat["emis"] if mat else np.zeros(3)
            for i0, i1, i2 in T:
                tri = S[[i0, i1, i2]]
                if (tri[:, 2] <= 0.05).any():
                    continue
                x0, x1 = int(max(0, np.floor(tri[:, 0].min()))), int(min(W - 1, np.ceil(tri[:, 0].max())))
                y0, y1 = int(max(0, np.floor(tri[:, 1].min()))), int(min(H - 1, np.ceil(tri[:, 1].max())))
                if x0 > x1 or y0 > y1:
                    continue
                (ax, ay, _), (bx, by, _), (cx, cy, _) = tri
                den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
                if abs(den) < 1e-12:
                    continue
                xs, ys = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
                l0 = ((by - cy) * (xs - cx) + (cx - bx) * (ys - cy)) / den
                l1 = ((cy - ay) * (xs - cx) + (ax - cx) * (ys - cy)) / den
                l2 = 1 - l0 - l1
                inside = (l0 >= 0) & (l1 >= 0) & (l2 >= 0)
                if not inside.any():
                    continue
                iz = 1 / tri[:, 2]
                wsum = l0 * iz[0] + l1 * iz[1] + l2 * iz[2]
                z = 1 / wsum
                zb = zbuf[y0:y1 + 1, x0:x1 + 1]
                ok = inside & (z < zb)
                if not ok.any():
                    continue
                p0, p1, p2 = l0 * iz[0] * z, l1 * iz[1] * z, l2 * iz[2] * z
                sh = (p0[..., None] * shade[i0] + p1[..., None] * shade[i1] + p2[..., None] * shade[i2])
                if tex is not None and UV is not None:
                    u = p0 * UV[i0, 0] + p1 * UV[i1, 0] + p2 * UV[i2, 0]
                    v = p0 * UV[i0, 1] + p1 * UV[i1, 1] + p2 * UV[i2, 1]
                    u = u * mat["scale"][0] + mat["offset"][0]
                    v = v * mat["scale"][1] + mat["offset"][1]
                    th, tw = tex.shape[:2]
                    tx = np.clip((np.mod(u, 1) * tw).astype(int), 0, tw - 1)
                    ty = np.clip(((1 - np.mod(v, 1)) * th).astype(int), 0, th - 1)
                    tc = tex[ty, tx]
                else:
                    tc = np.ones(xs.shape + (3,))
                c = np.clip((tc * base * sh) + emis, 0, 1)
                region = color[y0:y1 + 1, x0:x1 + 1]
                region[ok] = c[ok]
                zb[ok] = z[ok]

    img = Image.fromarray((color * 255 + 0.5).astype(np.uint8), "RGB")
    img = img.resize((w, h), Image.LANCZOS)
    os.makedirs(out, exist_ok=True)
    out_png = os.path.join(out, name + ".png")
    img.save(out_png)

    # where the TV sign (img_INTRO) lands on screen, for the engine
    intro = next(k for k, t in tr.items() if go[t["go"]][0] == "img_INTRO")
    body = next(b for c, b in docs.values() if c == 224 and ref(field(b, "m_GameObject"))[0] == tr[intro]["go"])
    sd = vec(field(body, "m_SizeDelta"))
    Mi = world(intro)
    corners = np.array([[-sd["x"] / 2, -sd["y"] / 2, 0], [sd["x"] / 2, sd["y"] / 2, 0]])
    cs = project(corners @ Mi[:3, :3].T + Mi[:3, 3]) / [ss, ss, 1]
    report["img_INTRO_rect_px"] = [round(float(cs[:, 0].min()), 1), round(float(cs[:, 1].min()), 1),
                                   round(float(cs[:, 0].max()), 1), round(float(cs[:, 1].max()), 1)]
    print("%s: %d objects, sign at %s" % (out_png, len(report["objects"]), report["img_INTRO_rect_px"]))
    return report


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--export", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--fov", type=float, default=30)
    a = ap.parse_args()
    render(a.export, a.out, a.fov)


if __name__ == "__main__":
    main()
