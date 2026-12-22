#!/usr/bin/env python3
"""Phase 20 Photo Workspace: alignment points for every photo view + matching reference-head pictures.

  reference  (once): the neutral FLAME clay head rendered in the same four views (front, profile facing left, profile
             facing right, back) with a BiSeNet-style label image -> assets/ui/photo_ref/<view>.png + ref_points.json.
             The reference points come from the SAME detectors as the photos (front: the 68-landmark embedding).
  photos:    <obs_dir> from prepare_photo_views.py (<view>.png, <view>_parsing.png, obs.json with MediaPipe 478)
             -> <obs_dir>/alignment.json: per view the reference picture to show, and named points
                front  : iBUG-68 from MediaPipe (template fit into the face box when MediaPipe fails)
                profile: 18 contour points (apex, forehead, brow, nose, lips, chin, jaw, ear, skull back, nape)
                back   : 9 points (apex, skull sides, ears, nape)
             Points the user moved in the app are kept (edited=true) when this is re-run.

usage: photo_points.py reference
       photo_points.py <obs_dir>
"""
import json, math, os, sys
# numerical execution contract (numerics.py): fixed before the numerical libraries load
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numerics  # noqa: E402
numerics.configure(strict=__name__ == "__main__")   # strict when run as a program
import numpy as np  # noqa: E402
from PIL import Image
from scipy.ndimage import median_filter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
from cc_paths import asset   # noqa: E402
REF_DIR = str(asset("ui/photo_ref"))

MP_TO_IBUG68 = [
    162, 234, 93, 58, 172, 136, 149, 148, 152, 377, 378, 365, 397, 288, 323, 454, 389,
    70, 63, 105, 66, 107, 336, 296, 334, 293, 300,
    168, 6, 197, 4, 98, 97, 2, 326, 327,
    33, 160, 158, 133, 153, 144, 362, 385, 387, 263, 373, 380,
    61, 39, 37, 0, 267, 269, 291, 405, 314, 17, 84, 181, 78, 82, 13, 312, 308, 317, 14, 87,
]
# BiSeNet (CelebAMask-HQ) classes
SKIN, LBROW, RBROW, LEYE, REYE, GLASS, LEAR, REAR, EARRING, NOSE, MOUTH, ULIP, LLIP, NECK, NECKL, CLOTH, HAIR, HAT = range(1, 19)
FACE = [SKIN, LBROW, RBROW, LEYE, REYE, NOSE, MOUTH, ULIP, LLIP]

PROFILE = [  # id, name, description, group
    ("apex", "Apex", "Highest point of the head (top of the skull or hair).", "contour"),
    ("forehead", "Forehead", "Middle of the forehead, above the brow ridge.", "contour"),
    ("glabella", "Brow ridge", "Most forward point of the brow ridge, between the eyebrows.", "brows"),
    ("nasion", "Nose root", "Deepest point of the nose bridge, between the eyes.", "nose"),
    ("pronasale", "Nose tip", "Most forward point of the nose tip.", "nose"),
    ("subnasale", "Nose base", "Where the nose base meets the upper lip.", "nose"),
    ("upper_lip", "Upper lip", "Most forward point of the upper lip.", "mouth"),
    ("stomion", "Lip line", "Where the lips meet.", "mouth"),
    ("lower_lip", "Lower lip", "Most forward point of the lower lip.", "mouth"),
    ("mentolabial", "Chin crease", "Deepest point between the lower lip and the chin.", "mouth"),
    ("pogonion", "Chin front", "Most forward point of the chin.", "contour"),
    ("menton", "Chin bottom", "Lowest point of the chin.", "contour"),
    ("gonion", "Jaw angle", "Corner of the jaw below the ear.", "contour"),
    ("ear_top", "Ear top", "Top of the ear (helix).", "ears"),
    ("tragus", "Ear front", "Front of the ear opening (tragus).", "ears"),
    ("ear_bottom", "Earlobe", "Bottom of the earlobe.", "ears"),
    ("skull_back", "Skull back", "Back of the skull, about at eyebrow level. Move it outward if the photo is not exactly sideways.", "contour"),
    ("nape", "Nape", "Back of the neck below the skull.", "contour"),
]
BACK = [
    ("apex", "Apex", "Highest point of the head.", "contour"),
    ("skull_l", "Skull left", "Widest point of the skull on the image left.", "contour"),
    ("skull_r", "Skull right", "Widest point of the skull on the image right.", "contour"),
    ("ear_top_l", "Ear top left", "Top of the ear on the image left.", "ears"),
    ("ear_bottom_l", "Earlobe left", "Bottom of the earlobe on the image left.", "ears"),
    ("ear_top_r", "Ear top right", "Top of the ear on the image right.", "ears"),
    ("ear_bottom_r", "Earlobe right", "Bottom of the earlobe on the image right.", "ears"),
    ("nape_l", "Nape left", "Left end of the nape hairline.", "contour"),
    ("nape_r", "Nape right", "Right end of the nape hairline.", "contour"),
]


