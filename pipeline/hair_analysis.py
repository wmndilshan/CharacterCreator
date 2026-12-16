#!/usr/bin/env python3
"""Scalp-hair measurements of one image, identical for a subject photo and a render of the character, so the hairstyle
fit can compare like with like (analysis by synthesis) without knowing the skull under the hair.

All lengths are in units of the inter-ocular distance (IOD, outer eye corners) of the same image, measured from
MediaPipe landmarks; the hair and skin masks are BiSeNet labels (17 hair, 1 skin) of the Photo Workspace parser.

Front view:
  hairline_h      brow top -> lowest hair pixel above it, median over the central forehead columns (forehead height)
  hairline_temple same at the outer eye corners (temple recession: larger than the centre = receding temples)
  hairline_curve  temple minus centre (positive: M-shaped / receding corners)
  top_h           brow top -> topmost hair pixel (crown height incl. volume)
  width_temple    hair+skin width at the level of the forehead centre, over the face width at the eyes
  width_top       hair width half-way between the hairline and the top (side volume of the upper head)
  side_cover      share of the side band beside the eyes (ear side of the outer eye corner) covered by hair
  bald            hair area above the brows < 4 % of IOD^2 * 4
Side view (no landmarks needed; the face's skin box is the reference):
  back_ext        hair behind the skin box, over the skin box height
  top_ext         hair above the skin box, over the skin box height
  nape_low        lowest hair row below the ear (label 7/8) bottom, over the skin box height (negative: above)
"""
from __future__ import annotations

import argparse, json, sys
from pathlib import Path

import numpy as np

HAIR, SKIN = 17, 1
EARS = (7, 8)


def _brow_top(P):
    # upper brow contour (MediaPipe): 70 63 105 66 107 | 336 296 334 293 300
    ids = [70, 63, 105, 66, 107, 336, 296, 334, 293, 300]
    return float(np.min(P[ids, 1]))


def curl_coherence(bgr, hair_mask, iod):
    """Median orientation coherence of the hair texture (structure tensor at strand-clump scale): straight or combed
    hair is coherent (~0.85-0.9 on the subject photos), wavy ~0.7, curly ~0.5."""
    import cv2
    m = cv2.erode(hair_mask.astype(np.uint8), np.ones((7, 7), np.uint8)) > 0
    if m.sum() < 500:
        return None
    g = cv2.cvtColor(bgr, cv2.COLOR_BGR2GRAY).astype(np.float32)
    k = max(1.0, 0.012 * iod)
    gs = cv2.GaussianBlur(g, (0, 0), k)
    gx, gy = cv2.Sobel(gs, cv2.CV_32F, 1, 0), cv2.Sobel(gs, cv2.CV_32F, 0, 1)
    S = 6 * k
    jxx, jyy, jxy = (cv2.GaussianBlur(a, (0, 0), S) for a in (gx * gx, gy * gy, gx * gy))
    coh = np.sqrt((jxx - jyy) ** 2 + 4 * jxy ** 2) / (jxx + jyy + 1e-6)
    return float(np.median(coh[m]))


