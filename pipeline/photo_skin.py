"""Skin atlas from every photo of a person: full-face coverage, aligned features, lighting removed, multi-band blend.

The first baker (photo_to_character.project_frontal_uv_skin) kept an ellipse in the middle of the face and 30 % of its
mid-scale detail; the forehead, temples, outer cheeks, jaw, ears and neck were filler. Here every texel takes the
photos that see it best:
  1. each photo is projected through its own camera with a z-buffer visibility test;
  2. eyelid and lip landmarks correct the remaining misalignment in the photo (a smooth image warp);
  3. a face parse keeps skin, nose, lips, ears, neck and brows; hair, background, clothes, eyeballs and teeth are left out;
  4. the broad shading (order-2 spherical harmonics of luminance) is divided out of each photo;
  5. photos are colour-matched to the front one and blended per frequency band, so detail comes from one photo and the
     tone changes smoothly;
  6. texels no photo saw take the mirrored side if that was seen, then a smooth continuation with matching fine grain.
Outputs: atlas (RGB float), provenance, the brow coverage and measured colours."""
from __future__ import annotations

import os

import cv2
import numpy as np

from photo_stereo import raster, vertex_normals

MODE = os.environ.get("CC_PHOTO_SKIN", "full").strip().lower()        # full | legacy
SIZE = int(os.environ.get("CC_PHOTO_SKIN_SIZE", "1536"))       # about one texel per pixel of a 1000 px wide portrait
KEEP = (1, 7, 8, 10, 12, 13, 14, 2, 3)          # CelebAMask-HQ: skin, ears, nose, lips, neck, brows
SHADING_STRENGTH = 0.85                          # share of the estimated broad shading that is removed
SHADING_RANGE = (0.55, 1.7)
HAIR = 17
EARS = (7, 8)
EYE_L = [33, 246, 161, 160, 159, 158, 157, 173, 133, 155, 154, 153, 145, 144, 163, 7]
EYE_R = [263, 466, 388, 387, 386, 385, 384, 398, 362, 382, 381, 380, 374, 373, 390, 249]
MOUTH_IN = [78, 191, 80, 81, 82, 13, 312, 311, 310, 415, 308, 324, 318, 402, 317, 14, 87, 178, 88, 95]
WARP_LMK = np.arange(36, 68)                     # iBUG eyelids and lips: the same points on the photo and on FLAME


def to_linear(x):
    return np.where(x <= 0.04045, x / 12.92, ((np.maximum(x, 0) + 0.055) / 1.055) ** 2.4)


def to_srgb(x):
    x = np.clip(x, 0, None)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * x ** (1 / 2.4) - 0.055)


