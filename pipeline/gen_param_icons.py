#!/usr/bin/env python3
"""Phase 20 parameter badges (Character Creator style): a small RENDER of a real 3D clay head - the neutral FLAME head
(assets/heads/neutral_studio_head.obj, the generic mean face, never a subject) - with the anatomical region the parameter
changes tinted on the actual mesh (assets/heads/neutral_studio_regions.json), cropped close on that feature, and a white
direction arrow. Offline numpy z-buffer renderer: studio key / fill / rim light on clay plus screen-space cavity
occlusion. No third-party art, no subject data.
-> assets/ui/param_icons/<field>.png (128 px RGBA) + contact_sheet.png
"""
import json, math, os
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "assets/ui/param_icons")
HEAD = os.path.join(ROOT, "assets/heads/neutral_studio_head.obj")
REG = os.path.join(ROOT, "assets/heads/neutral_studio_regions.json")
R = 1024          # render resolution of each view
N = 128           # badge size
ACC = np.array([0.30, 0.62, 0.86])


def load_obj(path):
    V, F = [], []
    for line in open(path):
        if line.startswith("v "):
            V.append([float(x) for x in line.split()[1:4]])
        elif line.startswith("f "):
            idx = [int(t.split("/")[0]) - 1 for t in line.split()[1:]]
            for k in range(1, len(idx) - 1):
                F.append([idx[0], idx[k], idx[k + 1]])
    return np.array(V, np.float64), np.array(F, np.int64)


def look_at(eye, target, up=(0, 1, 0)):
    f = target - eye; f /= np.linalg.norm(f)
    r = np.cross(f, up); r /= np.linalg.norm(r)
    u = np.cross(r, f)
    return np.stack([r, u, -f]), eye     # rows: camera x, y, z (camera looks down -z)


def render(V, F, tri_ok, eye, target, fov_deg, vn):
    Rm, e = look_at(np.array(eye, float), np.array(target, float))
    pc = (V - e) @ Rm.T                       # camera space
    f = 0.5 * R / math.tan(math.radians(fov_deg) / 2)
    z = -pc[:, 2]
    sx = R / 2 + f * pc[:, 0] / z
    sy = R / 2 - f * pc[:, 1] / z
    depth = np.full((R, R), np.inf)
    tid = np.full((R, R), -1, np.int64)
    bary = np.zeros((R, R, 3))
    nc = vn @ Rm.T
    for t in np.nonzero(tri_ok)[0]:
        a, b, c = F[t]
        x0, y0, x1, y1, x2, y2 = sx[a], sy[a], sx[b], sy[b], sx[c], sy[c]
        area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        if area >= 0:                          # back-facing (screen y down)
            continue
        xmin, xmax = int(max(0, math.floor(min(x0, x1, x2)))), int(min(R - 1, math.ceil(max(x0, x1, x2))))
        ymin, ymax = int(max(0, math.floor(min(y0, y1, y2)))), int(min(R - 1, math.ceil(max(y0, y1, y2))))
        if xmin > xmax or ymin > ymax:
            continue
        xs, ys = np.meshgrid(np.arange(xmin, xmax + 1) + 0.5, np.arange(ymin, ymax + 1) + 0.5)
        w0 = ((x1 - xs) * (y2 - ys) - (x2 - xs) * (y1 - ys)) / area
        w1 = ((x2 - xs) * (y0 - ys) - (x0 - xs) * (y2 - ys)) / area
        w2 = 1 - w0 - w1
        m = (w0 >= -1e-6) & (w1 >= -1e-6) & (w2 >= -1e-6)
        if not m.any():
            continue
        zz = w0 * z[a] + w1 * z[b] + w2 * z[c]
        sub = depth[ymin:ymax + 1, xmin:xmax + 1]
        m &= zz < sub
        if not m.any():
            continue
        sub[m] = zz[m]
        tid[ymin:ymax + 1, xmin:xmax + 1][m] = t
        bsub = bary[ymin:ymax + 1, xmin:xmax + 1]
        bsub[m] = np.stack([w0[m], w1[m], w2[m]], -1)
    hit = tid >= 0
    n = np.zeros((R, R, 3))
    tt = tid[hit]
    n[hit] = (bary[hit][:, 0:1] * nc[F[tt, 0]] + bary[hit][:, 1:2] * nc[F[tt, 1]] + bary[hit][:, 2:3] * nc[F[tt, 2]])
    n[hit] /= np.linalg.norm(n[hit], axis=1, keepdims=True) + 1e-12
    return dict(depth=depth, tid=tid, hit=hit, n=n, sx=sx, sy=sy, bary=bary)