def front_metrics(parse: np.ndarray, P: np.ndarray, bgr=None) -> dict:
    H, W = parse.shape[:2]
    iod = float(np.linalg.norm(P[263, :2] - P[33, :2]))
    hair = parse == HAIR
    head = hair | (parse == SKIN) | np.isin(parse, (2, 3, 4, 5, 10))   # skin, brows, eyes, nose
    yb = _brow_top(P)
    xl, xr = sorted([float(P[33, 0]), float(P[263, 0])])
    xc = 0.5 * (xl + xr)

    def hairline_at(xs):
        hs = []
        for x in xs:
            x = int(round(x))
            if not (0 <= x < W):
                continue
            col = hair[: int(yb), x]
            ys = np.nonzero(col)[0]
            if len(ys) == 0:
                continue
            # the lowest hair pixel of the contiguous hair run reaching from above (a stray fringe strand doesn't count)
            run_end = ys[-1]
            hs.append((yb - run_end) / iod)
        return hs

    cen = hairline_at(np.linspace(xc - 0.25 * iod, xc + 0.25 * iod, 15))
    tl = hairline_at(np.linspace(xl - 0.05 * iod, xl + 0.10 * iod, 5))
    tr = hairline_at(np.linspace(xr - 0.10 * iod, xr + 0.05 * iod, 5))
    above = hair[: int(yb)]
    bald = above.sum() < 0.04 * 4 * iod * iod
    out = {"iod_px": round(iod, 1), "bald": bool(bald), "hair_area_above_brow": round(float(above.sum()) / (iod * iod), 3)}
    if bald or not cen:
        return out
    hl = float(np.median(cen))
    out["hairline_h"] = round(hl, 3)
    t = [float(np.median(v)) for v in (tl, tr) if v]
    if t:
        out["hairline_temple"] = round(float(np.mean(t)), 3)
        out["hairline_curve"] = round(out["hairline_temple"] - hl, 3)
    ys = np.nonzero(hair.any(axis=1))[0]
    top = float(ys.min())
    out["top_h"] = round((yb - top) / iod, 3)
    face_w = float(np.linalg.norm(P[454, :2] - P[234, :2])) or 1.0   # tragus-level face width
    row = int(round(yb - hl * iod))
    def width(r):
        r = int(np.clip(r, 0, H - 1)); xs = np.nonzero(head[r])[0]
        return float(xs.max() - xs.min()) if len(xs) else 0.0
    out["width_temple"] = round(width(row) / face_w, 3)
    out["width_top"] = round(width(0.5 * (row + top)) / face_w, 3)
    # side band beside the eyes: from the outer eye corner outwards to the head outline, brow -> eye height
    yt, ye = int(yb - 0.15 * iod), int(max(P[33, 1], P[263, 1]))
    band = np.zeros_like(hair)
    band[yt:ye, : int(xl - 0.25 * iod)] = True
    band[yt:ye, int(xr + 0.25 * iod):] = True
    band &= head
    out["side_cover"] = round(float((hair & band).sum()) / max(1.0, float(band.sum())), 3)
    if bgr is not None:
        hm = hair.copy(); hm[int(yb):] = False
        c = curl_coherence(bgr, hm, iod)
        if c is not None:
            out["curl_coherence"] = round(c, 3)
    return out


def hair_init(hp: dict) -> dict | None:
    """Starting groom from the photo measurements, for any length (bald photos: None, the caller hides the hair).

    Length class from the side views: the lowest hair below the ear bottom over the skin-box height (nape_low)
      short  < 0.22  (hair ends near the ear: S1, S7)
      medium < 0.45  (jaw / chin length: S2, S3)
      long   >= 0.45 (S4, S5)
    Curl from the orientation coherence of the hair texture, fringe from a forehead covered by hair (hairline_h <
    0.30 IOD), crown volume from the top width. The base style is a parameter set chosen by class and curl; every
    measured field then overrides it. The numbers are a prior: the appearance fit refines them against renders."""
    f = hp.get("front") or {}
    sides = [hp[k] for k in ("left", "right") if isinstance(hp.get(k), dict) and not hp[k].get("bald") and hp[k]]
    if f.get("bald") or not sides or f.get("hairline_h") is None:
        return None
    nape = float(np.mean([s["nape_low"] for s in sides if s.get("nape_low") is not None] or [0.5]))
    back = float(np.mean([s["back_ext"] for s in sides if s.get("back_ext") is not None] or [0.7]))
    top = float(np.mean([s["top_ext"] for s in sides if s.get("top_ext") is not None] or [0.3]))
    coh = f.get("curl_coherence")
    curl = float(np.clip((0.85 - coh) / 0.30, 0.0, 1.0)) if coh is not None else 0.0
    fringe = f["hairline_h"] < 0.30
    vol = float(np.clip((f.get("width_top", 1.0) - 1.0) / 0.4, -0.5, 0.5))
    cls = "short" if (nape < 0.22 and back < 0.8) else "medium" if nape < 0.45 else "long"
    if cls == "short":
        base = "curly_top" if curl > 0.6 else "side_part"
        fields = {"lengthTopCm": round(float(np.clip(2.0 + 12.0 * top, 2.0, 14.0)), 2),
                  "lengthSideCm": 2.0, "lengthBackCm": 2.5, "taper": 0.5, "taperHeightDeg": 10.0,
                  "crownVolume": round(1.0 + vol, 2), "sideVolume": 0.5, "shortCurlDamping": round(0.8 * curl, 2)}
    elif cls == "medium":
        base = "bob_bangs"
        side = float(np.clip(16.0 + 40.0 * (nape - 0.22), 16.0, 30.0))
        fields = {"lengthTopCm": round(side * 1.05, 2), "lengthSideCm": round(side, 2), "lengthBackCm": round(side, 2),
                  "bulk": round(float(np.clip(0.45 + vol, 0.15, 0.9)), 2)}
    else:
        base = "long_curly" if curl > 0.6 else "long_straight_layered"
        side = float(np.clip(30.0 + 40.0 * (nape - 0.45), 30.0, 55.0))
        fields = {"lengthTopCm": round(side * 0.95, 2), "lengthSideCm": round(side, 2), "lengthBackCm": round(side * 1.08, 2)}
    fields["curlPattern"] = round(1.0 + 2.3 * curl, 2)
    fields["bangsLengthCm"] = 8.0 if fringe and cls != "short" else 0.0
    if fringe and cls != "short":
        fields["bangsWidth"] = 0.75
    return {"class": cls, "base_style": base, "fields": fields,
            "evidence": {"nape_low": round(nape, 3), "back_ext": round(back, 3), "top_ext": round(top, 3),
                         "curl_coherence": coh, "curl": round(curl, 3), "fringe": bool(fringe), "hairline_h": f["hairline_h"]}}


