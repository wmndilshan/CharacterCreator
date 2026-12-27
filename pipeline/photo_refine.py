"""Glue between the photo builder and the two likeness stages: skin stereo (photo_stereo.py) and the full-face skin
atlas (photo_skin.py). The builder calls stereo() after its landmark fit and skin() after it wrote head.obj; both
return None / a reason instead of raising, and the previous behaviour then stands.

usage (child process, keeps the parser's memory out of the builder): photo_refine.py parse <image> <out.png> <x> <y> <size>"""
from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path

import cv2
import numpy as np

import photo_skin as ps_skin
import photo_stereo as ps


def camera_from_view(v, V):
    """the builder's camera (project_persp: R, sc, f_px, tx, ty in photo pixels) closest to a stereo view, and its error"""
    from scipy.optimize import least_squares
    k = v.scale
    tgt = ps.cam_apply(v.x, v.c, V) / k
    D = np.diag([1.0, -1.0, -1.0])
    R0 = D @ ps.rodrigues(v.x[1:4])
    f, t = np.exp(v.x[0]) / k, v.x[4:7]

    def proj(q, X=V):
        Y = X @ (ps.rodrigues(q[1:4]) @ R0).T
        s = f / (f / np.exp(q[0]) - Y[:, 2])
        return np.stack([s * Y[:, 0] + q[4], -s * Y[:, 1] + q[5]], 1)
    sc = f / t[2]
    q0 = np.r_[np.log(sc), 0, 0, 0, v.c[0] / k + sc * t[0], v.c[1] / k + sc * t[1]]
    s = least_squares(lambda q: (proj(q) - tgt).ravel(), q0, x_scale=np.r_[0.01, 0.01, 0.01, 0.01, 10, 10])
    return {"R": ps.rodrigues(s.x[1:4]) @ R0, "sc": float(np.exp(s.x[0])), "f_px": float(f), "tx": float(s.x[4]), "ty": float(s.x[5]),
            "error_px": float(np.sqrt(np.mean((proj(s.x) - tgt) ** 2)))}


def load_photos(front, aux, detect, to68):
    """[{name, path, bgr, lms478, lms68, yaw}] with the front first; photos without landmarks are skipped"""
    out = [dict(name="front", path=str(front[0]), bgr=front[1], lms478=front[2][:, :2], lms68=front[2][to68, :2], yaw=float(front[3]))]
    for k, (path, rec) in enumerate(aux):
        bgr, lms, _, err = detect(Path(path))
        if bgr is None:
            print(f"photo {path}: {err}", file=sys.stderr)
            continue
        # photo_view: + = nose toward image right = seen from the subject's right (-x in FLAME)
        out.append(dict(name=f"aux{k + 1}", path=str(path), bgr=bgr, lms478=lms[:, :2], lms68=lms[to68, :2], yaw=-float((rec or {}).get("yaw_deg") or 0.0)))
    return out


def stereo(photos, prior_json, model):
    """refine the identity from the overlap of the photos; the report says whether it may be used and why not"""
    use = [photos[0]] + [p for p in photos[1:] if 12.0 <= abs(p["yaw"] - photos[0]["yaw"]) <= 75.0]
    if ps.MODE == "off" or len(use) < 2:
        return None
    d = json.loads(Path(prior_json).read_text())
    if d.get("model") != "generic_flame2020" or len(d.get("shape", [])) != 300:
        return None
    try:
        r = ps.refine(use, d["shape"], model, log=lambda s, c: print(s, file=sys.stderr))
    except (np.linalg.LinAlgError, cv2.error, ValueError) as e:
        return {"report": {"schema": ps.SCHEMA, "accepted": False, "reason": f"failed: {type(e).__name__}: {e}"[:200]}}
    return r


LID_CAP_M = 0.003           # most an eyelid margin may move
LID_SIGMA_M = 0.006
UPPER = ((37, 38), (43, 44))
LOWER = ((41, 40), (47, 46))


