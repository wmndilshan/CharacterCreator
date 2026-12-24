"""Photo-calibrated eye albedo (iris + sclera) in the native eye UV layout (iris radius 0.25, centre 0.5).

Colour: the median radial iris profile measured on the subject's photos (iris_profile.json, lid-covered and
specular pixels excluded), expressed relative to the adjacent sclera so the photo's lid shadow cancels.
Structure: stochastic stroma (radial fibres + crypts + collarette), no photo pixels are copied.
Absolute gains (iris_gain, sclera_albedo) are closed-loop tuned against likeness_mp appearance metrics.

usage: eye_texture.py <profile.json> <out.png> [sclera_albedo=0.78] [iris_gain=1.0] [pupil_r=0.30] [seed=3]
"""
import json
import sys

import cv2
import numpy as np
from scipy.ndimage import gaussian_filter, map_coordinates


def main():
    prof = json.loads(open(sys.argv[1]).read())
    out = sys.argv[2]
    sclera_a = float(sys.argv[3]) if len(sys.argv) > 3 else 0.78
    iris_gain = float(sys.argv[4]) if len(sys.argv) > 4 else 1.0
    pupil_r = float(sys.argv[5]) if len(sys.argv) > 5 else 0.30
    rng = np.random.default_rng(int(sys.argv[6]) if len(sys.argv) > 6 else 3)
    N = 1024
    R_IRIS = 0.25

    bins = np.asarray(prof["bins"])
    bgr = np.asarray(prof["bgr"], float)
    centers = 0.5 * (bins[1:] + bins[:-1])
    sclera_obs = bgr[centers > 1.0].mean(0)
    rel = bgr / sclera_obs[None]                  # iris colour relative to (shadowed) sclera

    yy, xx = np.mgrid[0:N, 0:N]
    u = (xx + 0.5) / N - 0.5
    v = (yy + 0.5) / N - 0.5
    r = np.hypot(u, v) / R_IRIS                    # 1.0 at the limbus
    th = np.arctan2(v, u)

    sclera = np.array([0.80, 0.84, 0.90]) * sclera_a / 0.84     # BGR, faintly warm
    # radial iris colour from the photo profile (interior bins only; pupil handled separately)
    iris_c = np.stack([np.interp(r, centers[centers < 1.0], rel[centers < 1.0, k]) for k in range(3)], -1)
    # photo sclera reference is lid-shadowed (bluish fill light); re-warm to the measured iris hue
    iris_c = iris_c * sclera[None, None] * iris_gain * np.array([0.90, 0.965, 1.10])
    if "photo_lift" in prof:      # the face skin keeps the photo's own colours: so does the iris (blue eyes stay blue)
        iris_c = np.stack([np.interp(r, centers[centers < 0.85], bgr[centers < 0.85, k]) for k in range(3)], -1) * float(prof["photo_lift"])

    # stroma: angular fibres (multi-frequency), radial streaks, crypts, collarette
    a = np.zeros((N, N))
    for f, amp in ((48, 0.5), (96, 0.3), (180, 0.2)):
        ph = rng.uniform(0, 2 * np.pi, 8)
        a += amp * np.sin(f * th + 3.0 * np.sin(2 * th + ph[0]) + ph[1] + 4 * r)
    fib = gaussian_filter(rng.normal(size=(N, N)), 1.2)
    # anisotropic: smear noise radially by sampling along r
    rr = np.clip(r, 0, 1.2)
    polar = gaussian_filter(rng.normal(size=(720, 256)), (0.8, 6.0))
    fib_r = map_coordinates(polar, [((th + np.pi) / (2 * np.pi) * 719), rr / 1.2 * 255], order=1, mode="wrap")
    crypt = gaussian_filter((rng.random((N, N)) > 0.9985).astype(float), 4.0)
    crypt = crypt / max(crypt.max(), 1e-6)
    collarette = np.exp(-((r - 0.50) / 0.06) ** 2)
    tex = 1.0 + 0.06 * a / 1.0 + 0.10 * fib_r / max(fib_r.std(), 1e-6) * 0.5 + 0.04 * fib / max(fib.std(), 1e-6) \
        - 0.18 * crypt + 0.10 * collarette
    iris = iris_c * tex[..., None]
    # warm the collarette slightly (hazel), darken the limbal ring
    iris *= (1 + 0.10 * collarette[..., None] * np.array([-0.4, 0.1, 0.4]))
    limb = np.exp(-((r - 0.97) / 0.07) ** 2)
    iris *= (1 - 0.30 * limb)[..., None]

    # pupil (soft edge, slightly irregular)
    pr = pupil_r * (1 + 0.015 * np.sin(7 * th + 1.3))
    pupil_m = 1 - np.clip((r - pr) / 0.035, 0, 1)
    pupil = np.array([0.035, 0.035, 0.04])

    # sclera: faint conjunctival vessels near the periphery (thin, low contrast), slight yellowing outward
    sc = np.ones((N, N, 3)) * sclera
    periph = np.clip((r - 1.3) / 0.6, 0, 1)
    sc *= (1 - 0.10 * periph[..., None] * np.array([0.6, 0.3, 0.0]))
    ves = np.zeros((N, N))
    for _ in range(26):
        t0 = rng.uniform(-np.pi, np.pi)
        rad = np.linspace(rng.uniform(1.9, 2.1), rng.uniform(1.15, 1.5), 60)
        ang = t0 + np.cumsum(rng.normal(0, 0.03, 60))
        px = (0.5 + rad * R_IRIS * np.cos(ang)) * N
        py = (0.5 + rad * R_IRIS * np.sin(ang)) * N
        pts = np.stack([px, py], 1).astype(np.int32)
        cv2.polylines(ves, [pts], False, rng.uniform(0.4, 1.0), 1, cv2.LINE_AA)
    ves = gaussian_filter(ves, 0.7) * periph
    sc = sc * (1 - 0.18 * ves[..., None] * np.array([1.0, 0.85, 0.2]))

    iris_m = 1 - np.clip((r - 1.0) / 0.05, 0, 1)
    col = sc * (1 - iris_m[..., None]) + (iris * (1 - pupil_m[..., None]) + pupil * pupil_m[..., None]) * iris_m[..., None]
    cv2.imwrite(out, np.clip(col * 255, 0, 255).astype(np.uint8))
    print("iris mid BGR", (col[(r > 0.5) & (r < 0.75)].mean(0) * 255).round(1), "sclera BGR", (sclera * 255).round(1))


if __name__ == "__main__":
    main()
