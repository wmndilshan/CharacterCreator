#!/usr/bin/env python3
"""The muscle map of Edit Facial: a clay render of the neutral head (the generic mean face, never a subject) with its wire,
and one soft mask per muscle, placed from the head's 68 landmarks. Same renderer as gen_param_icons.py.
-> assets/ui/face_map/clay.png, zones.png (index = muscle id + 1), z<id>.png   (local, like param_icons; the editor draws
a plain map without them)"""
import json
import os

import cv2
import numpy as np

import gen_param_icons as g

OUT = os.path.join(g.ROOT, "assets/ui/face_map")
SIZE = (480, 560)      # w, h
# image-left landmarks belong to the character's right side: L muscles use the right-hand ones
MIRROR = {**{i: 16 - i for i in range(17)}, **{17 + i: 26 - i for i in range(10)}, 27: 27, 28: 28, 29: 29, 30: 30, 31: 35, 32: 34, 33: 33, 34: 32, 35: 31,
          36: 45, 37: 44, 38: 43, 39: 42, 40: 47, 41: 46, 42: 39, 43: 38, 44: 37, 45: 36, 46: 41, 47: 40, 48: 54, 49: 53, 50: 52, 51: 51, 52: 50, 53: 49,
          60: 64, 61: 63, 62: 62, 63: 61, 64: 60, 65: 67, 66: 66, 67: 65, 54: 48, 55: 59, 56: 58, 57: 57, 58: 56, 59: 55}
# id: (name, ring of (landmark, dx, dy)), offsets in eye distances, x away from the nose on the side of the landmark. Side muscles are given for R
RING = {
    0: ("Inner brow", [(21, .05, -.02), (20, .0, -.12), (20, .0, -.42), (27, .0, -.62)]),
    2: ("Outer brow (R)", [(20, .02, -.10), (19, .0, -.08), (17, .08, .02), (17, .06, -.30), (19, .0, -.40), (20, .02, -.42)]),
    4: ("Upper lid (R)", [(36, .07, .0), (37, .02, -.02), (38, .0, -.02), (39, -.04, -.01), (39, .02, -.17), (38, .0, -.20), (37, .02, -.19), (36, .10, -.12)]),
    6: ("Cheek raiser (R)", [(41, .10, .20), (40, .02, .20), (31, .20, -.18), (31, .32, .02), (2, -.18, .02), (1, -.12, -.06)]),
    7: ("Nose", [(27, .13, .06), (27, .14, .24), (30, .20, -.02), (31, .11, .03), (33, .0, .07)]),
    8: ("Upper lip", [(33, .0, .09), (31, .07, .10), (49, .10, -.07), (49, .05, .02), (61, .0, -.015), (62, .0, -.015)]),
    10: ("Mouth corner (R)", [(48, -.06, .0), (49, .06, -.02), (49, .16, -.16), (48, .24, -.08), (48, .24, .08), (59, .16, .10), (48, -.04, .05)]),
    11: ("Lower lip", [(66, .0, .02), (67, .0, .02), (59, .06, -.03), (59, .04, .06), (58, .02, .08), (57, .0, .08)]),
    12: ("Jaw", [(3, -.06, .10), (4, -.05, .02), (5, -.04, -.03), (6, .0, -.05), (6, .08, -.20), (5, -.10, -.24), (4, -.22, -.16), (3, -.20, .05)]),
    13: ("Brow squeeze", [(27, .13, -.02), (21, -.02, .05), (21, .04, -.02), (27, .0, -.20)]),
    15: ("Lower lid (R)", [(36, .07, .02), (41, .02, .03), (40, .0, .03), (39, -.04, .02), (39, .02, .12), (40, .0, .17), (41, .03, .17), (36, .10, .10)]),
    17: ("Cheek puff (R)", [(31, .36, .07), (48, .28, -.06), (48, .28, .16), (4, -.16, -.20), (3, -.12, -.02), (2, -.16, .08)]),
    18: ("Chin", [(58, .10, .14), (57, .0, .13), (8, .0, -.05), (7, .06, -.08), (59, .10, .16)]),
}