def blur(a, s):
    from scipy.ndimage import gaussian_filter
    return gaussian_filter(a.astype(np.float64), s)


def shade(rd):
    hit, n, d = rd["hit"], rd["n"], rd["depth"]
    L1 = np.array([-0.45, 0.55, 0.70]); L1 /= np.linalg.norm(L1)
    L2 = np.array([0.70, 0.05, 0.45]); L2 /= np.linalg.norm(L2)
    nd1 = np.clip(n @ L1, 0, 1)
    nd2 = np.clip(n @ L2, 0, 1)
    fres = (1 - np.clip(n[..., 2], 0, 1)) ** 3
    spec = np.clip(n @ ((L1 + np.array([0, 0, 1])) / np.linalg.norm(L1 + np.array([0, 0, 1]))), 0, 1) ** 40
    # screen-space cavity occlusion from the depth buffer
    dd = np.where(hit, d, np.nan)
    fill = np.where(hit, d, np.nanmax(dd))
    near = blur(fill, R / 90)
    ao = np.clip(1.0 - np.clip(fill - near, 0, None) / 0.0035, 0.45, 1.0)
    ao2 = np.clip(1.0 - np.clip(fill - blur(fill, R / 30), 0, None) / 0.012, 0.6, 1.0)
    lum = (0.20 * ao * ao2 + 0.78 * nd1 * (0.55 + 0.45 * ao) + 0.25 * nd2 * ao + 0.35 * fres * ao2) + 0.08 * spec
    lum = np.clip(lum, 0, 1.25)
    return lum, hit


ALIAS = {   # part -> regions of the head (names from neutral_studio_regions.json)
    "Head": ["Skull", "Temple", "Forehead", "Jawline", "Cheek"], "Cranium": ["Skull", "Forehead"], "Temple": ["Temple"],
    "Brow": ["Brow ridge", "Forehead", "Eye socket", "Upper eyelid", "Temple"], "Eye": ["Upper eyelid", "Lower eyelid", "Eyeball"], "Lid": ["Upper eyelid"],
    "EyeOuter": ["Upper eyelid", "Lower eyelid", "Eye socket"], "Nose": ["Nose bridge", "Nose tip", "Nose wing", "Nostril sill"],
    "NoseBridge": ["Nose bridge"], "NoseTip": ["Nose tip"], "NoseWing": ["Nose wing"], "Nostril": ["Nostril sill", "Nose wing"],
    "Cheek": ["Cheek"], "Mouth": ["Upper lip", "Lower lip", "Mouth corner"], "UpperLip": ["Upper lip"], "LowerLip": ["Lower lip"],
    "MouthCorner": ["Mouth corner"], "Philtrum": ["Upper lip", "Nasolabial"], "Teeth": ["Upper lip", "Lower lip"],
    "Jaw": ["Jawline"], "Chin": ["Chin"], "Ear": ["Ear"], "EarLobe": ["Ear"],
}
# sub-part restrictions: (landmark ids whose centre the region is limited to, radius in metres)
NEAR = {"Brow": (list(range(17, 27)), 0.0085), "EyeOuter": ([36, 45], 0.010), "Philtrum": ([33, 51], 0.009), "MouthCorner": ([48, 54], 0.010), "Nostril": ([31, 35, 33], 0.012)}

