#!/usr/bin/env python3
"""Refit the perceptual melanin curve in core/include/fbhair/Melanin.hpp.

The hair shaders turn absorption into colour with a single exp(-sigma * 1.6) albedo. With the physical spectra
(d'Eon et al. 2011) that over-absorbs blue as concentration rises, so there is no neutral brown. This fits, per colour
channel, sigma' = scale * (eu * EU)**power + q * pheo * PHEO (q = 0 for red, so pheomelanin keeps its red) so that the editor's named shades (ui_kit.inl kShades) reach typical sRGB hair
colours, and prints the constants plus each shade's rendered colour before and after.

    python tools/melanin_fit.py
"""
import numpy as np

EU = np.array([0.419, 0.697, 1.37])
PHEO = np.array([0.187, 0.4, 1.05])
PATH = 1.6
# name: (eumelanin, pheomelanin, target sRGB)
SHADES = {
    "Black": (11.0, 0.4, (30, 25, 22)),
    "Dark brown": (8.0, 0.5, (58, 40, 28)),
    "Brown": (5.0, 0.6, (100, 70, 48)),
    "Light brown": (2.8, 0.7, (140, 100, 66)),
    "Dark blonde": (1.6, 0.8, (178, 138, 92)),
    "Blonde": (0.7, 0.6, (218, 188, 138)),
    "Platinum": (0.25, 0.15, (235, 226, 206)),
    "Auburn": (4.0, 2.2, (128, 58, 34)),
}


def to_lin(c):
    c = np.asarray(c, float) / 255.0
    return ((c + 0.055) / 1.055) ** 2.4


def to_srgb(lin):
    lin = np.clip(lin, 0.0, 1.0)
    return tuple(int(v) for v in np.clip(np.round(255 * (1.055 * lin ** (1 / 2.4) - 0.055)), 0, 255))


def main():
    eu = np.array([e for e, _, _ in SHADES.values()])
    ph = np.array([p for _, p, _ in SHADES.values()])
    want = np.array([-np.log(to_lin(c)) / PATH for *_, c in SHADES.values()])
    fit = []
    for ch in range(3):
        best = None
        for pw in np.linspace(0.4, 1.2, 161):
            cols = [(eu * EU[ch]) ** pw] + ([ph * PHEO[ch]] if ch else [])
            x, *_ = np.linalg.lstsq(np.vstack(cols).T, want[:, ch], rcond=None)
            s, q = x[0], (x[1] if ch else 0.0)
            err = np.sum((s * (eu * EU[ch]) ** pw + q * ph * PHEO[ch] - want[:, ch]) ** 2)
            if best is None or err < best[0]:
                best = (err, pw, s, q)
        fit.append(best[1:])
        print(f"channel {'RGB'[ch]}: scale {best[2]:.3f} power {best[1]:.3f} pheo {best[3]:.3f}")
    for name, (e, p, c) in SHADES.items():
        raw = e * EU + p * PHEO
        sig = np.array([s * (e * EU[k]) ** pw + q * p * PHEO[k] for k, (pw, s, q) in enumerate(fit)])
        print(f"{name:12s} target {tuple(c)}  before {(to_srgb(np.exp(-raw * PATH)))}  after {(to_srgb(np.exp(-sig * PATH)))}")


if __name__ == "__main__":
    main()
