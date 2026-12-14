#!/usr/bin/env python3
"""Phase 20 likeness evaluation of a reconstructed head against the subject's photos (independent of the fit).

  front : the head rendered frontally (textured, neutral expression) -> MediaPipe 478 -> similarity-aligned to the
          photo's MediaPipe 478 (likeness_mp.score): error in % of the photo inter-ocular distance per region, and
          scale-free proportions. The photo smiles and the head is neutral, so 'mouth' is reported but not trusted.
  side  : the head rendered in exact profile -> silhouette -> the same profile points as the Photo Workspace
          (photo_points.profile_points) -> forward profile curve between brow ridge and chin, normalised to the
          nasion-menton height, compared with the photo's curve (from its BiSeNet parsing). Error in % of that height.
          Also nose projection (tip ahead of nasion) and chin projection ratios.

usage: likeness_eval.py <head.obj> <regions.json> <obs_dir> <out_dir> [--texture skin.png]
"""
import json, math, os, sys
import numpy as np
import cv2
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gen_param_icons as gi     # numpy z-buffer renderer
import photo_points as pp        # profile point detector (same as the Photo Workspace)
import likeness_mp as lm             # MediaPipe likeness metric

EYE_TEX = None


def raster(sx, sy, z, F, ok, W, H):
    """z-buffer of screen-space triangles (z: larger = nearer)"""
    depth = np.full((H, W), -np.inf); tid = np.full((H, W), -1, np.int64); bary = np.zeros((H, W, 3))
    for t in np.nonzero(ok)[0]:
        a, b, c = F[t]
        x0, y0, x1, y1, x2, y2 = sx[a], sy[a], sx[b], sy[b], sx[c], sy[c]
        area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        if area >= 0:
            continue
        xa, xb = int(max(0, np.floor(min(x0, x1, x2)))), int(min(W - 1, np.ceil(max(x0, x1, x2))))
        ya, yb = int(max(0, np.floor(min(y0, y1, y2)))), int(min(H - 1, np.ceil(max(y0, y1, y2))))
        if xa > xb or ya > yb:
            continue
        xs, ys = np.meshgrid(np.arange(xa, xb + 1) + 0.5, np.arange(ya, yb + 1) + 0.5)
        w0 = ((x1 - xs) * (y2 - ys) - (x2 - xs) * (y1 - ys)) / area
        w1 = ((x2 - xs) * (y0 - ys) - (x0 - xs) * (y2 - ys)) / area
        w2 = 1 - w0 - w1
        m = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
        zz = w0 * z[a] + w1 * z[b] + w2 * z[c]
        sub = depth[ya:yb + 1, xa:xb + 1]
        m &= zz > sub
        if not m.any():
            continue
        sub[m] = zz[m]
        tid[ya:yb + 1, xa:xb + 1][m] = t
        bary[ya:yb + 1, xa:xb + 1][m] = np.stack([w0[m], w1[m], w2[m]], -1)
    return tid, bary