def side_metrics(parse: np.ndarray) -> dict:
    hair = parse == HAIR
    skin = parse == SKIN
    if skin.sum() < 500:
        return {}
    ys, xs = np.nonzero(skin)
    y0, y1 = np.percentile(ys, [1, 99]); x0, x1 = np.percentile(xs, [1, 99])
    hgt = float(y1 - y0) or 1.0
    # facing direction: the nose/lip side has skin protruding past the hair; the hair mass sits on the other side
    hy, hx = np.nonzero(hair)
    out = {"skin_h_px": round(hgt, 1), "bald": bool(hair.sum() < 0.02 * hgt * hgt)}
    if out["bald"]:
        return out
    faces_left = np.median(hx) > 0.5 * (x0 + x1)
    back = (hx - x1) if faces_left else (x0 - hx)
    out["back_ext"] = round(float(np.percentile(back, 99)) / hgt, 3)
    out["top_ext"] = round(float(y0 - np.percentile(hy, 1)) / hgt, 3)
    ear = np.isin(parse, EARS)
    if ear.sum() > 50:
        eb = float(np.nonzero(ear)[0].max())
        out["nape_low"] = round(float(np.percentile(hy, 99) - eb) / hgt, 3)
    return out


def analyse(bgr, P=None, parse=None, view="front") -> dict:
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
    import appearance_eval as ae
    if view == "front":
        if P is None:
            P = ae.landmarks(bgr)
            if P is None:
                return {"error": "no face"}
        if parse is None:
            parse = ae.parse_face(bgr, P)
        return front_metrics(parse, P, bgr)
    if parse is None:
        parse = parse_side(bgr)
    return side_metrics(parse)


def parse_side(bgr):
    """BiSeNet on a side view: the square box is the whole image's central square (the side photos and the side
    renders are framed around the head)."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
    import appearance_eval as ae
    import prepare_photo_views as ppv
    if ae._net is None:
        ae._net = ppv.load_net()
    torch, net = ae._net
    H, W = bgr.shape[:2]
    s = min(H, W)
    return ppv.parse(torch, net, bgr, ((W - s) // 2, (H - s) // 2, s))


def main():
    import cv2
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("--view", default="front", choices=["front", "side"])
    a = ap.parse_args()
    print(json.dumps(analyse(cv2.imread(a.image), view=a.view), indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
