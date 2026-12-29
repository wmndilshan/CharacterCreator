#!/usr/bin/env python3
"""The photographed skin without its beard.

A photo build paints what the camera saw: a beard is part of skin.png. The editor needs the skin under it as well, so that
"Clean shaven" (or another beard style) does not stand on the photographed one. shaven() writes skin_shaven.png beside
skin.png: tone continued from the clean skin around the beard, pores from the person's own cheek or forehead. That skin was
never seen by a camera; it is an estimate. mend() repairs the part of the bearded skin under the chin that no photo shows.

    python pipeline/photo_beard.py <build folder>        # add it to a build made before this existed"""
import json
import sys
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from photo_skin import push_pull, to_linear, to_srgb    # noqa: E402

ZONE = ("Cheek", "Nasolabial", "Upper lip", "Lower lip", "Mouth corner", "Chin", "Jawline", "Neck")
LUM = np.float32([0.2126, 0.7152, 0.0722])
MOUTH = (0.5025, 0.590, 0.054, 0.043)    # the mouth opening in the shared UV layout: centre and radii
# where the red of the lips ends: direction from that centre (degrees, 90 is down) and distance in units of the opening's radii.
# Measured in photographs projected on heads that fit them (photo_warp.py), without bending the photo; people differ by 0.02-0.05
LIP_EDGE = np.float32([(20, 1.08), (50, 1.18), (60, 1.32), (70, 1.44), (80, 1.54), (90, 1.58), (100, 1.60), (110, 1.58), (120, 1.52), (130, 1.42),
                       (140, 1.30), (165, 1.20), (190, 1.16), (210, 1.16), (220, 1.20), (230, 1.22), (240, 1.26), (250, 1.24), (260, 1.18),
                       (270, 1.16), (280, 1.18), (290, 1.16), (300, 1.14), (310, 1.08), (320, 1.04)])
W = 1024            # working size; the atlas keeps its own resolution