def fit_lids(V_neutral, V_posed, lmk_neutral, lmk_posed, px_posed, px_scale, obs2d, eyeballs, skin_ids):
    """Eyelid opening of the front photo on the neutral head. The identity model has one average opening and the photo's
    expression is removed from the neutral head, so heavy or hooded lids were lost. The lids turn about the eyeball
    centre (they stay on the eyeball). Returns the displacement (n, 3) for neutral and posed, and the openings in mm."""
    out, rep = [np.zeros_like(V_neutral), np.zeros_like(V_posed)], {}
    err = -(obs2d[:, 1] - px_posed[:, 1]) / np.maximum(px_scale, 1e-3)                # metres, up = +
    for k, side in enumerate(("right", "left")):
        up, lo = list(UPPER[k]), list(LOWER[k])
        corners = [36, 39] if k == 0 else [42, 45]
        base = err[corners].mean()                                                   # whole-eye offset is not the opening
        want = float((lmk_posed[up, 1] + err[up]).mean() - (lmk_posed[lo, 1] + err[lo]).mean())
        rep[side] = {"photo_mm": round(1e3 * want, 2)}
        posed_open = float(lmk_posed[up, 1].mean() - lmk_posed[lo, 1].mean())
        eye = eyeballs[k]
        for j, (V, L) in enumerate(((V_neutral, lmk_neutral), (V_posed, lmk_posed))):
            have = float(L[up, 1].mean() - L[lo, 1].mean())
            rep[side]["neutral_mm" if j == 0 else "posed_mm"] = round(1e3 * have, 2)
            # a smile narrows the eyes: the resting lids get the person's own difference from the model, not the squint
            grow = float(np.clip(have / max(posed_open, 1e-4), 1.0, 1.6)) if j == 0 else 1.0
            if want < 0.0035:                                                         # shut or nearly: not a resting opening
                continue
            c = V[eye].mean(0)
            for ids in (up, lo):
                dy = np.clip((err[ids] - base).mean() * grow, -LID_CAP_M, LID_CAP_M)
                m = L[ids].mean(0)
                d = V[skin_ids] - m
                w = np.exp(-(d[:, 0] / (1.9 * LID_SIGMA_M)) ** 2 / 2 - (d[:, 1] / LID_SIGMA_M) ** 2 / 2) * (d[:, 2] > -0.02)
                # the other lid's margin stays: the weight fades to 0 across the opening
                sgn = 1.0 if ids is up else -1.0
                w = w * np.clip(1.0 + sgn * d[:, 1] / max(0.6 * have, 1e-3), 0, 1)
                r = V[skin_ids] - c
                rad = np.hypot(r[:, 1], r[:, 2]) + 1e-9
                a = w * dy / max(float(np.hypot(*(m - c)[1:])), 1e-3)
                ca, sa = np.cos(a), np.sin(a)
                ny, nz = r[:, 1] * ca + r[:, 2] * sa, r[:, 2] * ca - r[:, 1] * sa
                f = np.clip((0.024 - rad) / 0.008, 0, 1)                              # near the eyeball: along it; farther: straight up
                out[j][skin_ids, 1] += f * (ny - r[:, 1]) + (1 - f) * w * dy
                out[j][skin_ids, 2] += f * (nz - r[:, 2])
    return out[0], out[1], rep


def dense_beard_only(path):
    """keep beard strands where the hair is dense; sparse stubble beside it is in the photographed skin already"""
    a = cv2.imread(str(path), cv2.IMREAD_GRAYSCALE)
    if a is None:
        return
    t = np.clip((cv2.GaussianBlur(a.astype(np.float32) / 255.0, (0, 0), 0.010 * a.shape[1]) - 0.33) / 0.17, 0, 1)
    cv2.imwrite(str(path), (a * t * t * (3 - 2 * t)).round().astype(np.uint8))


def parse_photo(path, bgr, lms478, out_png):
    """face parse of one photo in a child process; None when the parser is not installed or fails"""
    L = np.asarray(lms478)[:, :2]
    c, s = L.mean(0), int(max(np.ptp(L[:, 0]), np.ptp(L[:, 1])) * 2.4)
    rc = subprocess.run([sys.executable, __file__, "parse", str(path), str(out_png), str(int(c[0] - s / 2)), str(int(c[1] - s / 2)), str(s)],
                        stdout=subprocess.DEVNULL).returncode
    lab = cv2.imread(str(out_png), cv2.IMREAD_GRAYSCALE) if rc == 0 and Path(out_png).exists() else None
    return lab if lab is not None and lab.shape == bgr.shape[:2] else None


