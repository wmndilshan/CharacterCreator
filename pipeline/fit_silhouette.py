"""Head-outline (silhouette) targets for the photo fit: the skull above the brows, per view.

The 68 face landmarks say nothing about the cranium, so a landmark-only fit keeps FLAME's mean skull: on a bald
subject the model head can sit several centimetres outside the real one. Here the photo's head outline (BiSeNet
face + hair labels) is sampled along rays from a centre (front: between the ears; profile: the tragus). Each ray
becomes one target radius. Where the outline pixel is skin, the model's outline must meet it; where it is hair, the
skull is hidden and the model only has to stay inside it (one-sided).

The model side uses fixed correspondences (ICP style): for the current geometry, the vertex that reaches furthest along
each ray (within a thin wedge) is picked once per outer iteration, so the inner least-squares sees a smooth problem.
"""
from __future__ import annotations

import numpy as np
from scipy import ndimage

# BiSeNet (CelebAMask-HQ) labels, kept in step with photo_points.py
SKIN, LBROW, RBROW, LEYE, REYE, GLASS, LEAR, REAR, EARRING, NOSE, MOUTH, ULIP, LLIP, NECK, NECKL, CLOTH, HAIR, HAT = range(1, 19)
FACE = [SKIN, LBROW, RBROW, LEYE, REYE, NOSE, MOUTH, ULIP, LLIP]


def head_mask(lab: np.ndarray, seed_xy) -> np.ndarray:
    """face + hair + hat, the connected part that holds the seed (drops stray hair strands, other blobs)"""
    m = np.isin(lab, FACE + [HAIR, HAT])
    cc, n = ndimage.label(m)
    if n == 0:
        return m
    x, y = int(round(seed_xy[0])), int(round(seed_xy[1]))
    k = cc[min(max(y, 0), m.shape[0] - 1), min(max(x, 0), m.shape[1] - 1)]
    if k == 0:
        k = 1 + int(np.argmax(ndimage.sum(m, cc, range(1, n + 1))))
    return cc == k


def outline_targets(lab: np.ndarray, centre, angles_deg, toward_face: float, y_max: float, r_max: float,
                    view: str, parse_box=None) -> list[dict]:
    """rays from centre; angle 0 = straight up, negative = toward the face (toward_face = +1 image right, -1 left,
    0 for the front view where angles sweep left (-) to right (+)). Keeps rays whose outline lies above y_max.
    parse_box [x0, y0, side]: the region BiSeNet actually labelled; an outline on its border is a crop, not the head."""
    m = head_mask(lab, centre)
    H, W = m.shape
    c = np.asarray(centre, dtype=np.float64)
    out = []
    for a in angles_deg:
        t = np.radians(a)
        if toward_face == 0:
            d = np.array([np.sin(t), -np.cos(t)])
        else:
            d = np.array([-toward_face * np.sin(t), -np.cos(t)])
        rr = np.arange(0.0, r_max, 1.0)
        xy = c[None] + rr[:, None] * d[None]
        inb = (xy[:, 0] >= 0) & (xy[:, 0] < W - 1) & (xy[:, 1] >= 0) & (xy[:, 1] < H - 1)
        if not inb.all():
            stop = int(np.argmin(inb))
            xy, rr = xy[:stop], rr[:stop]
        if len(rr) < 3:
            continue
        xi = xy.astype(int)
        hit = m[xi[:, 1], xi[:, 0]]
        if not hit.any():
            continue
        ip = int(np.nonzero(hit)[0][-1])
        if ip >= len(rr) - 2:          # the head runs off the frame on this ray: no outline to score
            continue
        if xy[ip, 1] > y_max:
            continue
        if parse_box is not None:
            bx0, by0, bs = parse_box
            px_, py_ = xy[ip]
            if min(px_ - bx0, bx0 + bs - 1 - px_, py_ - by0, by0 + bs - 1 - py_) < 4:
                continue
        k = max(ip - 3, 0)
        hair = int(lab[xi[k, 1], xi[k, 0]]) in (HAIR, HAT)
        out.append({"view": view, "angle": float(a), "d": d, "r": float(rr[ip]), "hair": bool(hair), "xy": xy[ip].copy()})
    return out


