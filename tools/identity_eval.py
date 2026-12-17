#!/usr/bin/env python3
"""Independent geometry evaluation of a photo->FLAME fit, per view.

    identity_eval.py <fit_dir> <align_dir> [--json out.json] [--overlays]

<fit_dir>   output of pipeline/photo_to_character.py (flame_posed.npy, character_meta.json with the front camera)
<align_dir> Photo Workspace observation dir (front.png / left.png / right.png, *_parsing.png, alignment.json)

The evaluator never reuses the fitter's residuals. It re-detects the front landmarks, projects the fitted mesh
itself, rasterises it and compares against the photo's face parsing:

  front    68-landmark error (mean / median / RMS / P90 / P95 / max, px and /IOD) per region; face-outline error
           per image row between the eyes and the chin (lateral edges of the BiSeNet face mask vs the rendered model,
           rows next to hair or ears are skipped as occluded) and the signed face-width error in %.
  profiles an orthographic camera is fitted per side photo to the semantic profile points (rigid only, identity
           fixed); then the profile contour error (nasion..menton rows) and the cranium outline error along rays
           from the tragus (skin-bounded rays scored, hair-covered rays reported separately: hair hides the skull).

All errors are in pixels of the photo and normalised (front by outer-eye-corner distance, profiles by the
nasion..menton height), so subjects shot at different resolutions compare.
"""
import argparse, json, pickle, sys
from pathlib import Path

import cv2
import numpy as np
from PIL import Image
from scipy.optimize import least_squares

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "pipeline"))
import photo_to_character as ptc   # noqa: E402  (FLAME paths, projection, MP->iBUG map)
import photo_points as pp          # noqa: E402  (BiSeNet labels, _rows_front)
import fit_silhouette as fsil      # noqa: E402  (profile test)

REGIONS = {"jaw": range(0, 17), "brows": range(17, 27), "nose": range(27, 36), "eyes": range(36, 48), "mouth": range(48, 68)}
PT_LMK = {"nasion": [27], "pronasale": [30], "subnasale": [33], "upper_lip": [51], "lower_lip": [57], "menton": [8], "stomion": [62, 66]}
HEAD_LABELS = pp.FACE + [pp.HAIR, pp.HAT]


def stats(e):
    e = np.asarray(e, dtype=np.float64)
    if e.size == 0:
        return None
    return {"n": int(e.size), "mean": float(e.mean()), "median": float(np.median(e)), "rms": float(np.sqrt(np.mean(e ** 2))),
            "p90": float(np.percentile(e, 90)), "p95": float(np.percentile(e, 95)), "max": float(e.max())}


def scaled(s, k):
    return None if s is None else {a: (b if a == "n" else b / k) for a, b in s.items()}


class Flame:
    def __init__(self):
        ptc.install_chumpy_shim()
        fd = pickle.load(open(ptc.flame_model("generic_model.pkl"), "rb"), encoding="latin1")
        self.F = np.asarray(fd["f"], dtype=np.int32)
        emb = np.load(ptc.LMK_EMB, allow_pickle=True, encoding="latin1").item()
        self.lf = np.asarray(emb["full_lmk_faces_idx"]).reshape(-1).astype(np.int64)
        self.lb = np.asarray(emb["full_lmk_bary_coords"]).reshape(-1, 3)
        m = pickle.load(open(ptc.FLAME_MASKS, "rb"), encoding="latin1")
        self.masks = {k: np.asarray(v) for k, v in m.items()}
        drop = np.zeros(5023, bool)
        for k in ("left_ear", "right_ear", "neck", "left_eyeball", "right_eyeball"):
            drop[self.masks[k]] = True
        self.tri_head = self.F[~drop[self.F].any(1)]          # head without ears / neck / eyeballs
        self.head_vertices = np.nonzero(~drop)[0]
        vt = np.asarray(fd["v_template"])
        L = self.lmk(vt)
        self.midline = np.nonzero((np.abs(vt[:, 0]) < 0.0015) & (vt[:, 2] > L[0, 2]) & (vt[:, 1] > L[8, 1] - 0.004) & (vt[:, 1] < L[27, 1] + 0.055))[0]

    def lmk(self, V):
        return np.einsum("lk,lkc->lc", self.lb, V[self.F[self.lf]])

    def ear_tragus(self, V, side):
        ids = self.masks[side]
        P = V[ids]
        band = np.abs(P[:, 1] - np.median(P[:, 1])) < 0.25 * np.ptp(P[:, 1])
        return P[band][np.argmax(P[band, 2])]