def main():
    os.makedirs(OUT, exist_ok=True)
    V, F = g.load_obj(g.HEAD)
    reg = json.load(open(g.REG))
    vr, names = np.array(reg["vertex_region"]), reg["names"]
    hide = [names.index(n) for n in ("Hair cap", "Hair tie", "Mouth interior", "Eyelashes")]
    ok = ~np.isin(np.r_[vr, np.full(max(0, len(V) - len(vr)), 0)][F], hide).any(1)
    fn = np.cross(V[F[:, 1]] - V[F[:, 0]], V[F[:, 2]] - V[F[:, 0]])
    vn = np.zeros_like(V)
    for k in range(3):
        np.add.at(vn, F[:, k], fn)
    vn /= np.linalg.norm(vn, axis=1, keepdims=True) + 1e-12
    LT, LB = np.array(reg["landmarks68"]["tri"]), np.array(reg["landmarks68"]["bary"])
    LM = (V[LT] * LB[..., None]).sum(1)
    eyepos = np.array([LM[27, 0], LM[30, 1] + 0.004, LM[27, 2] + 1.0])
    target = eyepos - np.array([0, 0, 1.0])
    rd = g.render(V, F, ok, eyepos, target, 15.0, vn)
    lum, hit = g.shade(rd)
    f = 0.5 * g.R / np.tan(np.radians(7.5))
    P = np.stack([g.R / 2 + f * (LM[:, 0] - eyepos[0]) / (eyepos[2] - LM[:, 2]), g.R / 2 - f * (LM[:, 1] - eyepos[1]) / (eyepos[2] - LM[:, 2])], 1)
    iod = np.linalg.norm(P[36:42].mean(0) - P[42:48].mean(0))
    eye = np.isin(vr[F[np.maximum(rd["tid"], 0)]], [names.index("Eyeball")]).any(-1) & hit
    # wire: triangle edges, from the smallest barycentric weight against its screen-space slope
    b = rd["bary"].min(-1)
    big = np.zeros((g.R, g.R), np.uint8)
    for t in np.unique(rd["tid"][hit]):
        if not np.isin(vr[F[t]], [names.index(x) for x in ("Eyeball", "Ear", "Nostril sill")]).any():
            cv2.polylines(big, [np.round(np.stack([rd["sx"][F[t]], rd["sy"][F[t]]], 1) * 16).astype(np.int32)], True, 255, 1, cv2.LINE_AA, 4)
    wire = big / 255.0 * hit
    grey = np.clip(lum, 0, 1.2) * 0.62 + 0.06
    grey = np.where(eye, grey * 0.55, grey)
    grey = grey * (1 - 0.16 * wire)
    zones, masks = np.zeros((g.R, g.R), np.uint8), {}
    rings = {}
    for i, (name, ring) in RING.items():
        side = name.endswith("(R)")
        pts = [(P[l] + iod * np.array([-dx, dy])) for l, dx, dy in ring]
        mir = [(P[MIRROR[l]] + iod * np.array([dx, dy])) for l, dx, dy in ring]
        if side:
            rings[i], rings[i - 1] = [pts], [mir]
        else:
            rings[i] = [pts, mir] if i == 12 else [pts + mir[::-1]]
    for i, polys in rings.items():
        m = np.zeros((g.R, g.R), np.uint8)
        for q in polys:
            cv2.fillPoly(m, [np.round(np.array(q)).astype(np.int32)], 255)
        m = cv2.GaussianBlur(m.astype(np.float32) / 255, (0, 0), iod * 0.030) * hit
        masks[i] = m
    order = np.stack([masks[i] for i in sorted(masks)])
    best = order.argmax(0)
    x0, y0 = int(P[27, 0] - 0), 0
    ys, xs = np.nonzero(hit)
    h = int((P[8, 1] - P[27, 1]) * 2.35)
    w = int(h * SIZE[0] / SIZE[1])
    cx, cy = int(P[27, 0]), int(0.47 * P[27, 1] + 0.53 * P[30, 1] - h * 0.02)
    crop = (slice(max(0, cy - h // 2), cy + h // 2), slice(max(0, cx - w // 2), cx + w // 2))
    put = lambda a, f: cv2.resize(a[crop], SIZE, interpolation=f)
    fade = cv2.GaussianBlur(hit.astype(np.float32), (0, 0), 1.0)
    table = []
    for k, i in enumerate(sorted(masks)):
        m = np.where(best == k, np.clip((order[k] - 0.42) / 0.16, 0, 1), 0) * (~eye if i not in (3, 4) else 1)
        m = cv2.GaussianBlur(m.astype(np.float32), (0, 0), 1.2)
        zones[m > 0.5] = i + 1
        edge = np.clip(cv2.GaussianBlur((m > 0.5).astype(np.float32), (0, 0), 1.3) * (1 - (m > 0.5)) * 2.2, 0, 1)
        grey = grey * (1 - 0.30 * edge) * (1 + 0.10 * m)
        a = put(m, cv2.INTER_AREA)
        cv2.imwrite(f"{OUT}/z{i:02d}.png", np.dstack([np.full(a.shape + (3,), 255, np.uint8), (a * 255).astype(np.uint8)]))
        yy, xx = np.nonzero(a > 0.5)
        table.append((i, xx.mean() / SIZE[0], yy.mean() / SIZE[1], xx.std() * 2 / SIZE[0], yy.std() * 2 / SIZE[1]))
    rgb = put(np.dstack([grey * 1.02, grey, grey * 0.99]).astype(np.float32), cv2.INTER_AREA)
    a = put(fade, cv2.INTER_AREA)
    a[-60:] *= np.linspace(1, 0, 60)[:, None]
    cv2.imwrite(f"{OUT}/clay.png", np.dstack([np.clip(rgb * 255, 0, 255), a * 255]).astype(np.uint8))
    cv2.imwrite(f"{OUT}/zones.png", put(zones, cv2.INTER_NEAREST))
    for t in table:
        print("{%d, %.3ff, %.3ff, %.3ff, %.3ff}," % t)


if __name__ == "__main__":
    main()