def blur(im, s):
    """Gaussian blur; wide ones run at reduced size (a 60 px sigma at 2048 px costs seconds, and is smooth anyway)"""
    k = int(s // 4)
    if k < 2:
        return cv2.GaussianBlur(im, (0, 0), s)
    h, w = im.shape[:2]
    small = cv2.resize(im, (max(1, w // k), max(1, h // k)), interpolation=cv2.INTER_AREA)
    return cv2.resize(cv2.GaussianBlur(small, (0, 0), s / k), (w, h), interpolation=cv2.INTER_LINEAR)


class Atlas:
    """texel -> triangle and barycentrics of the skin mesh (built once per topology)"""

    def __init__(self, uvs, tris_v, tris_vt, size=SIZE):
        self.size, self.F = size, tris_v
        P = np.stack([uvs[:, 0] * size, (1.0 - uvs[:, 1]) * size], 1)
        T = P[tris_vt]
        area = (T[:, 1, 0] - T[:, 0, 0]) * (T[:, 2, 1] - T[:, 0, 1]) - (T[:, 2, 0] - T[:, 0, 0]) * (T[:, 1, 1] - T[:, 0, 1])
        ft = np.where((area > 0)[:, None], tris_vt[:, [0, 2, 1]], tris_vt)               # raster() keeps one orientation
        self.tri, bar = raster(P, np.ones(len(P)), ft, size, size)
        bar = bar.astype(np.float32)
        flip = (area > 0)[np.maximum(self.tri, 0)]
        bar[flip] = bar[flip][:, [0, 2, 1]]
        self.mask = self.tri >= 0
        self.y, self.x = np.nonzero(self.mask)
        self.fv, self.b = tris_v[self.tri[self.mask]], bar[self.mask].astype(np.float32)

    def interp(self, A):
        return np.einsum("nk,nkc->nc", self.b, np.asarray(A, np.float32)[self.fv])

    def image(self, a, fill=0.0):
        out = np.full((self.size, self.size) + a.shape[1:], fill, np.float32)
        out[self.mask] = a
        return out


def bilinear(im, q):
    """im sampled at the points q (n, 2; x, y), clamped at the border"""
    q = np.clip(q, 0, [im.shape[1] - 1.001, im.shape[0] - 1.001])
    i = q.astype(np.int32)
    f = (q - i).astype(np.float32)
    x, y, fx, fy = i[:, 0], i[:, 1], f[:, :1], f[:, 1:]
    return (im[y, x] * (1 - fx) + im[y, x + 1] * fx) * (1 - fy) + (im[y + 1, x] * (1 - fx) + im[y + 1, x + 1] * fx) * fy


def nearest(P, Q):
    """distance of each point of P to the nearest of the few points Q, one at a time (P has millions of rows)"""
    d = np.full(len(P), np.inf, np.float32)
    for q in np.asarray(Q, np.float32):
        e = P - q
        np.minimum(d, np.einsum("ij,ij->i", e, e), out=d)
    return np.sqrt(d)


def landmark_warp(proj, obs, scale):
    """smooth image displacement that carries the projected mesh landmarks onto the detected ones"""
    d = obs - proj
    d = d * np.minimum(1.0, 0.09 * scale / np.maximum(np.linalg.norm(d, axis=1, keepdims=True), 1e-6))
    mean = np.median(d, 0)
    s2 = 2 * (0.13 * scale) ** 2
    K = np.exp(-((proj[:, None] - proj[None]) ** 2).sum(2) / s2)
    W = np.linalg.solve(K + 0.15 * np.eye(len(K)), d - mean)
    c, R = proj.mean(0), 0.75 * scale

    def f(p):
        # evaluated on a coarse image grid (the field is smooth over ~0.1 face heights), then interpolated
        g = 0.02 * scale
        lo = p.min(0) - g
        n = np.ceil((p.max(0) - lo) / g).astype(int) + 2
        n = np.minimum(n, 400)
        X = np.stack(np.meshgrid(np.arange(n[0]), np.arange(n[1])), -1).reshape(-1, 2) * g + lo
        fall = np.exp(-((X - c) ** 2).sum(1, keepdims=True) / (2 * R * R))
        D = (np.exp(-((X[:, None] - proj[None]) ** 2).sum(2) / s2) @ W + mean * fall).reshape(n[1], n[0], 2).astype(np.float32)
        q = ((p - lo) / g).astype(np.float32)
        return bilinear(D, q)
    return f


def sh_basis(N):
    x, y, z = np.asarray(N, np.float32).T
    return np.stack([np.ones_like(x), x, y, z, x * y, y * z, x * z, x * x - y * y, 3 * z * z - 1], 1)


def fit_shading(lum, N, w):
    """broad log-luminance shading of a roughly even-coloured skin (robust); normalised to 0 at the frontal cheeks"""
    B = sh_basis(N)
    k = np.nonzero(w > 0.35)[0]
    k = k[:: max(1, len(k) // 40000)]
    y, A, ww = np.log(np.maximum(lum[k], 1e-3)), B[k], w[k].copy()
    reg = np.diag([0, 1, 1, 1, 4, 4, 4, 4, 4]) * 2e-3 * len(k)
    med = np.median(y)
    c = np.zeros(9)
    for _ in range(10):
        c = np.linalg.solve((A * ww[:, None]).T @ A + reg, (A * ww[:, None]).T @ (y - med))
        r = y - med - A @ c
        s = 1.48 * np.median(np.abs(r)) + 1e-3
        ww = w[k] / (1 + (r / (1.5 * s)) ** 2) * np.where(r < -1.5 * s, 0.35, 1.0)          # brows, stubble, nostrils are albedo
    return B @ c, c


def feather(mask, r):
    d = cv2.distanceTransform((mask > 0.5).astype(np.uint8), cv2.DIST_L2, 5)
    t = np.clip(d / max(r, 1.0), 0, 1)
    return (t * t * (3 - 2 * t)).astype(np.float32)


def loose_hair(view):
    """does scalp hair hang below the chin in this photo?"""
    p, _ = view["project"](np.asarray(view["lmk_mesh"])[[8, 27]])
    return view.get("parse") is not None and float((view["parse"][max(0, int(p[0, 1])):] == HAIR).sum()) > 0.012 * float(((p[0] - p[1]) ** 2).sum())


def keep_mask(view, unit):
    """photo pixels that are skin (float, feathered) and the hard exclusion of eyeballs and the inner mouth"""
    H, W = view["bgr"].shape[:2]
    lab = view.get("parse")
    L = view.get("lms478")
    if lab is not None:
        keep = np.isin(lab, KEEP).astype(np.uint8)
        # eyelid skin is labelled "eye" around the opening: keep it, the opening itself is cut below
        if L is not None:
            keep |= cv2.dilate(np.isin(lab, (4, 5)).astype(np.uint8), np.ones((3, 3), np.uint8))
        keep = cv2.morphologyEx(keep, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (max(3, int(unit * 0.02)) | 1,) * 2))
        # the first millimetres beside hair are its fringe and shadow
        r = max(2, int(0.045 * unit))
        hair = cv2.morphologyEx((lab == HAIR).astype(np.uint8), cv2.MORPH_OPEN, np.ones((3, 3), np.uint8))
        keep[cv2.dilate(hair, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * r + 1,) * 2)) > 0] = 0
        if view.get("around"):                           # collars and their shadow: loosely labelled in side and back photos
            c = cv2.morphologyEx(np.isin(lab, (9, 15, 16, 18)).astype(np.uint8), cv2.MORPH_OPEN, np.ones((3, 3), np.uint8))
            c = cv2.dilate(c, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * int(0.10 * unit) + 1,) * 2))
            keep[c > 0] = 0
        near = cv2.distanceTransform(1 - hair, cv2.DIST_L2, 5) if hair.any() else np.full((H, W), 1e6, np.float32)
        r = max(2, int(0.02 * unit))
        ears = cv2.dilate(np.isin(lab, EARS).astype(np.uint8), np.ones((2 * r + 1,) * 2, np.uint8))
        count, _, box, _ = cv2.connectedComponentsWithStats(ears)
        for x, y, w, h, area in box[1:count]:
            # an ear is over a third of the face height (chin to nose root); a shorter label stops above the lobe, which would
            # then be painted on the cheek as skin
            if 0.12 * unit < h < 0.45 * unit:
                e = max(3, int(0.45 * unit - h))
                cv2.ellipse(ears, (int(x + w / 2), int(y + h)), (int(0.6 * w + 0.03 * unit), e), 0, 0, 360, 1, -1)
        view["ear_px"] = cv2.GaussianBlur(ears.astype(np.float32), (0, 0), 0.5 * r)
        view["near_hair"] = np.clip(1.6 - near / (0.14 * unit), 0, 1).astype(np.float32)
    else:
        keep = np.zeros((H, W), np.uint8)
        cv2.fillConvexPoly(keep, cv2.convexHull(L[:, :2].astype(np.int32)), 1)
    hard = np.zeros((H, W), np.uint8)
    if L is not None:
        for ids, g in ((EYE_L, 0.012), (EYE_R, 0.012), (MOUTH_IN, 0.006)):
            m = np.zeros((H, W), np.uint8)
            cv2.fillPoly(m, [np.round(L[ids, :2]).astype(np.int32)], 1)
            if ids is not MOUTH_IN or m.sum() > 0.004 * unit * unit:            # closed lips keep their line
                k = max(1, int(unit * g)) * 2 + 1
                hard |= cv2.dilate(m, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (k, k)))
    f = feather(keep, 0.035 * unit)
    f *= feather(1 - hard, max(2.0, 0.008 * unit))
    # photo border
    b = np.ones((H, W), np.uint8)
    b[:2], b[-2:], b[:, :2], b[:, -2:] = 0, 0, 0, 0
    return f * feather(b, 0.02 * unit)


