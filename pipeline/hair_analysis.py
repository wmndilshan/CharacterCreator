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
    # loose hair in front of or beside the neck: its lowest point under the mouth (IOD) and on how many sides
    ym = 0.5 * (P[61, 1] + P[291, 1])
    low = hair[int(min(ym, H - 1)):]
    if low.sum() > 0.06 * iod * iod:
        out["below_mouth"] = round(float(np.percentile(np.nonzero(low)[0], 98)) / iod, 3)
        c = int(np.clip(xc, 0, W - 1))
        out["below_mouth_sides"] = int((low[:, :c].sum() > 0.03 * iod * iod)) + int((low[:, c:].sum() > 0.03 * iod * iod))
    # side band beside the eyes: from the outer eye corner outwards to the head outline, brow -> eye height
    yt, ye = int(yb - 0.15 * iod), int(max(P[33, 1], P[263, 1]))
    band = np.zeros_like(hair)
    band[yt:ye, : int(xl - 0.25 * iod)] = True
    band[yt:ye, int(xr + 0.25 * iod):] = True
    band &= head
    out["side_cover"] = round(float((hair & band).sum()) / max(1.0, float(band.sum())), 3)
    if bgr is not None:
        hm = hair.copy(); hm[int(yb):] = False
        if hm.any():
            out["hair_lum"] = round(float(np.median(bgr[hm] @ np.array([0.0722, 0.7152, 0.2126]))) / 255.0, 3)
        c = curl_coherence(bgr, hm, iod)
        if c is not None:
            out["curl_coherence"] = round(c, 3)
    return out


SHORT_NAPE = 0.235
EAR_VISIBLE = 0.008         # ear pixels over the squared skin height; uncovered ears measure 0.04-0.10


def init_without_profile(hp: dict) -> dict | None:
    """Starting groom when no side photo exists: from the three-quarter photos (hp["three_quarter"], side_metrics of each)
    and the front one. A three-quarter view hides the nape, so a tail shows in one photo at most. Hair seen below the
    ears in every view is loose; in one view only, a tail; in none, the hair is short or tied up, which these photos
    cannot tell apart: hp["short_likely"] (a beard was measured, or the user said male) decides, and "certain" is False."""
    f = hp["front"]
    tq = [t for t in hp.get("three_quarter") or [] if t and not t.get("bald")]
    nape = [t["nape_low"] for t in tq if t.get("nape_low") is not None]
    below = f.get("below_mouth", -1.0)
    certain = True
    if len(nape) > 1 and min(nape) >= SHORT_NAPE or not nape and below > 0.25 and f.get("below_mouth_sides") == 2:
        low = min(nape) if nape else below
        cls = "medium" if low < 0.45 else "long"
    elif nape and max(nape) >= 0.10 or f.get("below_mouth_sides") == 1:
        cls = "tied"
    else:
        cls, certain = "short" if hp.get("short_likely") else "tied", False
    # typical side measurements of the class; the photographed crown height still counts
    side = {"nape_low": {"short": 0.12, "tied": 0.30, "medium": 0.34, "long": 0.60}[cls], "back_ext": 0.6, "ear_area": 0.05,
            "top_ext": float(np.mean([t["top_ext"] for t in tq if t.get("top_ext") is not None] or [0.3]))}
    r = hair_init({"front": f, "left": side, "class": cls})
    r["evidence"].update(source="three-quarter photos" if tq else "front photo", certain=certain,
                         nape_low=[round(x, 3) for x in nape], ear_area=[t.get("ear_area") for t in tq], back_ext=None)
    return r