def _rows_front(mask, dirn):
    """per row: most forward x (in the facing direction) of the mask, NaN where empty"""
    H, W = mask.shape
    xs = np.arange(W)
    f = np.full(H, np.nan)
    for y in np.nonzero(mask.any(1))[0]:
        row = xs[mask[y]]
        f[y] = row.max() if dirn > 0 else row.min()
    return f


def profile_points(lab):
    H, W = lab.shape
    face = np.isin(lab, FACE)
    ear = np.isin(lab, [LEAR, REAR])
    head = face | ear | np.isin(lab, [HAIR, HAT, EARRING])
    nose = lab == NOSE
    if face.sum() < 500:
        return None
    fy, fx = np.nonzero(face)
    ny, nx = np.nonzero(nose) if nose.any() else (fy, fx)
    dirn = 1 if nx.mean() > fx.mean() else -1
    fr = _rows_front(face, dirn)
    u = lambda x: x * dirn
    fu = np.where(np.isnan(fr), -1e9, u(np.nan_to_num(fr)))
    valid = ~np.isnan(fr)
    fu_s = fu.copy()
    fu_s[valid] = median_filter(fu[valid], size=5)
    top, bot = fy.min(), fy.max()
    fh = bot - top
    P = {}

    def pt(y):
        y = int(np.clip(y, 0, H - 1))
        return [float(fr[y]) if valid[y] else float(np.nanmean(fr)), float(y)]

    def arg(r0, r1, best):
        r0, r1 = int(max(top, r0)), int(min(bot, r1))
        if r1 <= r0:
            return r0
        seg = fu_s[r0:r1 + 1].astype(float)
        seg = np.where(seg < -1e8, np.nan, seg)
        if np.all(np.isnan(seg)):
            return r0
        return r0 + int(np.nanargmax(seg) if best == "max" else np.nanargmin(seg))

    ntop, nbot = ny.min(), ny.max()
    fh = 2.6 * max(8, nbot - ntop)   # search scale from the nose length (the skull top is hair or bald skin)
    y_tip = arg(ntop, nbot + 0.02 * fh, "max")
    nl = max(8, y_tip - ntop)
    y_nas = arg(ntop - 0.05 * nl, y_tip - 0.45 * nl, "min")          # deepest point of the bridge, inside the nose span
    y_gla = arg(y_nas - 0.45 * nl, y_nas - 0.08 * nl, "max")         # brow ridge just above it
    lips = np.isin(lab, [ULIP, LLIP, MOUTH])
    ly = np.nonzero(lips)[0] if lips.any() else np.array([y_tip + 0.12 * fh, y_tip + 0.2 * fh])
    y_sub = arg(y_tip + 0.01 * fh, (ly.min() if lips.any() else y_tip + 0.1 * fh), "min")
    uy = np.nonzero(lab == ULIP)[0]
    lly = np.nonzero(lab == LLIP)[0]
    y_ul = arg(uy.min(), uy.max(), "max") if len(uy) else arg(y_sub, y_sub + 0.08 * fh, "max")
    y_ll = arg(lly.min(), lly.max(), "max") if len(lly) else arg(y_ul + 0.03 * fh, y_ul + 0.12 * fh, "max")
    y_sto = arg(y_ul, y_ll, "min")
    y_ml = arg(y_ll + 0.02 * fh, y_ll + 0.14 * fh, "min")
    y_pog = arg(y_ml, bot, "max")
    P["glabella"], P["nasion"], P["pronasale"], P["subnasale"] = pt(y_gla), pt(y_nas), pt(y_tip), pt(y_sub)
    P["upper_lip"], P["stomion"], P["lower_lip"], P["mentolabial"], P["pogonion"] = pt(y_ul), pt(y_sto), pt(y_ll), pt(y_ml), pt(y_pog)
    # chin bottom: lowest face pixel in the front third
    front_u = u(np.nan_to_num(fr[y_pog]))
    sel = u(fx) > front_u - 0.3 * fh
    P["menton"] = [float(fx[sel][np.argmax(fy[sel])]), float(fy[sel].max())] if sel.any() else pt(bot)
    hy, hx = np.nonzero(head)
    i = np.argmin(hy)
    P["apex"] = [float(hx[i]), float(hy[i])]
    if ear.any():
        ey, ex = np.nonzero(ear)
        P["ear_top"] = [float(ex[np.argmin(ey)]), float(ey.min())]
        P["ear_bottom"] = [float(ex[np.argmax(ey)]), float(ey.max())]
        mid = (ey.min() + ey.max()) / 2
        band = np.abs(ey - mid) < 0.15 * (ey.max() - ey.min() + 1)
        if not band.any():               # an ear mask with a gap at mid height: the rows nearest it
            band = np.abs(ey - mid) <= np.abs(ey - mid).min()
        j = np.argmax(u(ex[band]))
        P["tragus"] = [float(ex[band][j]), float(ey[band][j])]
        ear_bot = ey.max()
    else:
        ear_bot = y_sub
    # forehead: front contour one brow-to-chin third above the brow ridge (works with or without hair)
    span = max(1.0, P["menton"][1] - y_gla)
    yf = int(y_gla - 0.24 * span)
    for dy in range(0, int(0.3 * span)):
        if 0 <= yf + dy < H and valid[yf + dy]:
            P["forehead"] = pt(yf + dy)
            break
    # jaw angle: lowest-and-back point of the face below the ear, not behind the ear (skin may continue to the nape)
    ut = u(P["tragus"][0]) if "tragus" in P else u(np.nanmean(fr)) - 0.35 * fh
    sel = (fy > ear_bot) & (u(fx) > ut - 0.06 * fh) & (u(fx) < ut + 0.3 * fh) & (fy < P["menton"][1])
    if sel.any():
        score = (fy[sel] - ear_bot) / fh - 0.9 * (u(fx[sel]) - ut) / fh
        k = np.argmax(score)
        P["gonion"] = [float(fx[sel][k]), float(fy[sel][k])]
    # skull back at brow height (head mask, back-most)
    yb = int(P["glabella"][1])
    for dy in range(0, 40):
        row = np.nonzero(head[min(H - 1, yb + dy)])[0]
        if len(row):
            P["skull_back"] = [float(row.min() if dirn > 0 else row.max()), float(yb + dy)]
            break
    neck = np.isin(lab, [NECK])
    if neck.any():
        ky, kx = np.nonzero(neck)
        t = ky < ky.min() + 0.15 * (ky.max() - ky.min() + 1)
        j = np.argmin(u(kx[t]))
        P["nape"] = [float(kx[t][j]), float(ky[t][j])]
    return {"facing": "right" if dirn > 0 else "left", "points": P}


