#!/usr/bin/env python3
"""Hair tone of a rendered editor capture: mean luminance and redness of the hair pixels.

usage: hair_tone.py <capture.png> [--json] [--debug out.png]
prints: "<luminance> <redness>"   (0..255 sRGB units)

Used by the agent end-to-end test B to verify that a pigment edit changed the RENDERED hair, not only the stored value.

Method (deterministic, no model):
  * backdrop: the median colour of the viewport border away from the UI chrome; a pixel is "figure" when it differs from
    the backdrop by more than 28 (max channel distance) or its chroma (R - B) differs by more than 8. The editor's dark vignette backdrop is low-contrast, the
    character is not.
  * head: the figure's top-most rows in the central 70 % of the width (the left tool strip, top toolbar and the
    orientation gizmo are outside it). The head blob ends where the silhouette first grows wider than 1.9 x the width of
    its upper part (the shoulders).
  * hair band: the top 15 % of the head blob. In a front or three-quarter view that band is hair above the hairline; a bald
    head yields skin, which the caller sees as a high luminance / low redness.
  * input: a capture in which the backdrop surrounds the head (the editor's full / body views). A face close-up that the
    head fills edge to edge has no backdrop to separate the figure from and is reported as such (error, exit 1).
  * luminance: Rec. 709 luma of the band's figure pixels; redness: mean of max(0, R - (G + B) / 2) over the same pixels.
    Auburn hair reads ~40-80, dark brown ~5-15, so a pigment change from auburn to dark brown drops redness by > 40 %.
"""
import argparse
import json
import sys

import numpy as np
from PIL import Image


def analyse(path, debug=None):
    img = np.asarray(Image.open(path).convert("RGB")).astype(np.float32)
    h, w, _ = img.shape
    x0, x1 = int(w * 0.15), int(w * 0.85)
    y_top = int(h * 0.07)   # below the viewport toolbar
    border = np.concatenate([img[y_top:, x0:x0 + 6].reshape(-1, 3), img[y_top:, x1 - 6:x1].reshape(-1, 3),
                             img[h - 6:h, x0:x1].reshape(-1, 3)])
    bg = np.median(border, axis=0)
    region = img[y_top:, x0:x1]
    # figure: brighter / darker than the backdrop by > 28 in some channel, OR a different chroma. The editor backdrop is
    # a dark blue-grey (R - B about -11); dark-brown / black hair is about as dark but neutral or warm, so brightness
    # alone missed it and the "hair band" fell on the forehead (agent e2e B after the dark-brown fix). The vignette
    # changes R - B by only ~2 across the frame.
    chroma = np.abs((region[..., 0] - region[..., 2]) - (bg[0] - bg[2]))
    fig = (np.max(np.abs(region - bg), axis=2) > 28.0) | (chroma > 8.0)
    rows = np.where(fig.sum(axis=1) >= 3)[0]
    if fig[:6].mean() > 0.5 or fig[:, :6].mean() > 0.5:
        return {"error": "the figure fills the frame (no backdrop around the head)", "luminance": 0.0, "redness": 0.0, "pixels": 0}
    if rows.size == 0:
        return {"error": "no figure found", "luminance": 0.0, "redness": 0.0, "pixels": 0}
    widths = fig.sum(axis=1)
    top = int(rows[0])
    # upper head width: median over the first rows of the silhouette (grows from the crown down)
    probe = widths[top:top + max(8, int(0.04 * h))]
    upper = float(np.max(probe)) if probe.size else 1.0
    end = top
    for y in range(top, fig.shape[0]):
        if widths[y] > 1.9 * max(upper, 1.0) and y - top > 12:
            break
        upper = max(upper, float(widths[y])) if y - top < int(0.06 * h) else upper
        end = y
    head_h = max(1, end - top + 1)
    band = slice(top, top + max(4, int(round(0.15 * head_h))))
    m = fig[band]
    px = region[band][m]
    if px.size == 0:
        return {"error": "empty hair band", "luminance": 0.0, "redness": 0.0, "pixels": 0}
    lum = float(np.mean(0.2126 * px[:, 0] + 0.7152 * px[:, 1] + 0.0722 * px[:, 2]))
    red = float(np.mean(np.maximum(0.0, px[:, 0] - 0.5 * (px[:, 1] + px[:, 2]))))
    out = {"luminance": round(lum, 2), "redness": round(red, 2), "pixels": int(px.shape[0]),
           "head_rows": [int(top + y_top), int(end + y_top)], "band_rows": [int(band.start + y_top), int(band.stop + y_top)],
           "backdrop_rgb": [round(float(c), 1) for c in bg]}
    if debug:
        vis = img.copy().astype(np.uint8)
        sub = vis[y_top:, x0:x1]
        sel = np.zeros(fig.shape, bool)
        sel[band] = m
        sub[sel] = [0, 255, 0]
        Image.fromarray(vis).save(debug)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("capture")
    ap.add_argument("--json", action="store_true", help="print the full measurement as JSON")
    ap.add_argument("--debug", help="write a copy of the capture with the measured hair pixels in green")
    a = ap.parse_args()
    r = analyse(a.capture, a.debug)
    if a.json:
        print(json.dumps(r))
    else:
        print(f"{r['luminance']:.2f} {r['redness']:.2f}")
    return 1 if "error" in r else 0


if __name__ == "__main__":
    sys.exit(main())