def bands_of(im, w, sig):
    """yield (index, band) of a weighted image, fine to coarse, the last one being the low-pass rest (holes do not bleed)"""
    base = im
    for b, s in enumerate(sig):
        low = blur(im * w[..., None], s) / np.maximum(blur(w, s), 1e-4)[..., None]
        yield b, np.where(w[..., None] > 1e-3, base - low, 0).astype(np.float32)
        base = low
    yield len(sig), base


def push_pull(im, w, steps=60):
    """smooth (membrane) continuation of im (h, w, c) from the texels with weight w: coarse-to-fine diffusion"""
    if min(w.shape) <= 8:
        return np.broadcast_to((im * w[..., None]).sum((0, 1)) / max(float(w.sum()), 1e-6), im.shape).astype(np.float32).copy()
    h, wd = w.shape
    size = (max(1, wd // 2), max(1, h // 2))
    w2 = cv2.resize(w, size, interpolation=cv2.INTER_AREA)
    im2 = cv2.resize(im * w[..., None], size, interpolation=cv2.INTER_AREA) / np.maximum(w2, 1e-6)[..., None]
    out = cv2.resize(push_pull(im2, w2, steps), (wd, h), interpolation=cv2.INTER_LINEAR)
    k = np.clip(w, 0, 1)[..., None]
    for _ in range(steps if h <= 512 else 2):
        out = im * k + cv2.blur(out, (3, 3)) * (1 - k)
    return out.astype(np.float32)


def tame_chroma(im, ref, limit=1.5):
    """dark lines (lashes, the lip seam) lose their colour noise: each channel's ratio to luminance stays near ref's"""
    c = np.float32([0.2126, 0.7152, 0.0722])
    lum, lr = np.maximum(im @ c, 1e-3)[..., None], np.maximum(ref @ c, 1e-3)[..., None]
    hue, hr = im / lum, np.maximum(ref / lr, 1e-3)
    t = np.clip((0.45 - lum / lr) / 0.25, 0, 1)                                         # only much darker than the surroundings
    return im * (1 - t) + lum * np.clip(hue, hr / limit, hr * limit) * t


SKIN_RG_MIN, SKIN_BG_MAX = 1.35, 0.82


def cast_gain(tone):
    """per-channel gain that takes a colour cast out of the skin. No human skin of any shade reflects less red than 1.35 x
    green or more blue than 0.82 x green (linear sRGB, daylight; measured skins: 1.5-2.2 and 0.55-0.78), so a tone outside
    that comes from the light or the camera. The smallest correction that reaches the limits, at the same luminance."""
    r, g, b = np.maximum(np.asarray(tone, np.float64), 1e-4)
    k = np.array([max(1.0, SKIN_RG_MIN * g / r), 1.0, min(1.0, SKIN_BG_MAX * g / b)])
    y = np.array([0.2126, 0.7152, 0.0722])
    return (k * (y @ (r, g, b)) / (y @ (k * (r, g, b)))).astype(np.float32)


def memory_mb():
    """(now, peak) resident memory of this process, or (0, 0) where /proc does not exist"""
    try:
        t = open("/proc/self/status").read()
        return tuple(int(t.split(k + ":")[1].split()[0]) // 1024 for k in ("VmRSS", "VmHWM"))
    except OSError:
        return 0, 0


def release_memory():
    """hand freed arrays back to the system: glibc keeps them otherwise, and the bake needs ~1 GB on top"""
    import ctypes
    import gc
    gc.collect()
    try:
        ctypes.CDLL(None).malloc_trim(0)
    except (OSError, AttributeError, TypeError):                                          # not glibc
        pass


def bake(atlas, views, ear=None, ears_fitted=False, log=print):
    """views, front first: {"name", "bgr", "V" (skin mesh posed as in the photo), "project"(X)->(px, depth),
    "eye" camera position in the mesh frame, "lms478" or None, "lmk_mesh" 68 x 3 mesh landmarks, "obs68" or None, "parse" or None}.
    The atlas is left-right symmetric (FLAME's is). ear: per-texel share of ear (atlas.interp of a vertex flag) or None: the
    model's ears are not the person's, so photographed ear folds would not fall on its folds; ears take the tone only,
    unless ears_fitted (photo_ears.py) says their outline was fitted to the photos."""
    n = atlas.size
    layers = []
    release_memory()
    start = memory_mb()[0]
    beard = any(v.get("around") for v in views) and not any(loose_hair(v) for v in views)
    for v in views:
        H, W = v["bgr"].shape[:2]
        P, N = atlas.interp(v["V"]), atlas.interp(vertex_normals(np.asarray(v["V"], np.float64), atlas.F))
        N /= np.linalg.norm(N, axis=1, keepdims=True) + 1e-9
        d = v["eye"] - P
        cosv = (d * N).sum(1) / (np.linalg.norm(d, axis=1) + 1e-9)
        px, z = v["project"](P)
        pl, _ = v["project"](v["lmk_mesh"])
        unit = float(np.linalg.norm(pl[8] - pl[27]))                                      # face height in photo px
        # visibility: z-buffer at a reduced size
        k = min(1.0, 700.0 / max(H, W))
        pv, zv = v["project"](np.asarray(v["V"], np.float64))
        tri, bar = raster(pv * k, zv, atlas.F, int(W * k), int(H * k))
        zb = np.where(tri >= 0, (zv[atlas.F[np.maximum(tri, 0)]] * bar).sum(2), np.inf).astype(np.float32)
        zb = cv2.erode(zb, np.ones((3, 3), np.uint8))                                      # nearest surface around the pixel
        q = np.round(px * k - 0.5).astype(int)
        inside = (q[:, 0] >= 0) & (q[:, 0] < tri.shape[1]) & (q[:, 1] >= 0) & (q[:, 1] < tri.shape[0])
        vis = np.zeros(len(q), np.float32)
        gap = z[inside] - zb[q[inside, 1], q[inside, 0]]
        vis[inside] = np.clip((0.007 - gap) / 0.004, 0, 1)
        vis = atlas.image(vis)
        vis = blur(cv2.erode(vis, np.ones((3, 3), np.uint8)), 1.5 * n / 1024)[atlas.mask]
        if v.get("obs68") is not None:
            px = px + landmark_warp(pl[WARP_LMK], v["obs68"][WARP_LMK], unit)(px)
        if v.get("anchors") is not None:
            px = px + landmark_warp(v["project"](v["anchors"][0])[0], v["anchors"][1], unit)(px)
        img = to_linear(v["bgr"][..., ::-1].astype(np.float32) / 255.0).astype(np.float32)
        # minification: the atlas samples an image no finer than itself
        mx, my = (px[:, 0] - 0.5).astype(np.float32), (px[:, 1] - 0.5).astype(np.float32)
        col = cv2.remap(img, mx.reshape(1, -1) if len(mx) < 32000 else atlas.image(mx, -10), my.reshape(1, -1) if len(my) < 32000 else atlas.image(my, -10), cv2.INTER_LINEAR)[atlas.mask]
        km = cv2.remap(keep_mask(v, unit), atlas.image(mx, -10), atlas.image(my, -10), cv2.INTER_LINEAR)[atlas.mask]
        angle = np.clip((cosv - 0.12) / 0.55, 0, 1)
        w = (km * vis * angle ** 1.5).astype(np.float32)
        if v.get("around"):                              # placed by a few points only: behind the face photos, never over eyes and mouth
            L = np.asarray(v["lmk_mesh"])
            near = nearest(P, L[27:68])
            w *= (0.75 * np.clip((near - 0.012) / 0.012, 0, 1)).astype(np.float32)
        if "ear_px" in v and ear is not None:            # the photographed ear is larger or elsewhere: no ear on the cheek
            ep = cv2.remap(v["ear_px"], atlas.image(mx, -10), atlas.image(my, -10), cv2.INTER_LINEAR)[atlas.mask]
            w = w * (1 - np.clip(1.5 * ep, 0, 1) * (1 - np.clip(ear, 0, 1)))
        lum = col @ np.float32([0.2126, 0.7152, 0.0722])
        # loose hair and its shadow on the neck and behind the jaw are labelled skin: they are no skin tone
        soft = blur(atlas.image(lum * w), 5 * n / 1024) / np.maximum(blur(atlas.image(w), 5 * n / 1024), 1e-4)
        cheek = np.median(lum[(w > 0.4) & (P[:, 2] > 0.02)]) if ((w > 0.4) & (P[:, 2] > 0.02)).sum() > 500 else np.median(lum[w > 0.2]) if (w > 0.2).any() else 1.0
        behind = np.clip((0.02 - P[:, 2]) / 0.02, 0, 1)                                    # 0 on the face, 1 from the ear backwards
        if beard:                                        # no hair hangs there: what is dark on the jaw and the neck grows on it
            behind = behind * (P[:, 1] > v["lmk_mesh"][30, 1] + 0.01)
        if "near_hair" in v:
            nh = cv2.remap(v["near_hair"], atlas.image(mx, -10), atlas.image(my, -10), cv2.INTER_LINEAR)[atlas.mask]
            brow = nearest(P, np.asarray(v["lmk_mesh"])[17:27]) < 0.012
            if beard:
                nh = nh * (P[:, 1] > v["lmk_mesh"][30, 1] + 0.01)
            behind = np.maximum(behind, nh * ~brow)
        dark = np.clip((np.log(cheek / np.maximum(soft[atlas.mask], 1e-4)) - 0.20) / 0.28, 0, 1)
        w = w * (1 - behind * dark)
        lit = w * (P[:, 1] > v["lmk_mesh"][8, 1] - 0.02)
        if layers and (lit > 0.35).sum() < 2000:         # e.g. the back of a head with long hair: nothing to learn from it
            log(f"skin: {v['name']} shows almost no skin, not used")
            continue
        sh, coef = fit_shading(lum, N, lit)
        g = np.exp(-SHADING_STRENGTH * (sh - np.average(sh, weights=w + 1e-9)))
        col = col * np.clip(g, *SHADING_RANGE)[:, None]
        layers.append({"name": v["name"], "col": col.astype(np.float16), "w": w})
        log(f"skin: {v['name']} sees {100 * float((w > 0.2).mean()):.0f} % of the atlas, shading range {np.percentile(g[w > .2], 2) if (w > .2).any() else 1:.2f}-{np.percentile(g[w > .2], 98) if (w > .2).any() else 1:.2f}")
        del P, N, d, px, z, pv, zv, tri, bar, zb, q, inside, gap, vis, img, mx, my, col, km, angle, w, lum, soft, behind, dark, sh, g, cosv
        release_memory()
    # colour match to the front photo on the texels both see
    ref = layers[0]
    acc_c, acc_w = ref["col"] * ref["w"][:, None], ref["w"].copy()
    for la in layers[1:]:
        o = (acc_w > 0.25) & (la["w"] > 0.25)
        gain = np.ones(3)
        if o.sum() > 2000:
            gain = np.median(acc_c[o] / acc_w[o][:, None], 0) / np.maximum(np.median(la["col"][o], 0), 1e-4)
        la["gain"] = np.clip(gain, 0.4, 2.5)
        la["col"] = (la["col"] * la["gain"].astype(np.float32)).astype(np.float16)
        acc_c += la["col"] * la["w"][:, None]
        acc_w += la["w"]
    W = np.stack([la["w"] for la in layers])
    W[0] *= 1.6                                                                       # the front photo is the likeness reference
    s = n / 1024.0
    sig = (2.0 * s, 8.0 * s, 28.0 * s)
    power = (8.0, 4.0, 2.0, 1.0)
    total = np.zeros((n, n, 3), np.float32)
    # one photo and one band at a time: at 2048 px a layer is 50 MB, all of them together did not fit a small machine
    rad = [x * s for x in (1.0, 3.0, 10.0, 24.0)]
    Ws = [sum(x ** power[b] for x in W) + 1e-12 for b in range(4)]

    def soft(b, i):
        return blur(atlas.image(W[i] ** power[b] / Ws[b]), rad[b]) * np.clip(atlas.image(layers[i]["w"]) / 0.06, 0, 1)      # a hard end here drew an oval round the eyes
    den = [np.maximum(sum(soft(b, i) for i in range(len(layers))), 1e-4) for b in range(4)]
    fine = None
    for i, la in enumerate(layers):
        for b, band in bands_of(atlas.image(la["col"]), atlas.image(la["w"]), sig):
            total += (soft(b, i) / den[b])[..., None] * band
            if i == 0 and b < 2:
                fine = band[..., 1].copy() if fine is None else fine + band[..., 1]          # green fine detail, for the grain statistics
    seen = atlas.image(np.clip(W.max(0) / 0.30, 0, 1))
    seen = seen * seen * (3 - 2 * seen)
    low = blur(total * seen[..., None], 14 * s) / np.maximum(blur(seen, 14 * s), 1e-3)[..., None]
    total = tame_chroma(np.maximum(total, 0), low)
    ear_ = np.zeros((n, n), np.float32)
    if ear is not None:                          # with the skin just around it, where a photographed ear lands when it is larger
        k = 2 * int(22 * s) + 1
        ear_ = np.clip(blur(cv2.dilate(np.clip(atlas.image(ear), 0, 1), cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (k, k))), 5 * s), 0, 1)
    # the tone unseen skin continues from: texels seen well, without hair shadow, make-up or stubble
    lum = low @ np.float32([0.2126, 0.7152, 0.0722])
    sure = (seen > 0.6) & atlas.mask & (ear_ < 0.05)
    if sure.sum() < 500:
        sure = (seen > 0.05) & atlas.mask
    mid = np.median(lum[sure])
    good = sure & (np.abs(np.log(np.maximum(lum, 1e-3) / mid)) < 0.22)
    tone = np.median(total[good], 0)
    base = push_pull(low, good.astype(np.float32))
    far = cv2.distanceTransform((~good).astype(np.uint8), cv2.DIST_L2, 5) / s                # px at 1024
    far = np.clip((far - 15) / 110, 0, 1)[..., None]
    base = base * (1 - 0.8 * far) + tone * 0.8 * far
    # next to photographed skin the fill starts at that skin's own shade and reaches the person's tone over ~2 cm
    edge = np.log(np.maximum(low, 1e-3) / np.maximum(base, 1e-3))
    ok = ((seen > 0.5) & atlas.mask & (ear_ < 0.05)).astype(np.float32)
    dist = cv2.distanceTransform(1 - ok.astype(np.uint8), cv2.DIST_L2, 5) / (55 * s)
    base = base * np.exp(np.clip(push_pull(edge, ok), -1.0, 0.7) * np.exp(-dist * dist)[..., None])
    # the lid margins and the inside of the lips continue their own dark surroundings, not the cheek
    P, L = atlas.interp(views[0]["V"]), np.asarray(views[0]["lmk_mesh"])
    d = np.full(len(P), 1.0, np.float32)
    for k in range(36, 68):
        d = np.minimum(d, np.linalg.norm(P - L[k], axis=1) / (0.011 if k < 48 else 0.009))
    rim = atlas.image(np.clip(1.6 - 1.6 * d, 0, 1))[..., None]
    base = base * (1 - rim) + push_pull(low, (seen > 0.5).astype(np.float32) * atlas.mask) * rim
    # the model has nostrils of its own: the photographed ones beside them would be a second pair
    d = np.min([np.linalg.norm(P - L[k], axis=1) for k in range(31, 36)], 0)
    near = np.clip(1.6 - d / 0.008, 0, 1) * np.clip((P[:, 1] - L[33, 1] + 0.004) / 0.002, 0, 1)
    c = np.float32([0.2126, 0.7152, 0.0722])
    t = blur(atlas.image((near * np.clip((0.68 - (total @ c)[atlas.mask] / np.maximum((base @ c)[atlas.mask], 1e-3)) / 0.18, 0, 1)).astype(np.float32)), 1.2 * s)[..., None]
    total = total * (1 - t) + 0.72 * base * t
    if ear_.any():                               # one tone per ear pair: half-way from the skin to the photographed ears' own
        es = (atlas.image(ear) > 0.5) & (seen > 0.5)
        ratio = np.clip(np.median(low[es] / np.maximum(base[es], 1e-3), 0), 0.8, 1.3) if es.sum() > 200 else np.ones(3)
        ear_tone = base * np.float32(0.5 + 0.5 * ratio)
    # unseen: the mirrored texel's detail if that one was seen, on this smooth continuation
    wm = np.clip(seen[:, ::-1] - seen, 0, 1) * 0.9
    fill = base + (total - low)[:, ::-1] * wm[..., None]
    # fine grain for texels nobody saw: skin statistics of the seen cheeks (relative, band 2-8 px)
    grain = seen > 0.95
    sd = float(np.std(fine[grain] / np.maximum(base[grain][:, 1], 0.02))) if grain.sum() > 1000 else 0.02
    rng = np.random.default_rng(7)
    nz = sum(a * blur(rng.standard_normal((n, n)).astype(np.float32), q * s) * q * s * 3.5 for a, q in ((0.5, 1.0), (0.6, 2.5), (0.35, 6.0)))
    amp = min(sd, 0.05) * 0.55
    fill = fill * (1 + amp * nz * (1 - np.clip(seen + wm, 0, 1)))[..., None]
    out = total * seen[..., None] + fill * (1 - seen[..., None])
    if ear_.any():
        if ears_fitted:
            # the ear has the photographed outline but the model's folds: its broad colour (red rim, pale lobe) falls into
            # place, the photographed shadows of its own folds would not
            es = (atlas.image(ear) > 0.5).astype(np.float32) * np.clip(seen + wm, 0, 1)
            broad = blur(out * es[..., None], 12 * s) / np.maximum(blur(es, 12 * s), 1e-3)[..., None]
            ear_tone = ear_tone * np.clip(broad / np.maximum(ear_tone, 1e-3), 0.75, 1.35) ** (0.7 * np.clip(blur(es, 6 * s), 0, 1))[..., None]
        out = out * (1 - ear_[..., None]) + ear_tone * ear_[..., None]
    out = np.where(atlas.mask[..., None], out, base)
    cast = cast_gain(tone)
    out = out * cast
    log(f"skin: {n} px, memory {start} MB before, peak {memory_mb()[1]} MB")
    prov = np.stack([seen, wm, np.clip(1 - seen - wm, 0, 1)], -1) * atlas.mask[..., None]
    return np.clip(to_srgb(out), 0, 1), prov, {"tone_linear": [round(float(x), 4) for x in tone], "cast_gain": [round(float(x), 3) for x in cast], "photos": [{"name": la["name"], "gain": [round(float(x), 3) for x in la.get("gain", np.ones(3))],
                                                "seen_share": round(float((la["w"] > 0.2).mean()), 3)} for la in layers],
                                               "observed_share": round(float(seen[atlas.mask].mean()), 3), "mirrored_share": round(float(wm[atlas.mask].mean()), 3)}