def raster(P2, tris, shape):
    """union of the projected triangles (one fill per triangle: a single multi-polygon fillPoly is even-odd, so
    overlapping front / back faces would cancel)"""
    m = np.zeros(shape[:2], np.uint8)
    for t in np.round(P2[tris] * 4).astype(np.int32):
        cv2.fillConvexPoly(m, t, 1, lineType=cv2.LINE_8, shift=2)
    return m.astype(bool)


def edges(mask, y):
    xs = np.nonzero(mask[y])[0]
    return (xs[0], xs[-1]) if xs.size else (None, None)


# ------------------------------------------------------------------ front
def eval_front(fl, V, meta, align, overlays, out_dir):
    img = cv2.imread(str(align / "front.png"))
    lab = np.array(Image.open(align / "front_parsing.png"))
    lab = lab[..., 0] if lab.ndim == 3 else lab
    cam = meta["camera"]
    R = np.asarray(cam["R"])
    proj = lambda X: ptc.project_persp((R @ X.T).T, cam["sc"], cam["f_px"], cam["tx"], cam["ty"])[0]

    P478, _ = __import__("likeness_mp").detect(img)
    if P478 is None:
        return {"error": "no face detected on the front photo"}
    obs = P478[ptc.MP_TO_IBUG68, :2]
    iod = float(np.linalg.norm(obs[45] - obs[36]))
    mdl = proj(fl.lmk(V))
    err = np.linalg.norm(mdl - obs, axis=1)
    lm = {"all": stats(err)}
    lm.update({k: stats(err[list(r)]) for k, r in REGIONS.items()})
    lm_n = {k: scaled(v, iod) for k, v in lm.items()}

    # face outline rows: eye line .. just above the chin
    face = np.isin(lab, pp.FACE)
    model = raster(proj(V), fl.tri_head, img.shape)
    y0, y1 = int(obs[36:48, 1].mean()), int(obs[8, 1] - 0.04 * (obs[8, 1] - obs[27, 1]))
    occl = {pp.HAIR, pp.LEAR, pp.REAR, pp.HAT, pp.EARRING}
    el, er, wd, used, skipped = [], [], [], 0, 0
    W = img.shape[1]
    for y in range(y0, y1):
        pl, pr = edges(face, y)
        ml, mr = edges(model, y)
        if pl is None or ml is None:
            continue
        bad_l = lab[y, max(pl - 4, 0)] in occl
        bad_r = lab[y, min(pr + 4, W - 1)] in occl
        if not bad_l:
            el.append(ml - pl)
        if not bad_r:
            er.append(pr - mr)      # positive = model edge inside the photo edge (model too narrow)
        if not bad_l and not bad_r:
            wd.append(((mr - ml) - (pr - pl), pr - pl))
            used += 1
        else:
            skipped += 1
    side_err = np.abs(np.concatenate([el, er])) if (el or er) else np.zeros(0)
    outline = {"rows": used, "rows_occluded": skipped, "edge_err_px": stats(side_err), "edge_err_iod": scaled(stats(side_err), iod),
               # total width difference over total photo width (a per-row mean would be dominated by the narrow chin rows)
               "width_err_pct_mean": float(100 * sum(d for d, _ in wd) / max(sum(w for _, w in wd), 1)) if wd else None,
               "edge_bias_px": float(np.mean(np.concatenate([np.asarray(el) * -1, np.asarray(er) * -1]))) if (el or er) else None}
    # edge_bias_px > 0: the model is wider than the photo face (edges outside), < 0: narrower

    if overlays:
        o = img.copy()
        for m, c in ((face, (0, 255, 0)), (model, (255, 80, 0))):
            cs, _ = cv2.findContours(m.astype(np.uint8), cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)
            cv2.drawContours(o, cs, -1, c, 2)
        cv2.line(o, (0, y0), (W, y0), (200, 200, 200), 1); cv2.line(o, (0, y1), (W, y1), (200, 200, 200), 1)
        for a, b in zip(obs, mdl):
            cv2.line(o, tuple(int(v) for v in a), tuple(int(v) for v in b), (0, 255, 255), 1)
            cv2.circle(o, tuple(int(v) for v in a), 3, (0, 255, 0), -1)
            cv2.circle(o, tuple(int(v) for v in b), 3, (0, 0, 255), -1)
        cv2.imwrite(str(out_dir / "front.png"), o)
    return {"iod_px": iod, "landmarks_px": lm, "landmarks_iod": lm_n, "outline": outline}