def photo_views(out_dir, photos, front_cam, st, model, V_neutral):
    """The front photo and every extra photo with a trustworthy camera, for the ears, the skin and the hair:
    [{name, bgr, lms478, obs68, parse, project(X) -> px, depth, eye, move}]; move: the photo's expression as a displacement
    of the FLAME vertices (None = the builder's own posed head). front_cam: the builder's camera; st: stereo() result or None."""
    views, cams, E = [], {}, None
    if st is not None and st["report"].get("accepted"):
        cams, E = {n: (v, v.psi) for n, v in st["views"].items()}, st["expr_basis"]
    elif len(photos) > 1:                        # the shape stays: only cameras and expressions, on the finished head
        extra = [photos[0]] + [p for p in photos[1:] if 12.0 <= abs(p["yaw"] - photos[0]["yaw"]) <= 75.0]
        if len(extra) > 1:
            try:
                r = ps.refine(extra, np.zeros(1), model, rounds=3, V_base=V_neutral)
                E = r["expr_basis"]
                good = {n for q in r["report"]["pairs"] if q["reprojection_px"] < 0.35 and q["coverage"] > 0.3 for n in q["photos"]}
                cams = {n: (v, v.psi) for n, v in r["views"].items() if n in good and n != "front"}
            except (np.linalg.LinAlgError, cv2.error, ValueError) as e:
                print(f"extra photos not used ({e})", file=sys.stderr)
    for p in photos:
        if p["name"] not in cams and p["name"] != "front":
            continue
        lab = parse_photo(p["path"], p["bgr"], p["lms478"], Path(out_dir) / f"parse_{p['name']}.png")
        d = dict(name=p["name"], bgr=p["bgr"], lms478=p["lms478"], obs68=p["lms68"], parse=lab, move=None)
        if p["name"] in cams:
            v, psi = cams[p["name"]]

            def project(X, v=v):
                z = X @ ps.rodrigues(v.x[1:4]).T + v.x[4:7]
                return (np.exp(v.x[0]) * z[:, :2] / z[:, 2:] + v.c) / v.scale, z[:, 2]
            d.update(move=E @ psi, project=project, eye=-v.x[4:7] @ ps.rodrigues(v.x[1:4]))
        else:
            c = front_cam
            dist = c["f_px"] / c["sc"]

            def project(X, c=c, dist=dist):
                Y = X @ c["R"].T
                s = c["f_px"] / (dist - Y[:, 2])
                return np.stack([s * Y[:, 0] + c["tx"], -s * Y[:, 1] + c["ty"]], 1), dist - Y[:, 2]
            d.update(project=project, eye=np.array([0, 0, dist]) @ c["R"])
        views.append(d)
    return views


def skin(out_dir, views, V_front, lmk_front, to_object, model, uvs, tris_v, tris_vt, V_neutral, ear_ids=(), ears_fitted=False):
    """bake skin.png + skin_provenance.png from photo_views(). V_front: object mesh posed as in the front photo;
    to_object: FLAME vertices -> object mesh (its first vertices are FLAME's); ear_ids: FLAME ear vertices; ears_fitted: the ears
    have the photographed outline (photo_ears.py), so their photographed skin falls into place."""
    views = [dict(v) for v in views]
    for d in views:
        if d.get("around"):                                       # side and back photos: placed on the neutral head
            d.update(V=to_object(V_neutral), lmk_mesh=np.einsum("lk,lkc->lc", model["lmk_b"], V_neutral[model["F_all"][model["lmk_f"]]]), lms478=None, obs68=None)
        elif d["move"] is not None:
            Vf = V_neutral + d["move"]
            d.update(V=to_object(Vf), lmk_mesh=np.einsum("lk,lkc->lc", model["lmk_b"], Vf[model["F_all"][model["lmk_f"]]]))
        else:
            d.update(V=V_front, lmk_mesh=lmk_front)
    atlas = ps_skin.Atlas(uvs, tris_v, tris_vt)
    ear = None
    if len(ear_ids):
        from scipy.spatial import cKDTree
        near = cKDTree(to_object(V_neutral)[:len(V_neutral)]).query(to_object(V_neutral))[1]        # object vertex -> FLAME vertex
        ear = atlas.interp(np.isin(near, ear_ids).astype(np.float32)[:, None])[:, 0]
    rgb, prov, rep = ps_skin.bake(atlas, views, ear=ear, ears_fitted=ears_fitted, log=lambda s: print(s, file=sys.stderr))
    rep["size"] = atlas.size
    cv2.imwrite(str(Path(out_dir) / "skin.png"), (rgb[..., ::-1] * 255 + 0.5).astype(np.uint8))
    cv2.imwrite(str(Path(out_dir) / "skin_provenance.png"), (cv2.resize(prov, (1024, 1024), interpolation=cv2.INTER_AREA)[..., ::-1] * 255 + 0.5).astype(np.uint8))
    rep["parsed"] = [v["name"] for v in views if v["parse"] is not None]
    return rep


if __name__ == "__main__":
    if sys.argv[1] == "parse":
        from prepare_photo_views import BISENET_W, load_net, parse
        if not BISENET_W.exists():
            sys.exit(3)
        img = cv2.imread(sys.argv[2])
        cv2.imwrite(sys.argv[3], parse(*load_net(), img, tuple(int(x) for x in sys.argv[4:7])))