def back_points(lab):
    head = np.isin(lab, FACE + [LEAR, REAR, HAIR, HAT, EARRING])
    if head.sum() < 500:
        return None
    hy, hx = np.nonzero(head)
    i = np.argmin(hy)
    P = {"apex": [float(hx[i]), float(hy[i])]}
    top, bot = hy.min(), hy.max()
    band = (hy > top + 0.15 * (bot - top)) & (hy < top + 0.45 * (bot - top))
    P["skull_l"] = [float(hx[band].min()), float(hy[band][np.argmin(hx[band])])]
    P["skull_r"] = [float(hx[band].max()), float(hy[band][np.argmax(hx[band])])]
    ear = np.isin(lab, [LEAR, REAR])
    cx = hx.mean()
    if ear.any():
        ey, ex = np.nonzero(ear)
        for side, m in (("l", ex < cx), ("r", ex >= cx)):
            if m.sum() > 50:
                P["ear_top_" + side] = [float(ex[m][np.argmin(ey[m])]), float(ey[m].min())]
                P["ear_bottom_" + side] = [float(ex[m][np.argmax(ey[m])]), float(ey[m].max())]
    neck = lab == NECK
    hair = lab == HAIR
    if neck.any():
        ky, kx = np.nonzero(neck)
        t = ky < ky.min() + 0.08 * (ky.max() - ky.min() + 1)
        P["nape_l"] = [float(kx[t].min()), float(ky[t][np.argmin(kx[t])])]
        P["nape_r"] = [float(kx[t].max()), float(ky[t][np.argmax(kx[t])])]
    elif hair.any():
        ry, rx = np.nonzero(hair)
        P["nape_l"] = [float(rx.min()), float(ry.max())]
        P["nape_r"] = [float(rx.max()), float(ry.max())]
    return {"points": P}