def photo_camera_compare(V, F, FT, VT, tex, regions, cam, psi_offsets, photo, out):
    """the head through the FITTED front camera, split with and overlaid on the photo (Character Creator 'compare')"""
    R = np.array(cam["R"]); sc, f, tx, ty = cam["sc"], cam["f_px"], cam["tx"], cam["ty"]
    H, W = photo.shape[:2]
    k = 0.5                                     # half resolution
    Vr = V @ R.T
    d_cam = max(0.05, f / max(sc, 1e-3))
    ps = f / np.maximum(0.25 * d_cam, d_cam - Vr[:, 2])
    sx, sy = (ps * Vr[:, 0] + tx) * k, (-ps * Vr[:, 1] + ty) * k
    names = regions["names"]; vr = np.array(regions["vertex_region"])
    ok = ~np.isin(vr[F[:, 0]], [names.index(n) for n in ("Eyelashes", "Hair cap", "Hair tie") if n in names])
    Wk, Hk = int(W * k), int(H * k)
    tid, bary = raster(sx, sy, Vr[:, 2], F, ok, Wk, Hk)
    hit = tid >= 0
    tt = np.clip(tid, 0, None)
    fn = np.cross(Vr[F[:, 1]] - Vr[F[:, 0]], Vr[F[:, 2]] - Vr[F[:, 0]])
    fn /= np.linalg.norm(fn, axis=1, keepdims=True) + 1e-12
    lum = np.clip(0.55 + 0.5 * np.abs(fn[tt, 2]), 0, 1.1)
    ft = np.clip(FT[tt], 0, None)
    uv = bary[..., 0:1] * VT[ft[..., 0]] + bary[..., 1:2] * VT[ft[..., 1]] + bary[..., 2:3] * VT[ft[..., 2]]
    th, tw = tex.shape[:2]
    alb = tex[np.clip(((1 - uv[..., 1]) * (th - 1)).astype(int), 0, th - 1), np.clip((uv[..., 0] * (tw - 1)).astype(int), 0, tw - 1)] / 255.0
    if EYE_TEX is not None:
        eye = np.isin(vr[F[tt, 0]], [names.index("Eyeball")])
        eh, ew = EYE_TEX.shape[:2]
        ealb = EYE_TEX[np.clip(((1 - uv[..., 1]) * (eh - 1)).astype(int), 0, eh - 1), np.clip((uv[..., 0] * (ew - 1)).astype(int), 0, ew - 1)] / 255.0
        alb = np.where(eye[..., None], ealb, alb)
    small = cv2.resize(photo, (Wk, Hk))[..., ::-1] / 255.0
    rend = np.where(hit[..., None], np.clip(alb * lum[..., None], 0, 1), small)
    ys, xs = np.nonzero(hit)
    cx = int(np.median(xs))
    split = small.copy(); split[:, cx:] = rend[:, cx:]
    edge = hit ^ cv2.erode(hit.astype(np.uint8), np.ones((3, 3), np.uint8)).astype(bool)
    over = small.copy(); over[edge] = [0.1, 1.0, 0.2]
    y0, y1, x0, x1 = max(0, ys.min() - 20), min(Hk, ys.max() + 20), max(0, xs.min() - 20), min(Wk, xs.max() + 20)
    sheet = np.concatenate([small[y0:y1, x0:x1], split[y0:y1, x0:x1], rend[y0:y1, x0:x1], over[y0:y1, x0:x1]], axis=1)
    Image.fromarray((np.clip(sheet, 0, 1) * 255).astype(np.uint8)).save(os.path.join(out, "compare_front_camera.png"))


def load_obj_uv(path):
    V, VT, F, FT = [], [], [], []
    for line in open(path):
        if line.startswith("v "):
            V.append([float(x) for x in line.split()[1:4]])
        elif line.startswith("vt "):
            VT.append([float(x) for x in line.split()[1:3]])
        elif line.startswith("f "):
            toks = [t.split("/") for t in line.split()[1:]]
            vi = [int(t[0]) - 1 for t in toks]
            ti = [int(t[1]) - 1 if len(t) > 1 and t[1] else -1 for t in toks]
            for k in range(1, len(vi) - 1):
                F.append([vi[0], vi[k], vi[k + 1]])
                FT.append([ti[0], ti[k], ti[k + 1]])
    return np.array(V), np.array(VT) if VT else np.zeros((1, 2)), np.array(F), np.array(FT)


