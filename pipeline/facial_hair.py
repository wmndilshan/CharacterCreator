#!/usr/bin/env python3
"""Facial-hair segmentation of a portrait: where is beard / moustache / stubble, how dense does it look, what colour.

    facial_hair.py <photo.png> [--out dir]        (debug: writes <dir>/facial_hair_*.png and facial_hair.json)

Used by the photo pipeline (beard coverage map in UV, skin albedo without the baked beard) and by the independent
appearance evaluator (the same measurement on a native render). Nothing here is subject-specific.

Per pixel inside the anatomical beard area (MediaPipe landmarks: upper lip, chin, jaw, cheeks below the cheekbone,
sideburn strips, a band under the jaw), excluding the lips, nostrils and mouth interior, a facial-hair score in
[0, 1] combines three cues relative to the subject's own clean skin (median of the upper cheeks):

  darkness   L* below the clean-skin L*  (hair is darker than the skin it grows from)
  chroma     C*/L* below the skin's      (melanin hair is less saturated per unit lightness than lit skin; a shadow
                                          on skin keeps the skin's chroma/lightness ratio)
  texture    local high-frequency energy  (strands and stubble dots; a smooth jaw shadow has little)

A pixel needs darkness and at least one of the other two, so a smooth shadow under the jaw or a dark lip contour
is not hair. The per-pixel score is then averaged over a disk of ~2 mm, giving the apparent coverage (fraction of
skin hidden by hair) that a renderer has to reproduce.
"""
import argparse, json, sys
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

LIPS_OUTER = [61, 185, 40, 39, 37, 0, 267, 269, 270, 409, 291, 375, 321, 405, 314, 17, 84, 181, 91, 146]
MOUTH_INNER = [78, 191, 80, 81, 82, 13, 312, 311, 310, 415, 308, 324, 318, 402, 317, 14, 87, 178, 88, 95]
FACE_OVAL = [10, 338, 297, 332, 284, 251, 389, 356, 454, 323, 361, 288, 397, 365, 379, 378, 400, 377, 152, 148, 176,
             149, 150, 136, 172, 58, 132, 93, 234, 127, 162, 21, 54, 103, 67, 109]
NOSTRILS = [[79, 166, 59, 75, 60, 20, 238, 239], [309, 392, 289, 305, 290, 250, 458, 459]]


def _srgb_lab(bgr):
    from appearance_lab import srgb_u8_to_lab
    return srgb_u8_to_lab(bgr[..., ::-1])


def beard_roi(P, shape, iod):
    """Anatomical beard area mask (uint8) and the lip/nostril exclusion (uint8)."""
    H, W = shape[:2]
    roi = np.zeros((H, W), np.uint8)
    oval = P[FACE_OVAL, :2]
    # the lower face: oval points below the cheekbone line (nose-tip height minus a margin), plus a band under the jaw
    y_cut = P[1, 1] - 0.10 * iod      # 1 = nose tip
    low = oval[oval[:, 1] > y_cut]
    jaw = P[[234, 93, 132, 58, 172, 136, 150, 149, 176, 148, 152, 377, 400, 378, 379, 365, 397, 288, 361, 323, 454], :2]
    under = jaw + np.array([0.0, 0.32 * iod])          # neck band: beards continue under the jaw
    poly = np.vstack([low, under[::-1]]) if len(low) >= 3 else jaw
    hull = cv2.convexHull(np.round(np.vstack([poly, jaw, under])).astype(np.int32))
    cv2.fillConvexPoly(roi, hull, 1)
    # remove everything above the cheek line except two sideburn strips in front of the ears
    roi[: max(0, int(y_cut)), :] = 0
    for e_out in (234, 454):   # sideburn strips in front of the ears, from tragus height down to the cheek line
        a = P[e_out, :2]
        x0, x1 = sorted([a[0], a[0] + np.sign(P[1, 0] - a[0]) * 0.16 * iod])
        y0, y1 = int(a[1] - 0.05 * iod), int(y_cut) + 1
        roi[max(0, y0):max(0, y1), max(0, int(x0)):min(W, int(x1))] = 1
    excl = np.zeros((H, W), np.uint8)
    cv2.fillPoly(excl, [np.round(P[LIPS_OUTER, :2]).astype(np.int32)], 1)
    excl = cv2.dilate(excl, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (max(3, int(0.035 * iod)) | 1,) * 2))
    cv2.fillPoly(excl, [np.round(P[MOUTH_INNER, :2]).astype(np.int32)], 1)
    nos = np.zeros((H, W), np.uint8)
    for n in NOSTRILS:
        cv2.fillConvexPoly(nos, cv2.convexHull(np.round(P[n, :2]).astype(np.int32)), 1)
    # nostril shading and the columella/philtrum edges just below them are anatomy, not hair
    excl |= cv2.dilate(nos, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (max(3, int(0.09 * iod)) | 1,) * 2))
    # nasolabial folds (deep, sharp shading edges in a smile): ala -> mouth corner strips
    for ala, corner in ((129, 61), (358, 291)):
        cv2.line(excl, tuple(np.round(P[ala, :2]).astype(int)), tuple(np.round(P[corner, :2]).astype(int)), 1,
                 max(2, int(0.05 * iod)))
    return roi, excl