def hair_colour(views, gain=(1.0, 1.0, 1.0), clipped=False):
    """Median linear colour of the scalp hair over the parsed photos [(bgr, parse)], times gain; None with too few pixels.
    clipped (short hair): the darker pixels only, because clippered sides show skin between the hairs."""
    import cv2
    from photo_skin import to_linear
    px = []
    for bgr, lab in views:
        if lab is None or lab.shape[:2] != bgr.shape[:2]:
            continue
        r = max(3, bgr.shape[1] // 200) | 1
        m = cv2.erode((lab == HAIR).astype(np.uint8), np.ones((r, r), np.uint8)) > 0
        v = bgr[m][:, ::-1].astype(np.float64) / 255.0
        if len(v) > 500:
            px.append(v[np.random.default_rng(0).choice(len(v), min(len(v), 30000), replace=False)])
    if not px:
        return None
    px = np.concatenate(px)
    lum = px @ np.array([0.2126, 0.7152, 0.0722])
    lo, hi = np.percentile(lum, [5, 60] if clipped else [30, 85])
    return to_linear(np.median(px[(lum >= lo) & (lum <= hi)], 0)) * np.asarray(gain, np.float64)


def fibre_colour(lin_rgb):
    """Fibre colour (linear) that looks like a photographed hair colour. A photo shows a mass of hair in its own shade, and the
    strand shaders do the same to their fibre colour: they return a third to a half
    of it with a little sheen (editor captures of the front, the sides and the back). The hue is kept where the result would be too light."""
    c = np.asarray(lin_rgb, np.float64)
    a = np.maximum(c - 0.002, 0.3 * c) / 0.45
    return a * np.minimum(1.0, 0.80 / np.maximum(a.max(-1, keepdims=True), 1e-6))


def brow_shade(brow_eu, hair_eu):
    """melanin of the brows; the brow ridge's shade makes them read too dark in a photo, and brows are seldom more than a
    shade or two darker than light hair"""
    return min(brow_eu, hair_eu + 2.0) if hair_eu < 4.0 else brow_eu


def black_hair(eu, pheo, brow_eu=None, lum=None):
    """eumelanin of dark hair without warmth. Black hair reflects no colour of its own: the light a photo shows on it is gloss,
    which fibre_colour takes for a lighter pigment. The strands add that gloss again, so they need the pigment of black hair.
    Strong gloss hides even that: hair with no warmth at all, dark in the picture (lum), under dark brows (brow_eu) is black"""
    if brow_eu is not None and lum is not None and pheo < 0.1 and lum < 0.22 and brow_eu > 5.5:
        return float(max(eu, 10.5))
    k = float(np.clip((eu - 5.0) / 1.5, 0, 1) * np.clip((0.45 - pheo) / 0.25, 0, 1))
    return float(eu + k * (max(eu, 10.5) - eu))


def gray_share(lin_rgb) -> float:
    """share of white hairs that explains a hair colour (linear RGB) lighter than dark hair but without its warmth: pigmented
    hair is at least twice as red as blue at any lightness, white hair is neutral. Ash blond photographed in cool light comes
    close (red / blue 1.3), so only nearly colourless hair counts, and the caller asks for clipped hair only"""
    r, g, b = (float(max(x, 1e-4)) for x in lin_rgb)
    lum = 0.2126 * r + 0.7152 * g + 0.0722 * b
    neutral = float(np.clip((1.30 - r / b) / 0.10, 0, 1))
    return neutral * float(np.clip((lum - 0.06) / 0.40, 0, 0.9))


def hair_init(hp: dict) -> dict | None:
    """Starting groom from the photo measurements, for any length (bald photos: None, the caller hides the hair).

    Length class from the side views: the lowest hair below the ear bottom over the skin-box height (nape_low)
      short  < 0.235 (hair ends near the ear: S1, S7)
      medium < 0.45  (jaw / chin length: S2, S3)
      long   >= 0.45 (S4, S5)
    Curl from the orientation coherence of the hair texture, fringe from a forehead covered by hair (hairline_h <
    0.30 IOD), crown volume from the top width. The base style is a parameter set chosen by class and curl; every
    measured field then overrides it. The numbers are a prior: the appearance fit refines them against renders."""
    f = hp.get("front") or {}
    sides = [hp[k] for k in ("left", "right") if isinstance(hp.get(k), dict) and not hp[k].get("bald") and hp[k]]
    if not sides and not f.get("bald") and f.get("hairline_h") is not None:
        return init_without_profile(hp)
    if f.get("bald") or not sides or f.get("hairline_h") is None:
        return None
    # the longer side: a tail or long hair may hang on the far side of one of the photos, and photos crop the back
    nape = float(max([s["nape_low"] for s in sides if s.get("nape_low") is not None] or [0.5]))
    ear = float(np.mean([s.get("ear_area", 0.0) for s in sides]))
    back = float(np.mean([s["back_ext"] for s in sides if s.get("back_ext") is not None] or [0.7]))
    top = float(np.mean([s["top_ext"] for s in sides if s.get("top_ext") is not None] or [0.3]))
    coh = f.get("curl_coherence")
    curl = float(np.clip((0.85 - coh) / 0.30, 0.0, 1.0)) if coh is not None else 0.0
    curl *= float(np.clip((f.get("hair_lum", 1.0) - 0.08) / 0.06, 0.0, 1.0))       # nearly black in the photo: noise, not strands
    fringe = f["hairline_h"] < 0.30
    vol = float(np.clip((f.get("width_top", 1.0) - 1.0) / 0.4, -0.5, 0.5))
    cls = "short" if (nape < SHORT_NAPE and back < 0.8) else "medium" if nape < 0.45 else "long"
    if hp.get("class") in ("short", "medium", "long", "tied"):    # decided by init_without_profile
        cls = hp["class"]
    elif cls == "medium" and ear > EAR_VISIBLE and not fringe:      # below the ears, yet both ears are free: tied back
        cls = "tied"
    if cls == "tied":
        base = "ponytail_high" if top > 0.40 else "ponytail_low"      # hair piled well above the forehead: tied high
        fields = {}
    elif cls == "short":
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
    if cls != "tied":                                                # tied styles are drawn sleek
        fields["curlPattern"] = round(1.0 + 2.3 * curl, 2)
    fields["bangsLengthCm"] = 8.0 if fringe and cls != "short" else 0.0
    if fringe and cls != "short":
        fields["bangsWidth"] = 0.75
    return {"class": cls, "base_style": base, "fields": fields,
            "evidence": {"nape_low": round(nape, 3), "ear_area": round(ear, 4), "back_ext": round(back, 3), "top_ext": round(top, 3),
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
    out["ear_area"] = round(float(ear.sum()) / (hgt * hgt), 4)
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