# ------------------------------------------------------------------ profiles
def fit_side_camera(fl, V, pts, facing, contour=None):
    L3 = fl.lmk(V)
    # pick the ear whose x sign matches the visible side (as the fitter does)
    want = -1.0 if facing == "right" else 1.0
    ear = "left_ear" if np.sign(V[fl.masks["left_ear"]][:, 0].mean()) == want else "right_ear"
    src, dst = [], []
    for n, ids in PT_LMK.items():
        if n in pts:
            src.append(L3[ids].mean(0)); dst.append(pts[n])
    if "tragus" in pts:
        src.append(fl.ear_tragus(V, ear)); dst.append(pts["tragus"])
    src, dst = np.asarray(src), np.asarray(dst, dtype=np.float64)
    # the ear is a weak anchor (generic ear position, silhouette-guessed tragus): weighted as the fitter does
    wpt = np.ones(len(src)); wpt[-1] = 0.4 if "tragus" in pts else 1.0

    def proj(c, X):
        R = ptc.rodrigues(c[:3]); Y = X @ R.T
        return np.stack([np.exp(c[3]) * Y[:, 0] + c[4], -np.exp(c[3]) * Y[:, 1] + c[5]], 1)
    yaw = np.pi / 2 if facing == "right" else -np.pi / 2
    s0 = abs(pts["nasion"][1] - pts["menton"][1]) / max(abs(L3[27, 1] - L3[8, 1]), 1e-4)
    c0 = np.array([0, yaw, 0, np.log(s0), 0, 0], float)
    p = proj(c0, src); c0[4:] = (dst - p).mean(0)
    if contour is None:
        c = least_squares(lambda c: ((proj(c, src) - dst) * wpt[:, None]).ravel(), c0, loss="soft_l1", f_scale=8.0).x
    else:   # points + the face profile (FLAME midline vs the photo's most forward face pixel per row, brows..chin)
        rows, front, y0, y1 = contour
        mid = V[fl.midline]

        def res(c):
            pm = proj(c, mid)
            inr = (pm[:, 1] >= y0) & (pm[:, 1] <= y1)
            return np.concatenate([((proj(c, src) - dst) * wpt[:, None]).ravel(), np.where(inr, 0.5 * (pm[:, 0] - np.interp(pm[:, 1], rows, front)), 0.0)])
        # a profile camera: yaw within 20 deg of side-on, pitch / roll within 17 deg. Midline points alone cannot see
        # yaw (a turned head can lay its midline on the photo's profile), so it must be bounded, not free.
        lo = np.array([-0.30, yaw - 0.35, -0.30, c0[3] - 1.0, -np.inf, -np.inf])
        hi = np.array([0.30, yaw + 0.35, 0.30, c0[3] + 1.0, np.inf, np.inf])
        c = least_squares(lambda c: ((proj(c, src) - dst) * wpt[:, None]).ravel(), c0, bounds=(lo, hi), loss="soft_l1", f_scale=8.0).x
        c = least_squares(res, c, bounds=(lo, hi), loss="soft_l1", f_scale=8.0).x
    return (lambda X: proj(c, X)), np.linalg.norm(proj(c, src) - dst, axis=1), ear