def clean_skin_ref(lab, P, iod, parse=None):
    """Median L*, C*, C*/L* of the upper cheeks (always beard-free) and the forehead centre."""
    H, W = lab.shape[:2]
    yy, xx = np.mgrid[0:H, 0:W]
    m = np.zeros((H, W), bool)
    for ids in ((50, 117), (280, 346)):
        c = P[list(ids), :2].mean(0)
        m |= (xx - c[0]) ** 2 + (yy - c[1]) ** 2 <= (0.10 * iod) ** 2
    if parse is not None:
        m &= np.isin(parse, (1, 10))
    L = lab[..., 0][m]
    C = np.hypot(lab[..., 1], lab[..., 2])[m]
    lo, hi = np.percentile(L, [15, 85])
    k = (L >= lo) & (L <= hi)
    Lr, Cr = float(np.median(L[k])), float(np.median(C[k]))
    return {"L": Lr, "C": Cr, "C_over_L": Cr / max(Lr, 1.0)}


def hair_score(bgr, P, parse=None):
    """(score map float32 [0,1] inside the ROI, roi mask, info dict)."""
    iod = float(np.linalg.norm(P[263, :2] - P[33, :2]))
    lab = _srgb_lab(bgr)
    ref = clean_skin_ref(lab, P, iod, parse)
    roi, excl = beard_roi(P, bgr.shape, iod)
    roi = (roi > 0) & (excl == 0)
    if parse is not None:   # BiSeNet labels a beard as face skin; long scalp hair over the jaw is hair (17): not beard
        keep = np.isin(parse, (1, 14)).astype(np.uint8)
        # a thin margin inside the face outline: the outline itself (against hair or background) is an edge, not hair
        keep = cv2.erode(keep, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (max(3, int(0.06 * iod)) | 1,) * 2))
        roi &= keep > 0
    L, C = lab[..., 0], np.hypot(lab[..., 1], lab[..., 2])
    # darkness: 0 at the skin's L*, 1 at 55 % of it
    dark = np.clip((ref["L"] - L) / (0.45 * ref["L"]), 0.0, 1.0)
    # grey / white hair: chroma per lightness well below the skin's while not much darker than skin
    cl = C / np.maximum(L, 5.0)
    desat = np.clip((ref["C_over_L"] - cl) / (0.6 * ref["C_over_L"]), 0.0, 1.0)
    grey = desat * np.clip((L - 0.45 * ref["L"]) / (0.15 * ref["L"]), 0.0, 1.0)
    # texture at the strand scale relative to the same image's clean skin (pores are finer and weaker); a shadow on
    # skin is smooth, so darkness alone is not hair
    # band-pass magnitude at the strand scale, then its MEDIAN over a ~4 mm window: hair fills the window with
    # texture, a single shading edge (jaw line, face outline) occupies a thin line of it and drops out
    from scipy.ndimage import median_filter
    Lf = L.astype(np.float32)
    sg = max(0.8, 0.012 * iod)
    dog = np.abs(cv2.GaussianBlur(Lf, (0, 0), 0.5 * sg) - cv2.GaussianBlur(Lf, (0, 0), 2.0 * sg))
    k = 160.0 / iod if iod > 160 else 1.0            # work at ~160 px IOD
    small = cv2.resize(dog, None, fx=k, fy=k, interpolation=cv2.INTER_AREA) if k < 1 else dog
    win = max(3, int(round(0.065 * iod * k)) | 1)
    tex = median_filter(small, size=win)
    tex = cv2.resize(tex, (L.shape[1], L.shape[0]), interpolation=cv2.INTER_LINEAR) if k < 1 else tex
    yy, xx = np.mgrid[0:L.shape[0], 0:L.shape[1]]
    skin_m = np.zeros(L.shape, bool)
    for ids in ((50, 117), (280, 346), (151, 9)):
        c = P[list(ids), :2].mean(0)
        skin_m |= (xx - c[0]) ** 2 + (yy - c[1]) ** 2 <= (0.10 * iod) ** 2
    ts = float(np.median(tex[skin_m])) if skin_m.any() else float(np.median(tex[roi]))
    floor_ = max(1.6 * ts, 1.0)   # L* units: skin pores rarely exceed 1, retouched skin far less
    gate = np.clip((tex - floor_) / 2.0, 0.0, 1.0)
    score = np.maximum(dark, grey) * gate
    score = np.clip((score - 0.10) / 0.40, 0.0, 1.0).astype(np.float32)
    score[~roi] = 0.0
    info = {"iod_px": iod, "skin_ref": {k: round(v, 3) for k, v in ref.items()}, "skin_texture": round(ts, 3), "roi_px": int(roi.sum())}
    return score, roi, info


def coverage(score, roi, iod):
    """Apparent coverage: score averaged over ~2 mm disks (normalised inside the ROI)."""
    s = max(1.0, 0.035 * iod)
    num = cv2.GaussianBlur(score * roi, (0, 0), s)
    den = cv2.GaussianBlur(roi.astype(np.float32), (0, 0), s)
    cov = np.where(den > 0.2, num / np.maximum(den, 1e-6), 0.0).astype(np.float32)
    cov[~roi] = 0.0
    return cov


