#!/usr/bin/env python3
"""Independent appearance evaluation: photo vs native render, region by region.

    appearance_eval.py skin <photo.png> <render.png> [--json out.json] [--overlay out.png]

The evaluator never reads the pipeline's own textures or parameters. Both images go through the same steps:
MediaPipe face landmarks (478) place the regions, BiSeNet face parsing keeps only pixels labelled skin, and colour
is converted with the exact IEC 61966-2-1 sRGB decoding and CIE 1976 L*a*b* (D65), not 8-bit OpenCV Lab.

Skin regions (disks scaled by the inter-ocular distance, so resolution does not matter):
  cheek_r / cheek_l   malar cheek, above the beard line of a full beard
  forehead            between the brows and the hairline (dropped when hair covers it)
  nose                nasal dorsum
Each region reports the median L*, a*, b*, chroma C*ab and hue h_ab of its skin pixels (median per channel in
linear light, then converted: robust to pores, stubble and specular dots). The comparison reports per region
dL*, dC*, dh (degrees), dE76 and dE2000, and the mean over regions present in both images.

What this measures and what it does not: the source photo has unknown illumination and white balance, so the
photo-vs-render error mixes (a) renderer colour reproduction and (b) photographic lighting the reconstruction did
not remove. Use `calib` (render vs the albedo the renderer was given) to isolate (a).
"""
import argparse, json, sys
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "pipeline"))

SKIN = 1
NOSE = 10
REGIONS = {   # MediaPipe landmark centre(s), radius in IOD units, allowed parse labels
    "cheek_r": ((50, 117), 0.11, (SKIN,)),
    "cheek_l": ((280, 346), 0.11, (SKIN,)),
    "forehead": ((151, 9), 0.13, (SKIN,)),
    "nose": ((6, 197), 0.06, (SKIN, NOSE)),
}

_net = None


from appearance_lab import srgb_u8_to_linear as srgb_to_linear, linear_to_lab, lab_to_linear   # noqa: E402


def lch(lab):
    return float(lab[0]), float(np.hypot(lab[1], lab[2])), float(np.degrees(np.arctan2(lab[2], lab[1])) % 360)


def de2000(l1, l2):
    """CIEDE2000 (Sharma et al. 2005 reference implementation)."""
    L1, a1, b1 = l1
    L2, a2, b2 = l2
    C1, C2 = np.hypot(a1, b1), np.hypot(a2, b2)
    Cb = (C1 + C2) / 2
    G = 0.5 * (1 - np.sqrt(Cb ** 7 / (Cb ** 7 + 25 ** 7)))
    a1p, a2p = (1 + G) * a1, (1 + G) * a2
    C1p, C2p = np.hypot(a1p, b1), np.hypot(a2p, b2)
    h1p = np.degrees(np.arctan2(b1, a1p)) % 360
    h2p = np.degrees(np.arctan2(b2, a2p)) % 360
    dLp, dCp = L2 - L1, C2p - C1p
    dh = h2p - h1p
    if C1p * C2p == 0:
        dh = 0
    elif dh > 180:
        dh -= 360
    elif dh < -180:
        dh += 360
    dHp = 2 * np.sqrt(C1p * C2p) * np.sin(np.radians(dh / 2))
    Lbp, Cbp = (L1 + L2) / 2, (C1p + C2p) / 2
    hsum = h1p + h2p
    if C1p * C2p == 0:
        hbp = hsum
    elif abs(h1p - h2p) <= 180:
        hbp = hsum / 2
    else:
        hbp = (hsum + 360) / 2 if hsum < 360 else (hsum - 360) / 2
    T = 1 - 0.17 * np.cos(np.radians(hbp - 30)) + 0.24 * np.cos(np.radians(2 * hbp)) + 0.32 * np.cos(np.radians(3 * hbp + 6)) \
        - 0.20 * np.cos(np.radians(4 * hbp - 63))
    dth = 30 * np.exp(-(((hbp - 275) / 25) ** 2))
    Rc = 2 * np.sqrt(Cbp ** 7 / (Cbp ** 7 + 25 ** 7))
    Sl = 1 + 0.015 * (Lbp - 50) ** 2 / np.sqrt(20 + (Lbp - 50) ** 2)
    Sc, Sh = 1 + 0.045 * Cbp, 1 + 0.015 * Cbp * T
    Rt = -np.sin(np.radians(2 * dth)) * Rc
    return float(np.sqrt((dLp / Sl) ** 2 + (dCp / Sc) ** 2 + (dHp / Sh) ** 2 + Rt * (dCp / Sc) * (dHp / Sh)))