def eval_profile(fl, V, align, view, entry, overlays, out_dir):
    img = cv2.imread(str(align / entry["image"]))
    lab = np.array(Image.open(align / entry["parsing"]))
    lab = lab[..., 0] if lab.ndim == 3 else lab
    if not fsil.is_profile(lab):
        return {"error": "three-quarter view (both eyes visible): not scored as a profile"}
    pts = {k: np.array([v["x"], v["y"]], float) for k, v in entry["points"].items()}
    if not all(k in pts for k in ("nasion", "pronasale", "menton", "tragus")):
        return {"error": "profile points missing"}
    facing = "right" if pts["pronasale"][0] > pts["tragus"][0] else "left"
    dirn = 1 if facing == "right" else -1
    fh = abs(pts["menton"][1] - pts["nasion"][1])
    H, W = lab.shape
    fr0 = pp._rows_front(np.isin(lab, pp.FACE), dirn)
    okr = ~np.isnan(fr0)
    contour = (np.nonzero(okr)[0].astype(float), fr0[okr], pts.get("glabella", pts["nasion"])[1] - 0.10 * fh, pts["menton"][1] - 0.03 * fh)
    proj, pt_err, ear = fit_side_camera(fl, V, pts, facing, contour)

    # profile contour: glabella..menton rows, most forward face pixel vs most forward model pixel
    face = np.isin(lab, pp.FACE)
    model = raster(proj(V), fl.tri_head, img.shape)
    fr_p, fr_m = pp._rows_front(face, dirn), pp._rows_front(model, dirn)
    y0 = int(pts.get("glabella", pts["nasion"])[1] - 0.10 * fh); y1 = int(pts["menton"][1] - 0.03 * fh)
    rows = np.arange(max(y0, 0), min(y1, H))
    ok = ~np.isnan(fr_p[rows]) & ~np.isnan(fr_m[rows])
    prof = dirn * (fr_m[rows][ok] - fr_p[rows][ok])          # >0: model sticks out beyond the photo profile

    # cranium: rays from the tragus, from straight forward-up (-70 deg) over the apex to the back (+100 deg)
    head_p = np.isin(lab, HEAD_LABELS)
    head_m = raster(proj(V), fl.tri_head, img.shape)
    box = entry.get("parse_box")
    c = pts["tragus"]
    brow_y = pts.get("glabella", pts["nasion"])[1]
    cr_skin, cr_hair, rays = [], [], []
    for th in np.radians(np.arange(-70, 101, 4)):
        d = np.array([-dirn * np.sin(th), -np.cos(th)])    # th=0 straight up; negative = toward the face
        rr = np.arange(0, 1.6 * fh, 1.0)
        xy = c[None] + rr[:, None] * d[None]
        inb = (xy[:, 0] >= 0) & (xy[:, 0] < W) & (xy[:, 1] >= 0) & (xy[:, 1] < H)
        xy, rr = xy[inb].astype(int), rr[inb]
        hp, hm = head_p[xy[:, 1], xy[:, 0]], head_m[xy[:, 1], xy[:, 0]]
        if not hp.any() or not hm.any():
            continue
        ip, im = np.nonzero(hp)[0][-1], np.nonzero(hm)[0][-1]
        if xy[ip, 1] > brow_y:          # the outline point must lie above the brows (skull, not face)
            continue
        if ip >= len(rr) - 1:            # head runs off the frame: cannot score
            continue
        if box is not None and min(xy[ip, 0] - box[0], box[0] + box[2] - 1 - xy[ip, 0], xy[ip, 1] - box[1], box[1] + box[2] - 1 - xy[ip, 1]) < 4:
            continue                     # outline on the edge of the parsed crop: the crop, not the head
        k = max(ip - 3, 0)
        lbl = lab[xy[k, 1], xy[k, 0]]
        e = rr[im] - rr[ip]              # >0: model skull outside the photo outline
        (cr_hair if lbl == pp.HAIR else cr_skin).append(e)
        rays.append((xy[ip], xy[im], lbl == pp.HAIR))

    if len(cr_skin) < 5:       # a stray skin ray under a fringe is not a visible skull: score only real bald outlines
        cr_skin = []
    res = {"facing": facing, "ear_used": ear, "face_height_px": fh,
           "profile_points_px": stats(pt_err), "profile_points_fh": scaled(stats(pt_err), fh),
           "profile_contour_px": stats(np.abs(prof)), "profile_contour_fh": scaled(stats(np.abs(prof)), fh),
           "profile_contour_bias_px": float(prof.mean()) if prof.size else None,
           "cranium_skin_px": stats(np.abs(cr_skin)), "cranium_skin_fh": scaled(stats(np.abs(cr_skin)), fh),
           "cranium_skin_bias_px": float(np.mean(cr_skin)) if cr_skin else None,
           "cranium_hair_bias_px": float(np.mean(cr_hair)) if cr_hair else None, "cranium_hair_rays": len(cr_hair),
           # under hair the skull is unseen: only a model skull poking OUT of the hair outline is an error
           "cranium_hair_out_fh": float(np.mean(np.maximum(cr_hair, 0)) / fh) if cr_hair else None}
    if overlays:
        o = img.copy()
        for m, col in ((head_p, (0, 255, 0)), (head_m, (255, 80, 0))):
            cs, _ = cv2.findContours(m.astype(np.uint8), cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_NONE)
            cv2.drawContours(o, cs, -1, col, 2)
        for a, b, hair in rays:
            cv2.line(o, tuple(int(v) for v in a), tuple(int(v) for v in b), (0, 165, 255) if hair else (0, 0, 255), 2)
        cv2.circle(o, tuple(int(v) for v in c), 6, (255, 0, 255), -1)
        cv2.imwrite(str(out_dir / f"{view}.png"), o)
    return res