REGION_DEF = {   # name: (landmark ids whose convex hull defines it)
    "moustache": [164, 167, 165, 92, 186, 57, 43, 106, 182, 83, 18, 313, 406, 335, 273, 287, 410, 322, 391, 393],
    "chin": [17, 314, 405, 321, 375, 291, 287, 432, 434, 430, 431, 262, 428, 199, 208, 32, 211, 210, 214, 212, 57, 61, 146, 91, 181, 84],
    "jaw_r": [132, 58, 172, 136, 150, 149, 176, 148, 152, 208, 32, 211, 210, 214, 192, 213, 147, 123],
    "jaw_l": [361, 288, 397, 365, 379, 378, 400, 377, 152, 428, 262, 431, 430, 434, 416, 433, 376, 352],
    "cheek_r": [123, 147, 213, 192, 214, 212, 216, 206, 205, 50, 117],
    "cheek_l": [352, 376, 433, 416, 434, 432, 436, 426, 425, 280, 346],
}


def regions(cov, score, roi, P):
    out = {}
    H, W = cov.shape
    for name, ids in REGION_DEF.items():
        m = np.zeros((H, W), np.uint8)
        cv2.fillConvexPoly(m, cv2.convexHull(np.round(P[ids, :2]).astype(np.int32)), 1)
        m = (m > 0) & roi
        if m.sum() < 30:
            continue
        out[name] = {"coverage": round(float(cov[m].mean()), 3), "hair_px_frac": round(float((score[m] > 0.5).mean()), 3), "n": int(m.sum())}
    return out


def hair_colour(bgr, score):
    m = score > 0.6
    if m.sum() < 40:
        return None
    from appearance_lab import srgb_u8_to_linear
    lin = srgb_u8_to_linear(bgr[..., ::-1][m])
    # the hairs, not the skin between them: the darker quartile of the hair pixels (sub-pixel strands mix with skin)
    Y = lin @ np.array([0.2126, 0.7152, 0.0722])
    return np.median(lin[Y <= np.percentile(Y, 25)], 0)


def grey_fraction(bgr, score, skin_ref=None):
    """Share of the visible hair that is unpigmented (salt and pepper): hair pixels that are both desaturated against
    the subject's own skin and not dark. Near-black hair is achromatic too, so the lightness bound is absolute
    (relative to the clean skin), not relative to the darkest hair. S1 0.28, S7 0.08, S6 0.006 on the front photos."""
    m = score > 0.6
    if m.sum() < 80:
        return 0.0
    from appearance_lab import srgb_u8_to_lab
    lab = srgb_u8_to_lab(bgr[..., ::-1][m]).reshape(-1, 3)
    L, C = lab[:, 0], np.hypot(lab[:, 1], lab[:, 2])
    skinL = float((skin_ref or {}).get("L") or 65.0)
    skinC = float((skin_ref or {}).get("C") or 25.0)
    return float(((C < 0.45 * skinC) & (L > 0.55 * skinL)).mean())


def analyse(bgr, P=None, parse=None):
    if P is None:
        import likeness_mp
        P, _ = likeness_mp.detect(bgr)
        if P is None:
            return None
    score, roi, info = hair_score(bgr, P, parse)
    cov = coverage(score, roi, info["iod_px"])
    reg = regions(cov, score, roi, P)
    col = hair_colour(bgr, score)
    total = float(cov[roi].mean()) if roi.any() else 0.0
    info["grey_fraction"] = round(grey_fraction(bgr, score, info.get("skin_ref")), 3)
    info.update({"coverage_mean": round(total, 3), "regions": reg,
                 "hair_lin_rgb": None if col is None else [round(float(x), 4) for x in col]})
    return {"score": score, "coverage": cov, "roi": roi, "info": info, "P": P}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("photo")
    ap.add_argument("--out", default=".")
    ap.add_argument("--parse", help="BiSeNet label png of the same image (optional)")
    a = ap.parse_args()
    bgr = cv2.imread(a.photo)
    parse = None
    if a.parse:
        parse = cv2.imread(a.parse, cv2.IMREAD_UNCHANGED)
        parse = parse[..., 0] if parse.ndim == 3 else parse
    r = analyse(bgr, parse=parse)
    if r is None:
        print("no face"); return 1
    out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
    vis = bgr.copy()
    heat = cv2.applyColorMap((r["coverage"] * 255).astype(np.uint8), cv2.COLORMAP_INFERNO)
    m = r["roi"]
    vis[m] = (0.4 * vis[m] + 0.6 * heat[m]).astype(np.uint8)
    cv2.imwrite(str(out / "facial_hair_coverage.png"), vis)
    cv2.imwrite(str(out / "facial_hair_score.png"), (r["score"] * 255).astype(np.uint8))
    (out / "facial_hair.json").write_text(json.dumps(r["info"], indent=1))
    print(json.dumps(r["info"], indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