def ray_vertices(P2: np.ndarray, cand: np.ndarray, centre, rays: list[dict], wedge_px: float) -> np.ndarray:
    """per ray, the candidate vertex (index into the full vertex array) reaching furthest along the ray"""
    c = np.asarray(centre, dtype=np.float64)
    Q = P2[cand] - c[None]
    idx = np.full(len(rays), -1, dtype=np.int64)
    for i, ry in enumerate(rays):
        d = ry["d"]
        along = Q @ d
        perp = np.abs(Q[:, 0] * d[1] - Q[:, 1] * d[0])
        ok = (perp < wedge_px) & (along > 0)
        if not ok.any():
            continue
        j = np.nonzero(ok)[0][np.argmax(along[ok])]
        idx[i] = cand[j]
    return idx


def ray_residuals(P2_sel: np.ndarray, centre, rays: list[dict], weight: float) -> np.ndarray:
    """P2_sel: projected corresponded vertices (one per ray). Skin rays: two-sided; hair rays: model outside only."""
    c = np.asarray(centre, dtype=np.float64)
    out = np.zeros(len(rays))
    for i, ry in enumerate(rays):
        e = float((P2_sel[i] - c) @ ry["d"]) - ry["r"]
        out[i] = weight * (max(e, 0.0) if ry["hair"] else e)
    return out


def face_edge_targets(lab: np.ndarray, y0: float, y1: float, step: int = 6) -> list[dict]:
    """front view: the face's left / right skin edge per sampled row between y0 (eye line) and y1 (above the chin).
    Rows where the outside neighbour is hair or an ear are skipped (the edge there is an occluder, not the face)."""
    face = np.isin(lab, FACE)
    H, W = face.shape
    occl = (HAIR, LEAR, REAR, HAT, EARRING)
    out = []
    for y in range(int(max(y0, 0)), int(min(y1, H)), step):
        xs = np.nonzero(face[y])[0]
        if xs.size < 10:
            continue
        for side, x in (("l", xs[0]), ("r", xs[-1])):
            xo = x - 4 if side == "l" else x + 4
            if 0 <= xo < W and int(lab[y, xo]) in occl:
                continue
            out.append({"y": float(y), "side": side, "x": float(x)})
    return out


def face_edge_vertices(P2: np.ndarray, cand: np.ndarray, targets: list[dict], band: float) -> np.ndarray:
    """per target row, the candidate vertex furthest out on that side within +-band px of the row"""
    idx = np.full(len(targets), -1, dtype=np.int64)
    Q = P2[cand]
    for i, t in enumerate(targets):
        ok = np.abs(Q[:, 1] - t["y"]) < band
        if not ok.any():
            continue
        j = np.nonzero(ok)[0]
        idx[i] = cand[j[np.argmin(Q[j, 0])] if t["side"] == "l" else j[np.argmax(Q[j, 0])]]
    return idx


def is_profile(lab: np.ndarray, min_ratio: float = 0.25) -> bool:
    """a true profile shows one eye; a three-quarter view shows two separate eye regions (the far one foreshortened).
    Counted as blobs of either eye class: BiSeNet often splits one profile eye between its left / right labels. The
    profile model (midline silhouette, orthographic side camera) is wrong for a three-quarter view."""
    cc, n = ndimage.label(np.isin(lab, (LEYE, REYE)), structure=np.ones((3, 3)))
    if n < 2:
        return True
    a = np.sort(ndimage.sum(np.ones_like(cc), cc, range(1, n + 1)))[::-1]
    return a[1] < min_ratio * a[0]
