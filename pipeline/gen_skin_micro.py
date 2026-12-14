#!/usr/bin/env python3
"""Phase 20 skin micro-relief: tileable tangent-space normal map + cavity (alpha) for the face shader's pore slot.

Physical scale: face_pbr.frag tiles this map 14x across the head UV (uSkinDetail.y in studio HD); the face spans ~0.4 UV
over ~150 mm, so one tile is ~27 mm and a 1024 px tile is ~0.026 mm/px. Built from measured skin micro-structure:
  pores        dense pits ~0.06-0.14 mm across, ~0.45 mm apart (jittered lattice, random depth / size)
  furrows      the polygonal dermal furrow network (cells ~0.5-1.1 mm, slightly anisotropic along Langer-like lines,
               two superimposed scales) as shallow grooves
  micro noise  faint band-limited relief (stratum corneum)
All parts are periodic (FFT convolution / wrapped Voronoi), so the tile repeats seamlessly. Mipmaps fade it with distance.
-> assets/skin/pore_micro_normal.png (the previous map is kept as pore_micro_normal_v1.png)
"""
import os
import shutil
import numpy as np
from PIL import Image

N = 1024
MM_PER_PX = 27.0 / N
rng = np.random.default_rng(20)
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "assets/skin/pore_micro_normal.png")


def periodic_gauss(img, sigma_px):
    f = np.fft.fftfreq(N)
    g = np.exp(-2 * (np.pi * sigma_px) ** 2 * (f[:, None] ** 2 + f[None, :] ** 2))
    return np.real(np.fft.ifft2(np.fft.fft2(img) * g))


def pores():
    pitch = 0.45 / MM_PER_PX                      # ~17 px
    n = int(N / pitch)
    imp_small = np.zeros((N, N)); imp_big = np.zeros((N, N))
    for i in range(n):
        for j in range(n):
            x = int((i + 0.5 + rng.uniform(-0.45, 0.45)) * pitch) % N
            y = int((j + 0.5 + rng.uniform(-0.45, 0.45)) * pitch) % N
            d = rng.uniform(0.4, 1.0)
            (imp_big if rng.random() < 0.25 else imp_small)[y, x] += d
    return periodic_gauss(imp_small, 0.035 / MM_PER_PX) * 12 + periodic_gauss(imp_big, 0.055 / MM_PER_PX) * 22


def furrows(cell_mm, stretch, width_mm):
    """grooves along the edges of a wrapped Voronoi network (distance to the 2nd nearest - nearest seed)"""
    cell = cell_mm / MM_PER_PX
    k = int((N / cell) ** 2)
    seeds = rng.uniform(0, N, size=(k, 2))
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32)
    d1 = np.full((N, N), 1e9, np.float32); d2 = np.full((N, N), 1e9, np.float32)
    for sx, sy in seeds:
        dx = np.abs(xx - sx); dx = np.minimum(dx, N - dx)
        dy = np.abs(yy - sy); dy = np.minimum(dy, N - dy)
        d = np.sqrt((dx * stretch) ** 2 + (dy / stretch) ** 2)
        m = d < d1
        d2 = np.where(m, d1, np.minimum(d2, d)); d1 = np.where(m, d, d1)
    w = width_mm / MM_PER_PX
    return np.exp(-((d2 - d1) / w) ** 2)


def main():
    h = np.zeros((N, N))
    p = pores()
    h -= p / max(p.max(), 1e-9) * 1.0
    f1 = furrows(0.85, 1.25, 0.05)                # primary network, slightly elongated
    f2 = furrows(0.45, 1.0, 0.03)                 # secondary fine network
    h -= 0.45 * f1 + 0.18 * f2
    noise = periodic_gauss(rng.normal(size=(N, N)), 0.02 / MM_PER_PX)
    h += 0.10 * noise / noise.std()
    h -= h.mean()
    # tangent-space normal from the height field (periodic differences)
    gx = (np.roll(h, -1, 1) - np.roll(h, 1, 1)) * 0.5
    gy = (np.roll(h, -1, 0) - np.roll(h, 1, 0)) * 0.5
    k = 1.6                                       # relief strength (the shader scales it again by poreStrength)
    n = np.stack([-gx * k, -gy * k, np.ones_like(h)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    cav = np.clip(1.0 + 0.55 * np.minimum(h, 0) / abs(h.min()), 0.62, 1.0)   # pits and furrows hold less light
    rgba = np.concatenate([(n * 0.5 + 0.5) * 255, cav[..., None] * 255], -1)
    if os.path.exists(OUT) and not os.path.exists(OUT.replace(".png", "_v1.png")):
        shutil.copy2(OUT, OUT.replace(".png", "_v1.png"))
    Image.fromarray(np.clip(np.round(rgba), 0, 255).astype(np.uint8), "RGBA").save(OUT)
    print("wrote", OUT, "normal xy std", float(n[..., :2].std()), "cavity min", float(cav.min()))


if __name__ == "__main__":
    main()