def render_view(V, F, FT, VT, tex, regions, yaw_deg, R=900, fov=20.0, textured=True):
    names = regions["names"]
    vr = np.array(regions["vertex_region"])
    hide = {names.index(n) for n in ("Eyelashes", "Hair cap", "Hair tie") if n in names}
    tri_ok = ~np.isin(vr[F[:, 0]], list(hide))
    fn = np.cross(V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]])
    vn = np.zeros_like(V)
    for k in range(3):
        np.add.at(vn, F[:, k], fn)
    vn /= np.linalg.norm(vn, axis=1, keepdims=True) + 1e-12
    skin = V[np.isin(vr, [names.index(n) for n in ("Skull", "Chin", "Forehead") if n in names])]
    c = (skin.min(0) + skin.max(0)) / 2
    d = 0.17 / math.tan(math.radians(fov) / 2)   # the head fills ~80 % of the frame height
    a = math.radians(yaw_deg)
    eye = c + np.array([d * math.sin(a), 0.0, d * math.cos(a)])
    gi.R = R
    rd = gi.render(V, F, tri_ok, eye, c, fov, vn)
    hit, tid, bary = rd["hit"], rd["tid"], rd["bary"]
    tt = np.clip(tid, 0, None)
    lum = np.clip(0.55 + 0.50 * np.clip(rd["n"] @ np.array([0.0, 0.25, 1.0]) / np.linalg.norm([0, 0.25, 1]), 0, 1), 0, 1)
    alb = np.full((R, R, 3), 0.78, np.float32)
    if textured and tex is not None:
        has = (FT[tt] >= 0).all(-1) & hit           # faces without UVs (eyes, teeth) stay clay
        ft = np.clip(FT[tt], 0, None)
        uv = (bary[..., 0:1] * VT[ft[..., 0]] + bary[..., 1:2] * VT[ft[..., 1]] + bary[..., 2:3] * VT[ft[..., 2]])
        th, tw = tex.shape[:2]
        x = np.clip((uv[..., 0] * (tw - 1)).astype(int), 0, tw - 1)
        y = np.clip(((1 - uv[..., 1]) * (th - 1)).astype(int), 0, th - 1)
        alb = np.where(has[..., None], tex[y, x].astype(np.float32) / 255.0, alb)
        if EYE_TEX is not None:   # eyeballs use the eye texture, not the skin atlas
            eye = np.isin(vr[F[tt, 0]], [names.index("Eyeball")]) & has
            eh, ew = EYE_TEX.shape[:2]
            ex = np.clip((uv[..., 0] * (ew - 1)).astype(int), 0, ew - 1)
            ey = np.clip(((1 - uv[..., 1]) * (eh - 1)).astype(int), 0, eh - 1)
            alb = np.where(eye[..., None], EYE_TEX[ey, ex].astype(np.float32) / 255.0, alb)
    img = np.where(hit[..., None], alb * lum[..., None], np.array([0.92, 0.92, 0.92]))
    # labels (BiSeNet classes) for the profile detector
    cls = {"Nose bridge": pp.NOSE, "Nose tip": pp.NOSE, "Nose wing": pp.NOSE, "Nostril sill": pp.NOSE, "Upper lip": pp.ULIP,
           "Lower lip": pp.LLIP, "Ear": pp.LEAR, "Neck": pp.NECK, "Eyeball": pp.LEYE}
    vcls = np.array([cls.get(n, pp.SKIN) for n in names])[vr]
    lab = np.where(hit, vcls[F[tt, 0]], 0)
    return (np.clip(img, 0, 1) * 255).astype(np.uint8), lab


def profile_curve(lab):
    """forward profile u(y) between brow ridge and chin, normalised: y 0 = nasion, 1 = menton; u in units of that height"""
    r = pp.profile_points(lab)
    if not r:
        return None
    P, facing = r["points"], r["facing"]
    face = np.isin(lab, pp.FACE)
    dirn = 1 if facing == "right" else -1
    fr = pp._rows_front(face, dirn)
    ny, my = P["nasion"][1], P["menton"][1]
    h = max(1.0, my - ny)
    ux = P["nasion"][0]
    ys = np.linspace(-0.35, 1.0, 55)          # from the brow / lower forehead to the chin bottom
    u = []
    for t in ys:
        yy = int(round(ny + t * h))
        u.append(dirn * (fr[yy] - ux) / h if 0 <= yy < len(fr) and not np.isnan(fr[yy]) else np.nan)
    u = np.array(u)
    tip = dirn * (P["pronasale"][0] - ux) / h
    chin = dirn * (P["pogonion"][0] - ux) / h
    lipu = dirn * (P["upper_lip"][0] - ux) / h
    return {"ys": ys.tolist(), "u": u.tolist(), "nose_projection": tip, "chin_projection": chin, "upper_lip_projection": lipu,
            "nose_length": (P["subnasale"][1] - ny) / h}