def evaluate(fit_dir: Path, align: Path, overlays=True) -> dict:
    meta = json.load(open(fit_dir / "character_meta.json"))
    V = np.load(fit_dir / "flame_posed.npy").astype(np.float64)
    al = json.load(open(align / "alignment.json"))["views"]
    fl = Flame()
    out_dir = fit_dir / "eval"
    out_dir.mkdir(exist_ok=True)
    rep = {"fit_dir": str(fit_dir), "front": eval_front(fl, V, meta, align, overlays, out_dir)}
    for view in ("left", "right"):
        if view in al and al[view].get("points"):
            rep[view] = eval_profile(fl, V, align, view, al[view], overlays, out_dir)
    rep["summary"] = summarize(rep)
    return rep


def summarize(rep):
    f = rep["front"]
    s = {"front_lmk_rms_iod": f.get("landmarks_iod", {}).get("all", {}).get("rms"),
         "front_jaw_rms_iod": f.get("landmarks_iod", {}).get("jaw", {}).get("rms"),
         "front_outline_mean_iod": (f.get("outline", {}).get("edge_err_iod") or {}).get("mean"),
         "front_width_err_pct": f.get("outline", {}).get("width_err_pct_mean")}
    for v in ("left", "right"):
        if v in rep and "error" not in rep[v]:
            s[f"{v}_points_rms_fh"] = (rep[v]["profile_points_fh"] or {}).get("rms")
            s[f"{v}_contour_mean_fh"] = (rep[v]["profile_contour_fh"] or {}).get("mean")
            s[f"{v}_cranium_skin_mean_fh"] = (rep[v]["cranium_skin_fh"] or {}).get("mean")
            s[f"{v}_cranium_skin_bias_px"] = rep[v]["cranium_skin_bias_px"]
            s[f"{v}_cranium_hair_out_fh"] = rep[v]["cranium_hair_out_fh"]
    return s


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("fit_dir"); ap.add_argument("align_dir")
    ap.add_argument("--json", default=""); ap.add_argument("--no-overlays", action="store_true")
    a = ap.parse_args()
    rep = evaluate(Path(a.fit_dir), Path(a.align_dir), overlays=not a.no_overlays)
    js = json.dumps(rep, indent=1)
    if a.json:
        Path(a.json).write_text(js)
    print(json.dumps(rep["summary"], indent=1))


if __name__ == "__main__":
    main()