def landmarks(bgr):
    import likeness_mp
    P, _ = likeness_mp.detect(bgr)
    return P


def parse_face(bgr, P):
    """BiSeNet labels on a square box around the detected face (the Photo Workspace parser, same weights)."""
    global _net
    import prepare_photo_views as ppv
    if _net is None:
        _net = ppv.load_net()
    torch, net = _net
    lo, hi = P[:, :2].min(0), P[:, :2].max(0)
    c, s = (lo + hi) / 2, int(max(hi - lo) * 1.9)
    box = (int(c[0] - s / 2), int(c[1] - s * 0.55), s)
    return ppv.parse(torch, net, bgr, box)


def skin_regions(bgr, P=None, lab_map=None):
    """{region: {"n": pixels, "lin": median linear RGB, "lab": [L,a,b], "lch": [L,C,h]}} plus the masks."""
    if P is None:
        P = landmarks(bgr)
        if P is None:
            return None, None
    if lab_map is None:
        lab_map = parse_face(bgr, P)
    iod = float(np.linalg.norm(P[263, :2] - P[33, :2]))
    H, W = bgr.shape[:2]
    yy, xx = np.mgrid[0:H, 0:W]
    lin = srgb_to_linear(bgr[..., ::-1])
    out, masks = {}, {}
    for name, (ids, rad, labels) in REGIONS.items():
        c = np.mean([P[i, :2] for i in ids], 0)
        m = ((xx - c[0]) ** 2 + (yy - c[1]) ** 2 <= (rad * iod) ** 2) & np.isin(lab_map, labels)
        # drop specular dots and dark hair/stubble pixels: keep the 10..90 % luminance band
        Y = lin[..., 1]
        if m.sum() >= 30:
            lo_, hi_ = np.percentile(Y[m], [10, 90])
            m &= (Y >= lo_) & (Y <= hi_)
        masks[name] = m
        if m.sum() < 30:
            continue
        med = np.median(lin[m], 0)
        L = linear_to_lab(med)
        out[name] = {"n": int(m.sum()), "lin": med.round(5).tolist(), "lab": L.round(2).tolist(), "lch": [round(x, 2) for x in lch(L)]}
    return out, masks


def compare_regions(ref, test):
    rows, acc = {}, []
    for k in REGIONS:
        if k not in ref or k not in test:
            continue
        a, b = np.array(ref[k]["lab"]), np.array(test[k]["lab"])
        La, Ca, ha = lch(a)
        Lb, Cb, hb = lch(b)
        dh = (hb - ha + 180) % 360 - 180
        r = {"dL": round(Lb - La, 2), "dC": round(Cb - Ca, 2), "C_ratio": round(Cb / max(Ca, 1e-6), 3), "dh_deg": round(dh, 1),
             "dE76": round(float(np.linalg.norm(b - a)), 2), "dE00": round(de2000(a, b), 2)}
        rows[k] = r
        acc.append(r)
    mean = {k: round(float(np.mean([r[k] for r in acc])), 3) for k in ("dL", "dC", "C_ratio", "dh_deg", "dE76", "dE00")} if acc else {}
    return {"regions": rows, "mean": mean, "n_regions": len(acc)}


def overlay(bgr, masks, path):
    o = bgr.copy()
    cols = [(0, 255, 0), (255, 128, 0), (0, 200, 255), (255, 0, 255)]
    for (k, m), c in zip(masks.items(), cols):
        o[m] = (0.45 * o[m] + 0.55 * np.array(c)).astype(np.uint8)
    cv2.imwrite(str(path), o)


def cmd_skin(a):
    out = {}
    for tag, p in (("photo", a.photo), ("render", a.render)):
        img = cv2.imread(str(p))
        reg, masks = skin_regions(img)
        if reg is None:
            out[tag] = {"error": f"no face detected in {p}"}
            continue
        out[tag] = reg
        if a.overlay:
            overlay(img, masks, Path(a.overlay).with_name(Path(a.overlay).stem + f"_{tag}.png"))
    if "error" not in out["photo"] and "error" not in out["render"]:
        out["compare"] = compare_regions(out["photo"], out["render"])
    s = json.dumps(out, indent=1)
    if a.json:
        Path(a.json).write_text(s)
    print(json.dumps(out.get("compare", out), indent=1))


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("skin")
    s.add_argument("photo")
    s.add_argument("render")
    s.add_argument("--json")
    s.add_argument("--overlay")
    s.set_defaults(fn=cmd_skin)
    a = ap.parse_args()
    a.fn(a)


if __name__ == "__main__":
    main()