def main():
    head, regp, obs, out = sys.argv[1:5]
    texp = sys.argv[sys.argv.index("--texture") + 1] if "--texture" in sys.argv else None
    os.makedirs(out, exist_ok=True)
    V, VT, F, FT = load_obj_uv(head)
    regions = json.load(open(regp))
    assert len(regions["vertex_region"]) == len(V), "regions do not match the head"
    tex = np.array(Image.open(texp).convert("RGB")) if texp else None
    global EYE_TEX
    eyep = os.path.join(os.path.dirname(head), "eye.png")
    EYE_TEX = np.array(Image.open(eyep).convert("RGB")) if os.path.exists(eyep) else None
    metap = os.path.join(os.path.dirname(head), "character_meta.json")
    if tex is not None and os.path.exists(metap):
        meta = json.load(open(metap))
        if "camera" in meta:
            photo_camera_compare(V, F, FT, VT, tex, regions, meta["camera"], None, cv2.imread(os.path.join(obs, "front.png")), out)
    res = {"head": head}
    # ---- front ----
    img, _ = render_view(V, F, FT, VT, tex, regions, 0.0)
    Image.fromarray(img).save(os.path.join(out, "render_front.png"))
    photo = cv2.imread(os.path.join(obs, "front.png"))
    Pp, _ = lm.detect(photo)
    Pr, _ = lm.detect(cv2.cvtColor(img, cv2.COLOR_RGB2BGR))
    if Pp is None or Pr is None:
        res["front"] = {"error": "MediaPipe failed on " + ("photo" if Pp is None else "render")}
    else:
        tgt = {"landmarks": Pp[:, :2].tolist(), "ratios": lm.ratios(Pp[:, :2])}
        res["front"] = lm.score(tgt, Pr[:, :2])
    # ---- profiles ----
    obsj = json.load(open(os.path.join(obs, "obs.json")))["panels"]
    res["profiles"] = {}
    for view in ("left", "right"):
        if view not in obsj:
            continue
        plab = np.array(Image.open(os.path.join(obs, view + "_parsing.png")))
        plab = plab[..., 0] if plab.ndim == 3 else plab
        pc = profile_curve(plab)
        if not pc:
            continue
        best = None
        for yaw in (90.0, -90.0):
            rimg, rlab = render_view(V, F, FT, VT, tex, regions, yaw, textured=False)
            rc = profile_curve(rlab)
            if rc and (best is None or (rc["nose_projection"] > 0)):   # the profile facing the same way as the photo
                r_face = pp.profile_points(rlab)["facing"]
                p_face = pp.profile_points(plab)["facing"]
                if r_face == p_face:
                    best = (rc, rimg, yaw)
        if not best:
            continue
        rc, rimg, yaw = best
        Image.fromarray(rimg).save(os.path.join(out, f"render_{view}.png"))
        a, b = np.array(pc["u"]), np.array(rc["u"])
        m = ~np.isnan(a) & ~np.isnan(b)
        res["profiles"][view] = {
            "curve_err_pct_mean": float(100 * np.mean(np.abs(a[m] - b[m]))) if m.any() else None,
            "curve_err_pct_max": float(100 * np.max(np.abs(a[m] - b[m]))) if m.any() else None,
            "photo": {k: pc[k] for k in ("nose_projection", "chin_projection", "upper_lip_projection", "nose_length")},
            "render": {k: rc[k] for k in ("nose_projection", "chin_projection", "upper_lip_projection", "nose_length")},
            "photo_curve": pc["u"], "render_curve": rc["u"], "ys": pc["ys"], "yaw": yaw}
    json.dump(res, open(os.path.join(out, "likeness.json"), "w"), indent=1)
    f = res.get("front", {})
    print(json.dumps({"front": {k: f.get(k) for k in f if k not in ("per_landmark",)} if isinstance(f, dict) else f,
                      "profiles": {v: {k: x for k, x in d.items() if k not in ("photo_curve", "render_curve", "ys")} for v, d in res["profiles"].items()}},
                     indent=1, default=float)[:3000])


if __name__ == "__main__":
    main()