def region_masks(obj, size):
    """UV masks of the anatomical regions: (beard zone, face skin that can lend its tone and pores)"""
    from photo_to_character import asset
    reg = json.load(open(asset("heads/neutral_studio_regions.json")))
    vr, names = np.asarray(reg["vertex_region"]), reg["names"]
    uv, tv, tt = [], [], []
    for ln in open(obj):
        if ln.startswith("vt "):
            uv.append(ln.split()[1:3])
        elif ln.startswith("f "):
            q = [p.split("/") for p in ln.split()[1:4]]
            tv.append([int(p[0]) - 1 for p in q]); tt.append([int(p[1]) - 1 for p in q])
    uv, tv, tt = np.asarray(uv, np.float32), np.asarray(tv), np.asarray(tt)
    px = np.stack([uv[:, 0] * size, (1 - uv[:, 1]) * size], 1)

    def mask(sel):
        m = np.zeros((size, size), np.uint8)
        ids = [names.index(n) for n in sel if n in names]
        ok = (tv[:, 0] < len(vr)) & np.isin(vr[np.minimum(tv[:, 0], len(vr) - 1)], ids)
        for t in tt[ok]:
            cv2.fillConvexPoly(m, np.round(px[t]).astype(np.int32), 1)
        return m.astype(np.float32)
    grow = np.ones((size // 64 + 1,) * 2, np.uint8)
    zone = cv2.morphologyEx(mask(ZONE), cv2.MORPH_CLOSE, grow)
    # the "lip" regions reach to the nose and the chin; the red of the lips is only the rim of the mouth opening
    cx, cy = MOUTH[:2]
    x, y = np.meshgrid((np.arange(size) + 0.5) / size - cx, (np.arange(size) + 0.5) / size - cy)
    lips = (beyond_lips(size) < 0).astype(np.float32)
    # no beard grows on the nose or the lower lids, and both are dark enough to be taken for one
    zone[(y + cy < 0.522) & (np.abs(x) < 0.155)] = 0
    zone[(y + cy < 0.475) & (np.abs(x) < 0.215)] = 0
    return zone, mask(("Cheek", "Forehead", "Nasolabial")), lips


def beyond_lips(size):
    """distance past the edge of the lips in units of the mouth opening's radii (0.1 is about 1.7 mm); negative on the lips and in the mouth"""
    x, y = np.meshgrid(((np.arange(size) + 0.5) / size - MOUTH[0]) / MOUTH[2], ((np.arange(size) + 0.5) / size - MOUTH[1]) / MOUTH[3])
    edge = np.interp(np.degrees(np.arctan2(y, x)), LIP_EDGE[:, 0], LIP_EDGE[:, 1], period=360)
    return (np.hypot(x, y) - np.maximum(edge, 1.0)).astype(np.float32)


def opening(size):
    """1 inside the mouth opening"""
    x, y = np.meshgrid((np.arange(size) + 0.5) / size - MOUTH[0], (np.arange(size) + 0.5) / size - MOUTH[1])
    return ((x / MOUTH[2]) ** 2 + (y / MOUTH[3]) ** 2 < 1).astype(np.float32)


def membrane(im, w, size=256):
    """smooth continuation of im from the texels with weight w; low frequencies only, so a small grid is enough"""
    ws = cv2.resize(w, (size, size), interpolation=cv2.INTER_AREA)
    c = cv2.resize(im * w[..., None], (size, size), interpolation=cv2.INTER_AREA).reshape(size, size, -1)
    out = push_pull(c / np.maximum(ws, 1e-6)[..., None], np.where(ws > 0.3, 1, 0).astype(np.float32), 24)
    return cv2.resize(out, w.shape[::-1], interpolation=cv2.INTER_CUBIC).reshape(*w.shape, -1)


def blur(a, s):
    return cv2.GaussianBlur(a, (0, 0), s)


def pores(lin, ok, seed=2, hair=False):
    """relative fine detail (h, w, 1), quilted from the calmest patch of `ok`: clean skin, or beard when hair is set"""
    lum = lin @ LUM
    fine = lum / np.maximum(blur(lum, 5.0), 1e-3) - 1.0
    n, h = 88, lum.shape[0]
    k = (n, n)
    good = cv2.blur(ok, k)
    spread = cv2.blur(np.abs(np.clip(fine, -0.4, 0.4)), k)
    rough = cv2.blur(np.abs(lum - blur(lum, 20.0)) / np.maximum(blur(lum, 20.0), 1e-3), k)
    spots = cv2.dilate(np.abs(blur(fine, 1.5)), np.ones(k, np.uint8))       # a mole in the patch would repeat
    want, lim = (0.12, 0.5) if hair else (0.012, 0.10)
    r = n // 2 + 2
    cost = np.full_like(lum, 9.0)
    cost[r:-r, r:-r] = ((1.02 - good) * 6 + (0 if hair else rough * 4 + spots * 6) + np.abs(spread - want) * 10)[r:-r, r:-r]
    y, x = np.unravel_index(np.argmin(cost), cost.shape)
    tile = np.clip(fine[y - n // 2:y + n // 2, x - n // 2:x + n // 2], -lim, lim)
    rng, out, wt = np.random.default_rng(seed), np.zeros_like(lum), np.full_like(lum, 1e-6)
    ramp = np.minimum(np.arange(n) + 1, np.arange(n)[::-1] + 1) / (n / 2)
    win = np.outer(np.minimum(1, ramp * 2), np.minimum(1, ramp * 2)).astype(np.float32)
    for yy in range(0, h - n, n * 5 // 8):
        for xx in range(0, h - n, n * 5 // 8):
            t = tile if hair else np.rot90(tile, rng.integers(4))      # hairs keep their direction
            t = t[:, ::-1] if rng.integers(2) else t
            out[yy:yy + n, xx:xx + n] += t * win; wt[yy:yy + n, xx:xx + n] += win ** 2
    return (out / np.sqrt(wt))[..., None]


def beard_mask(lin, zone, donors, lips):
    """0..1: texels of the zone that are darker than the person's clean skin would be there"""
    lum = blur(lin @ LUM, 1.5)
    rows = np.arange(lum.shape[0])[:, None] < np.nonzero(lips.any(1))[0].min() - lum.shape[0] // 16
    tone = np.median(lum[(donors > 0) & rows])           # cheeks and forehead, above any beard
    skin = ((donors + zone) > 0) * (lum > 0.80 * tone) * (1 - cv2.dilate(lips, np.ones((9, 9), np.uint8)))
    skin = cv2.erode(skin.astype(np.float32), np.ones((5, 5), np.uint8))
    ref = np.minimum(membrane(np.repeat(lum[..., None], 3, 2), skin)[..., 0], 1.15 * tone)
    hair = np.clip((ref - lum) / np.maximum(ref, 1e-3) / 0.30 - 0.30, 0, 1) * (zone > 0) * (1 - lips)
    core = (blur(hair, 3.0) > 0.16).astype(np.uint8)
    core = cv2.morphologyEx(core, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (35, 35)))
    n, lab, st, _ = cv2.connectedComponentsWithStats(core)
    for i in range(1, n):
        if st[i, cv2.CC_STAT_AREA] < 0.0015 * core.size:
            core[lab == i] = 0              # a mole or a fold is not a beard
    mask = cv2.dilate(core, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (27, 27))).astype(np.float32)
    return blur(mask, 5.0) * (1 - blur(lips, 1.5)), core


def shaven(out_dir):
    """write skin_shaven.png; returns the share of the beard zone that was replaced (0: no beard, nothing written)"""
    d = Path(out_dir)
    src = cv2.imread(str(d / "skin.png"))
    if src is None:
        return 0.0
    full = to_linear(src[..., ::-1].astype(np.float32) / 255.0).astype(np.float32)
    lin = cv2.resize(full, (W, W), interpolation=cv2.INTER_AREA)
    zone, donors, lips = region_masks(d / "head.obj", W)
    m, core = beard_mask(lin, zone, donors, lips)
    share = float((core * zone).sum() / max(zone.sum(), 1))
    if share < 0.03:
        return 0.0
    keep = (np.clip(1 - m * 1.6, 0, 1) * (1 - blur(lips, 3.0)) * (blur(lin, 2.0) @ LUM > 0.02)).astype(np.float32)
    keep[m > 0.02] = 0
    face = cv2.dilate(np.maximum(zone, donors), np.ones((25, 25), np.uint8))
    low = blur(membrane(lin, keep * face), 6.0)
    clean = low * (1 + pores(lin, donors * (m < 0.02)))
    # moustache hairs over the lips: those texels get the tone of the lip that shows
    lum, ring = blur(lin, 1.0) @ LUM, lips * (1 - opening(W))
    red = np.median(lin[(ring > 0) & (np.arange(W)[:, None] > MOUTH[1] * W + MOUTH[3] * W * 0.6)], 0)
    dark = blur(np.clip(1.6 - 2.0 * lum / (red @ LUM), 0, 1) * lips, 2.0)[..., None] * (1 - blur(opening(W), 1.0))[..., None]
    lin2 = lin * (1 - dark) + red * (0.86 + 0.14 * np.clip(lum / (red @ LUM), 0, 1))[..., None] * dark
    m = np.maximum(m, dark[..., 0])
    clean = np.where(lips[..., None] > 0, lin2, clean)
    clean = np.where(cv2.dilate(lips, np.ones((9, 9), np.uint8))[..., None] > 0, blur(clean, 2.0), clean)
    size = (src.shape[1], src.shape[0])
    a = cv2.resize(m, size, interpolation=cv2.INTER_LINEAR)[..., None]
    out = full * (1 - a) + cv2.resize(clean, size, interpolation=cv2.INTER_CUBIC) * a
    cv2.imwrite(str(d / "skin_shaven.png"), np.clip(to_srgb(np.clip(out, 0, 1)) * 255, 0, 255).round().astype(np.uint8)[..., ::-1])
    return share


def coverage(out_dir):
    """beard_coverage.png from the two skins: how much darker the photographed one is than the skin under it. The front
    photo's own detector does not see the jaw, the sideburns or under the chin, and its map ended there in hard edges"""
    d = Path(out_dir)
    lum = []
    for name in ("skin.png", "skin_shaven.png"):
        im = cv2.resize(cv2.imread(str(d / name)), (W, W), interpolation=cv2.INTER_AREA)
        lum.append(blur(to_linear(im[..., ::-1].astype(np.float32) / 255.0).astype(np.float32) @ LUM, 2.0))
    c = 1 - lum[0] / np.maximum(lum[1], 1e-3)
    zone, _, lips = region_masks(d / "head.obj", W)
    c = np.clip((c - 0.14) / 0.74, 0, 1) ** 1.2 * 0.66 * (zone > 0) * (1 - np.maximum(lips, opening(W)))     # stubble below that stays in the skin
    # a beard has no cut edge: it thins out over a few millimetres towards the nose, the lips and the end of the zone
    keep = (zone > 0) * (1 - np.maximum(lips, opening(W)))
    # (between the nose and the lip there are only a few millimetres in all: a wide fade there would shave the middle of the moustache)
    y, x = np.mgrid[0:W, 0:W] / W
    far = np.clip(np.maximum((y - 0.66) / 0.03, (np.abs(x - 0.5) - 0.11) / 0.03), 0, 1)
    far = np.maximum(far, np.clip((y - 0.61) / 0.03, 0, 1) * np.clip((np.abs(x - 0.5) - 0.05) / 0.02, 0, 1))      # the ends of the moustache
    k = keep.astype(np.float32)
    c *= (1 - far) * blur(k, 1.5) + far * np.clip(2.0 * blur(k, 9.0) - 1.0, 0, 1) ** 0.7
    c = blur(c.astype(np.float32), 1.6)
    # the upper outline of the moustache: the zone ends there on a straight line, hair does not
    top = np.clip(2.2 * blur((zone > 0).astype(np.float32), 5.0) - 1.1, 0, 1)
    side = np.clip((np.abs(x - 0.5) - 0.02) / 0.03, 0, 1) * (y < 0.60) * (np.abs(x - 0.5) < 0.13)
    c *= (1 - side) + side * top
    cv2.imwrite(str(d / "beard_coverage.png"), (c * 255).round().astype(np.uint8))
    return float((c > 0.1).mean())


def mend(out_dir):
    """continue the beard over the part under the chin that no photo shows; changes skin.png, returns the repaired share"""
    d = Path(out_dir)
    src, prov = cv2.imread(str(d / "skin.png")), cv2.imread(str(d / "skin_provenance.png"))
    if src is None or prov is None:
        return 0.0
    full = to_linear(src[..., ::-1].astype(np.float32) / 255.0).astype(np.float32)
    lin = cv2.resize(full, (W, W), interpolation=cv2.INTER_AREA)
    zone, donors, lips = region_masks(d / "head.obj", W)
    seen = cv2.resize(prov, (W, W), interpolation=cv2.INTER_AREA)[..., 2] > 200
    y, x = np.mgrid[0:W, 0:W] / W
    hole = (~seen & (y > 0.66) & (y < 0.90) & (np.abs(x - 0.5) < 0.2)).astype(np.uint8)
    if hole.sum() < 0.0005 * W * W:
        return 0.0
    m, core = beard_mask(lin, zone, donors, lips)
    hole = cv2.dilate(hole, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (25, 25))).astype(np.float32)
    low = blur(membrane(lin, 1 - hole), 5.0)
    beard = core * (1 - hole) * (blur(lin @ LUM, 4.0) < 0.6 * np.median((lin @ LUM)[donors > 0]))
    tex = pores(lin, donors * (m < 0.02))
    if beard.mean() > 0.01:                 # hairs where the continued tone is dark, pores where it is skin
        k = np.clip(1.6 - 2.0 * (low @ LUM) / np.median((lin @ LUM)[donors > 0]), 0, 1)[..., None]
        tex = tex * (1 - k) + pores(lin, beard.astype(np.float32), hair=True) * k
    size = (src.shape[1], src.shape[0])
    a = cv2.resize(blur(hole, 5.0), size, interpolation=cv2.INTER_LINEAR)[..., None]
    out = full * (1 - a) + cv2.resize(low * (1 + tex), size, interpolation=cv2.INTER_CUBIC) * a
    cv2.imwrite(str(d / "skin.png"), np.clip(to_srgb(np.clip(out, 0, 1)) * 255, 0, 255).round().astype(np.uint8)[..., ::-1])
    return float(hole.mean())


def build(out_dir):
    """both textures; returns the entries for character_meta.json. A failure keeps the photographed skin alone"""
    d = Path(out_dir)
    try:
        mend(d)
        if shaven(d):
            if (d / "beard_coverage.png").exists():        # written only for a beard dense enough for strands
                coverage(d)
            return {"skin_shaven_png": str((d / "skin_shaven.png").resolve())}
    except (cv2.error, OSError, ValueError, KeyError) as e:
        print(f"Warning: no shaved skin ({type(e).__name__}: {e})", file=sys.stderr)
    return {}


def register(out_dir):
    """add the textures to an existing build"""
    p = Path(out_dir) / "character_meta.json"
    meta = json.loads(p.read_text())
    meta.update(build(out_dir))
    p.write_text(json.dumps(meta, indent=1))
    return meta.get("skin_shaven_png", "no beard found")


if __name__ == "__main__":
    for folder in sys.argv[1:]:
        print(folder, register(folder))