# ------------------------------------------------------------------ reference head (generic, offline renders)
def reference():
    import gen_param_icons as gi
    gi.R = 768
    V, F = gi.load_obj(gi.HEAD)
    reg = json.load(open(gi.REG))
    names = reg["names"]
    vr = np.array(reg["vertex_region"])
    hide = {names.index(n) for n in ("Eyelashes", "Hair cap", "Hair tie", "Mouth interior") if n in names}
    tri_ok = ~np.isin(vr[F[:, 0]], list(hide)) & ~np.isin(vr[F[:, 1]], list(hide))
    fn = np.cross(V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]])
    vn = np.zeros_like(V)
    for k in range(3):
        np.add.at(vn, F[:, k], fn)
    vn /= np.linalg.norm(vn, axis=1, keepdims=True) + 1e-12
    cls = {"Nose bridge": NOSE, "Nose tip": NOSE, "Nose wing": NOSE, "Nostril sill": NOSE, "Upper lip": ULIP, "Lower lip": LLIP,
           "Ear": LEAR, "Neck": NECK, "Eyeball": LEYE}
    vcls = np.array([cls.get(n, SKIN) for n in names])[vr]
    LT, LB = np.array(reg["landmarks68"]["tri"]), np.array(reg["landmarks68"]["bary"])
    LM = (V[LT] * LB[..., None]).sum(1) if LT.ndim == 2 else (V[F[LT]] * LB[..., None]).sum(1)
    skull = V[np.isin(vr, [names.index("Skull"), names.index("Chin"), names.index("Neck")])]
    c = (skull.min(0) + skull.max(0)) / 2
    c[1] += 0.01
    d = 1.05
    cams = {"front": c + [0, 0.01, d], "profile_l": c + [d, 0.01, 0], "profile_r": c + [-d, 0.01, 0], "back": c + [0, 0.01, -d]}
    os.makedirs(REF_DIR, exist_ok=True)
    out = {}
    for view, eye in cams.items():
        rd = gi.render(V, F, tri_ok, eye, c, 22.0, vn)
        lum, hit = gi.shade(rd)
        rgb = np.clip(lum[..., None] * np.array([0.80, 0.81, 0.83]), 0, 1)
        bg = np.array([0.16, 0.17, 0.19])
        img = np.where(hit[..., None], rgb, bg)
        Image.fromarray((img * 255).astype(np.uint8)).save(os.path.join(REF_DIR, view + ".png"))
        lab = np.where(hit, vcls[F[np.clip(rd["tid"], 0, None), 0]], 0)
        entry = {"image": view + ".png", "size": [gi.R, gi.R]}
        if view == "front":
            Rm, e = gi.look_at(np.array(eye, float), c)
            pc = (LM - e) @ Rm.T
            f = 0.5 * gi.R / math.tan(math.radians(22.0) / 2)
            entry["points"] = {str(i): [float(gi.R / 2 + f * p[0] / -p[2]), float(gi.R / 2 - f * p[1] / -p[2])] for i, p in enumerate(pc)}
        elif view == "back":
            entry["points"] = back_points(lab)["points"]
        else:
            r = profile_points(lab)
            entry["points"], entry["facing"] = r["points"], r["facing"]
        out[view] = entry
    json.dump(out, open(os.path.join(REF_DIR, "ref_points.json"), "w"), indent=1)
    print("reference ->", REF_DIR, {k: len(v["points"]) for k, v in out.items()})