FIELDS = {
    "headWidthMm": ("front", "Head", "out"), "craniumHeightMm": ("profile", "Cranium", "up"), "templeWidthMm": ("front", "Temple", "out"),
    "cheekboneProminenceMm": ("front", "Cheek", "out"), "cheekFullnessMm": ("three", "Cheek", "scale"), "jawWidthMm": ("front", "Jaw", "out"),
    "jawlineDefinition": ("profile", "Jaw", "down"), "chinProjectionMm": ("profile", "Chin", "fwd"), "chinHeightMm": ("front", "Chin", "down"),
    "chinWidthMm": ("front", "Chin", "out"), "earProtrusionDeg": ("front", "Ear", "out"), "earSizePct": ("profile", "Ear", "scale"),
    "earVerticalMm": ("profile", "Ear", "up"), "earTiltDeg": ("profile", "Ear", "rot"), "earLobeSizePct": ("profile", "EarLobe", "scale"),
    "earHelixFlareMm": ("front", "Ear", "out"), "earCartilageRelief": ("profile", "Ear", None),
    "eyeSizePct": ("front", "Eye", "scale"), "eyeDepthMm": ("profile", "Eye", "in"), "canthalTiltDeg": ("front", "EyeOuter", "up"),
    "interpupillaryMm": ("front", "Eye", "out"), "upperLidFoldMm": ("front", "Lid", "down"), "tearTroughSmooth": ("front", "Eye", None),
    "mouthWidthMm": ("front", "MouthCorner", "out"), "upperLipVolume": ("profile", "UpperLip", "fwd"), "lowerLipVolume": ("profile", "LowerLip", "fwd"),
    "cupidsBow": ("front", "UpperLip", "up"), "lipCornerLiftMm": ("front", "MouthCorner", "up"), "philtrumDepthMm": ("profile", "Philtrum", "in"),
    "teeth.sizePct": ("front", "Teeth", "scale"), "teeth.lengthPct": ("front", "Teeth", "down"), "teeth.archWidthMm": ("front", "Teeth", "out"),
    "teeth.upperProtrusionMm": ("profile", "UpperLip", "fwd"), "teeth.lowerProtrusionMm": ("profile", "LowerLip", "fwd"),
    "nose.bridgeHeightMm": ("profile", "NoseBridge", "fwd"), "nose.bridgeWidthMm": ("front", "NoseBridge", "out"),
    "nose.dorsumCurvatureMm": ("profile", "NoseBridge", "up"), "nose.tipProjectionMm": ("profile", "NoseTip", "fwd"),
    "nose.tipRotationDeg": ("profile", "NoseTip", "rot"), "nose.tipWidthMm": ("front", "NoseTip", "out"),
    "nose.alarWidthMm": ("front", "NoseWing", "out"), "nose.alarFlareMm": ("three", "NoseWing", "scale"),
    "nose.nostrilWidthMm": ("front", "Nostril", "out"), "nose.nostrilOrientationDeg": ("profile", "Nostril", "rot"),
    "nose.columellaProjectionMm": ("profile", "Nostril", "down"),
    "brow.verticalOffsetMm": ("front", "Brow", "up"), "brow.archHeight": ("front", "Brow", "up"), "brow.archPeakPos": ("front", "Brow", "out"),
    "brow.innerSlant": ("front", "Brow", "rot"), "brow.tailLength": ("front", "Brow", "out"), "brow.thickness": ("front", "Brow", "scale"),
    "brow.hairLengthMm": ("front", "Brow", None), "brow.widthScale": ("front", "Brow", "scale"), "brow.messiness": ("front", "Brow", None),
    "brow.density": ("front", "Brow", None), "brow.headWidth": ("front", "Brow", "scale"), "brow.tailWidth": ("front", "Brow", "scale"),
    "brow.clumping": ("front", "Brow", None), "brow.taper": ("front", "Brow", "in"),
    "genderBlend": ("three", "Head", None), "ageFactor": ("three", "Head", None), "weightFactor": ("front", "Cheek", "scale"),
}
FULL = {"Head", "Cranium", "Temple", "Jaw"}   # whole-head framing; other parts are close-ups


def arrow(d, a, b, w):
    ax, ay = a; bx, by = b
    L = math.hypot(bx - ax, by - ay) or 1e-6
    ux, uy = (bx - ax) / L, (by - ay) / L
    hl, hw = w * 2.6, w * 2.1
    sx, sy = bx - ux * hl, by - uy * hl
    shaft = [(ax - uy * w / 2, ay + ux * w / 2), (sx - uy * w / 2, sy + ux * w / 2), (sx + uy * w / 2, sy - ux * w / 2), (ax + uy * w / 2, ay - ux * w / 2)]
    head = [(bx, by), (sx - uy * hw, sy + ux * hw), (sx + uy * hw, sy - ux * hw)]
    return shaft, head


