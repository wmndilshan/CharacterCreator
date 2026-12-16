#!/usr/bin/env python3
"""Low-frequency shading symmetrisation of a photo-baked FLAME skin atlas (experimental de-lighting).

A frontal photo bake keeps part of the photo's directional lighting in the albedo (photo_to_character.py removes 55 % of
the broad shading and 70 % of the mid band; the rest stays). When the renderer then lights and shadows the head, the
baked shading is applied twice. This tool removes only the left/right ANTISYMMETRIC part of the broad log-luminance
inside the face region:

    a(u, v) = 0.5 * (log Y_low(u, v) - log Y_low(1 - u, v)),   albedo' = albedo * exp(-a * w(u, v))

Assumption (stated, not recovered): the subject's broad skin reflectance is nearly left/right symmetric, so a large
broad asymmetry is illumination. Genuine asymmetry at the same scale (a birthmark, one-sided redness) is also reduced.
Chroma, fine detail (pores, freckles, moles: below the low-pass scale) and everything outside the face mask are kept.
The FLAME UV layout is mirror-symmetric about u = 0.5 on the face (the bake samples its cheeks at mirrored boxes).
The input atlas is never modified; the result is written to a new file.

usage: delight_symmetric.py <in_atlas.png> <out_atlas.png> [sigma_px=48] [report.json]
"""
import json, sys
import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter


def srgb_to_linear(c):
    return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(c):
    c = np.clip(c, 0.0, 1.0)
    return np.where(c <= 0.0031308, c * 12.92, 1.055 * c ** (1.0 / 2.4) - 0.055)


def face_mask(h, w):
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    yy /= h; xx /= w
    ell = ((xx - 0.50) / 0.195) ** 2 + ((yy - 0.52) / 0.225) ** 2     # the bake's own face ellipse (photo_to_character.py)
    m = np.clip(1.0 - (ell - 0.65) / 0.40, 0.0, 1.0)
    return gaussian_filter(m, w / 170.0)


def asymmetry(Y, m, sigma):
    L = np.log(np.maximum(gaussian_filter(Y, sigma), 1e-4))
    a = 0.5 * (L - L[:, ::-1])
    sel = (m > 0.5) & (np.abs(np.arange(Y.shape[1]) / Y.shape[1] - 0.5) > 0.03)[None, :]
    return a, {"mean_abs_log": float(np.abs(a[sel]).mean()), "p95_abs_log": float(np.percentile(np.abs(a[sel]), 95))}


def main():
    src, dst = sys.argv[1], sys.argv[2]
    sigma = float(sys.argv[3]) if len(sys.argv) > 3 else 48.0
    img = Image.open(src)
    rgba = np.asarray(img.convert("RGBA")).astype(np.float32) / 255.0
    lin = srgb_to_linear(rgba[..., :3])
    Y = lin @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    h, w = Y.shape
    m = face_mask(h, w)
    a, before = asymmetry(Y, m, sigma)
    gain = np.exp(-a * m)[..., None]
    out_lin = lin * gain
    Y2 = out_lin @ np.array([0.2126, 0.7152, 0.0722], np.float32)
    _, after = asymmetry(Y2, m, sigma)
    hi = lambda y: y - gaussian_filter(y, 2.0)
    detail_corr = float(np.corrcoef(hi(Y)[m > 0.5], hi(Y2)[m > 0.5])[0, 1])
    out = np.concatenate([linear_to_srgb(out_lin), rgba[..., 3:]], axis=-1)
    Image.fromarray((out * 255.0 + 0.5).astype(np.uint8), "RGBA").convert(img.mode if img.mode in ("RGB", "RGBA") else "RGB").save(dst)
    rep = {"input": src, "output": dst, "sigma_px": sigma, "size": [w, h], "asymmetry_before": before, "asymmetry_after": after,
           "gain_range": [float(gain.min()), float(gain.max())], "fine_detail_correlation": detail_corr,
           "assumption": "broad skin reflectance left/right symmetric; antisymmetric broad log-luminance treated as illumination"}
    if len(sys.argv) > 4:
        json.dump(rep, open(sys.argv[4], "w"), indent=1)
    print(json.dumps(rep, indent=1))


if __name__ == "__main__":
    main()