# ------------------------------------------------------------------ photos
def photos(obs_dir):
    obs = json.load(open(os.path.join(obs_dir, "obs.json")))["panels"]
    ref = json.load(open(os.path.join(REF_DIR, "ref_points.json")))
    path = os.path.join(obs_dir, "alignment.json")
    old = json.load(open(path)) if os.path.exists(path) else {}
    out = {"schema": "fb_photo_alignment_v1", "ref_dir": REF_DIR, "views": {}}
    for view, p in obs.items():
        lab = np.array(Image.open(os.path.join(obs_dir, view + "_parsing.png")))
        if lab.ndim == 3:
            lab = lab[..., 0]
        H, W = lab.shape
        mp = (p.get("mediapipe") or {}).get("landmarks_px")
        e = {"image": view + ".png", "parsing": view + "_parsing.png", "size": [W, H]}
        if p.get("parse_box"):   # [x0, y0, side]: outside it the parsing is empty, not background
            e["parse_box"] = [int(v) for v in p["parse_box"]]
        pts, method = {}, ""
        kind = "front" if view == "front" else ("back" if view == "back" else "profile")
        if kind == "profile":
            try:                         # one unreadable profile must not take the other views down with it
                r = profile_points(lab)
            except Exception as ex:
                print(f"{view}: no profile points ({type(ex).__name__}: {ex})", file=sys.stderr)
                r = None
            if r:
                pts, method = r["points"], "silhouette"
                e["ref"] = "profile_r" if r["facing"] == "right" else "profile_l"
            else:
                e["ref"] = "profile_l"
            e["set"] = [{"id": a, "name": b, "desc": c, "group": g} for a, b, c, g in PROFILE]
        elif kind == "back":
            r = back_points(lab)
            pts, method = (r["points"], "silhouette") if r else ({}, "")
            e["ref"] = "back"
            e["set"] = [{"id": a, "name": b, "desc": c, "group": g} for a, b, c, g in BACK]
        else:
            e["ref"] = "front"
            e["set"] = "ibug68"
            if mp:
                pts = {str(i): [float(mp[m][0]), float(mp[m][1])] for i, m in enumerate(MP_TO_IBUG68)}
                method = "mediapipe"
            else:   # template fit of the reference 68 into the parsed face box
                fy, fx = np.nonzero(np.isin(lab, FACE))
                rp = np.array(list(ref["front"]["points"].values()))
                if len(fx):
                    s = (fx.max() - fx.min()) / (rp[:, 0].max() - rp[:, 0].min())
                    pts = {str(i): [float(fx.min() + (q[0] - rp[:, 0].min()) * s), float(fy.min() + (q[1] - rp[:, 1].min()) * s)] for i, q in enumerate(rp)}
                    method = "template"
        # keep the user's edits
        oldv = old.get("views", {}).get(view, {})
        for k, q in oldv.get("points", {}).items():
            if q.get("edited"):
                pts[k] = [q["x"], q["y"]]
        e["method"] = method
        e["points"] = {k: {"x": v[0], "y": v[1], "edited": bool(oldv.get("points", {}).get(k, {}).get("edited"))} for k, v in pts.items()}
        out["views"][view] = e
        print(view, method or "NOT DETECTED", len(pts), "points", "ref", e["ref"])
    json.dump(out, open(path, "w"), indent=1)


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "reference":
        reference()
    elif len(sys.argv) > 1:
        photos(sys.argv[1])
    else:
        print(__doc__)