def badge(lum, hit, mask, crop, kind, centres, view):
    x0, y0, s = crop
    S = 512
    sub = lambda a: np.asarray(Image.fromarray(a.astype(np.float32), "F").crop((x0, y0, x0 + s, y0 + s)).resize((S, S), Image.BICUBIC))
    L, H, M = sub(lum), sub(hit.astype(np.float32)), sub(mask.astype(np.float32))
    M = np.asarray(Image.fromarray((np.clip(M, 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(3))) / 255.0
    clay = np.array([0.80, 0.81, 0.83])
    rgb = L[..., None] * clay
    tint = L[..., None] * ACC * 1.15
    rgb = rgb * (1 - 0.62 * M[..., None]) + tint * 0.62 * M[..., None]
    # background: dark radial gradient inside the badge
    yy, xx = np.mgrid[0:S, 0:S] / S
    rr = np.hypot(xx - 0.5, yy - 0.5)
    bg = (0.24 - 0.12 * np.clip(rr / 0.5, 0, 1))[..., None] * np.array([1.0, 1.04, 1.12])
    Hc = np.clip(H, 0, 1)[..., None]
    img = bg * (1 - Hc) + rgb * Hc
    im = Image.fromarray((np.clip(img, 0, 1) ** (1 / 1.0) * 255).astype(np.uint8), "RGB").convert("RGBA")
    # arrows (white, soft shadow)
    if kind:
        ov = Image.new("L", (S, S), 0)
        dr = ImageDraw.Draw(ov)
        w = S * 0.035
        to = lambda p: ((p[0] - x0) / s * S, (p[1] - y0) / s * S)
        cs = [to(c) for c in centres]
        cx, cy = np.mean([c[0] for c in cs]), np.mean([c[1] for c in cs])
        Lr = S * 0.20
        segs = []
        if kind == "up": segs = [((cx + S * 0.16, cy + Lr * 0.5), (cx + S * 0.16, cy - Lr * 0.6))]
        elif kind == "down": segs = [((cx + S * 0.16, cy - Lr * 0.5), (cx + S * 0.16, cy + Lr * 0.6))]
        elif kind == "fwd": segs = [((cx + S * 0.04, cy), (cx + S * 0.04 + Lr, cy))]
        elif kind == "in": segs = [((cx + S * 0.06 + Lr, cy), (cx + S * 0.06, cy))]
        elif kind == "scale": segs = [((cx + w, cy - w), (cx + Lr * 0.8, cy - Lr * 0.8)), ((cx - w, cy + w), (cx - Lr * 0.8, cy + Lr * 0.8))]
        elif kind == "out":
            if len(cs) >= 2 and abs(cs[0][0] - cs[-1][0]) > S * 0.1:
                lc, rc = min(cs), max(cs)
                segs = [((lc[0] - S * 0.02, lc[1]), (lc[0] - Lr, lc[1])), ((rc[0] + S * 0.02, rc[1]), (rc[0] + Lr, rc[1]))]
            else:
                segs = [((cx + S * 0.03, cy), (cx + Lr, cy)), ((cx - S * 0.03, cy), (cx - Lr, cy))]
        elif kind == "rot":
            r = S * 0.17
            pts = [(cx + r * math.cos(t), cy + r * math.sin(t)) for t in np.linspace(-2.7, -0.6, 24)]
            dr.line(pts[:-4], fill=255, width=int(w), joint="curve")
            segs = [(pts[-6], pts[-1])]
        for a, b in segs:
            sh, hd = arrow(dr, a, b, w)
            dr.polygon(sh, fill=255); dr.polygon(hd, fill=255)
        shadow = ov.filter(ImageFilter.GaussianBlur(S * 0.012))
        im = Image.composite(Image.new("RGBA", (S, S), (8, 10, 14, 255)), im, shadow.point(lambda v: int(v * 0.8)))
        im = Image.composite(Image.new("RGBA", (S, S), (255, 255, 255, 255)), im, ov)
    # round badge + ring
    circ = Image.new("L", (S, S), 0)
    ImageDraw.Draw(circ).ellipse([S * 0.015, S * 0.015, S * 0.985, S * 0.985], fill=255)
    out = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    out.paste(im, (0, 0), circ)
    ImageDraw.Draw(out).ellipse([S * 0.015, S * 0.015, S * 0.985, S * 0.985], outline=(104, 110, 120, 255), width=int(S * 0.012))
    return out.resize((N, N), Image.LANCZOS)


def main():
    os.makedirs(OUT, exist_ok=True)
    V, F = load_obj(HEAD)
    reg = json.load(open(REG))
    names = reg["names"]
    vr = np.array(reg["vertex_region"])
    assert len(vr) == len(V), (len(vr), len(V))
    hide = {names.index(n) for n in ("Eyelashes", "Hair cap", "Hair tie", "Mouth interior") if n in names}
    tri_reg = vr[F[:, 0]]
    tri_ok = ~np.isin(tri_reg, list(hide)) & ~np.isin(vr[F[:, 1]], list(hide))
    # vertex normals
    fn = np.cross(V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]])
    vn = np.zeros_like(V)
    for k in range(3):
        np.add.at(vn, F[:, k], fn)
    vn /= np.linalg.norm(vn, axis=1, keepdims=True) + 1e-12
    # landmarks (68, triangle + barycentric on the head mesh)
    lm = reg["landmarks68"]
    LT, LB = np.array(lm["tri"]), np.array(lm["bary"])
    LM = (V[LT] * LB[..., None]).sum(1) if LT.ndim == 2 else (V[F[LT]] * LB[..., None]).sum(1)   # tri = vertex triplets
    head = V[np.isin(vr, [names.index("Skull"), names.index("Forehead"), names.index("Cheek"), names.index("Chin")])]
    c = (head.min(0) + head.max(0)) / 2
    c[1] -= 0.01
    dist = 0.95
    views = {
        "front": render(V, F, tri_ok, c + np.array([0, 0.02, dist]), c, 15.5, vn),
        "profile": render(V, F, tri_ok, c + np.array([-dist, 0.02, 0.0]), c, 15.5, vn),
        "three": render(V, F, tri_ok, c + np.array([-dist * 0.62, 0.03, dist * 0.78]), c, 15.5, vn),
    }
    shaded = {k: shade(v) for k, v in views.items()}
    icons = []
    names_sorted = sorted(FIELDS)
    for field in names_sorted:
        view, part, kind = FIELDS[field]
        rd = views[view]
        lum, hit = shaded[view]
        ids = [names.index(n) for n in ALIAS[part]]
        tid = rd["tid"]
        vmask = np.isin(vr, ids)
        if part in NEAR and LM is not None:
            lid, rad = NEAR[part]
            near = np.zeros(len(V), bool)
            for i in lid:
                near |= np.linalg.norm(V - LM[i], axis=1) < rad
            vmask &= near
        if part == "EarLobe":
            ear = V[np.isin(vr, ids)]
            vmask &= V[:, 1] < ear[:, 1].min() + 0.3 * (ear[:, 1].max() - ear[:, 1].min())
        # smooth per-pixel coverage: barycentric blend of the vertex mask, softened and thresholded
        tc = F[np.clip(tid, 0, None)]
        cov = (rd["bary"] * vmask[tc].astype(np.float64)).sum(-1) * rd["hit"]
        from scipy.ndimage import gaussian_filter
        mask = (gaussian_filter(cov, R / 400) > 0.5) & rd["hit"]
        ys, xs = np.nonzero(mask)
        if part in FULL or len(xs) == 0:
            hy, hx = np.nonzero(rd["hit"])
            cx, cy = (hx.min() + hx.max()) / 2, (hy.min() + hy.max()) / 2 + (0.02 * R)
            s = max(hx.max() - hx.min(), hy.max() - hy.min()) * 1.12
        else:
            cx, cy = (xs.min() + xs.max()) / 2, (ys.min() + ys.max()) / 2
            s = max(xs.max() - xs.min(), ys.max() - ys.min()) * 2.3
            s = max(s, R * 0.24)
        x0, y0 = int(cx - s / 2), int(cy - s / 2)
        # region centres for arrows: left / right halves for symmetric parts
        if len(xs):
            mid = (xs.min() + xs.max()) / 2
            L_, R_ = xs < mid - 2, xs > mid + 2
            centres = [(xs[L_].mean(), ys[L_].mean()), (xs[R_].mean(), ys[R_].mean())] if L_.sum() > 30 and R_.sum() > 30 and \
                abs(xs[L_].mean() - xs[R_].mean()) > 0.25 * (xs.max() - xs.min()) and view == "front" else [(xs.mean(), ys.mean())]
        else:
            centres = [(cx, cy)]
        if part in FULL:
            centres = [(xs.min(), ys.mean()), (xs.max(), ys.mean())] if len(xs) and kind == "out" else [(cx, cy - s * 0.25)]
        im = badge(lum, hit, mask if part != "Head" else np.zeros_like(mask), (x0, y0, int(s)), kind, centres, view)
        im.save(os.path.join(OUT, field + ".png"))
        icons.append(im)
    cols = 10
    sheet = Image.new("RGBA", (cols * (N + 8), ((len(icons) + cols - 1) // cols) * (N + 8)), (24, 27, 32, 255))
    for i, im in enumerate(icons):
        sheet.alpha_composite(im, ((i % cols) * (N + 8) + 4, (i // cols) * (N + 8) + 4))
    sheet.save(os.path.join(OUT, "contact_sheet.png"))
    print(len(icons), "icons ->", OUT)


if __name__ == "__main__":
    main()
