"""Fit the visible upper groom in a fixed, frontal camera using native strand renders.

Measurements use a canthus-aligned frame in interocular distances (IOD). The
outside of the head bounds the hairstyle, but only hair pixels supply a target.
The inner boundary is the visible fringe, not an observation of follicles.
"""
import cv2
import numpy as np
from scipy.optimize import least_squares

# Register once per camera. Re-detecting landmarks after each edit lets a
# different fringe change the coordinate system that scores the edit.
RES = 200
ORIGIN = (240, 360)


def frame(points):
    a, b = points[[33, 263], :2]
    v = b - a
    if not np.isfinite(v).all() or v[0] < 60:
        raise ValueError("Insufficient frontal eye span")
    linear = RES * np.array([v, [-v[1], v[0]]]) / (v @ v)
    return np.column_stack((linear, ORIGIN - linear @ ((a + b) / 2)))


def measure(labels, transform):
    """Sample the crown, temples and fringe. NaN means censored or occluded."""
    lab = cv2.warpAffine(labels, transform, (480, 380), flags=cv2.INTER_NEAREST, borderValue=255)
    hair = cv2.medianBlur((lab == 17).astype(np.uint8), 5)
    # Drop detached speckles. Keep both sides even when a visible part
    # separates them at the top of the image.
    _, ids, stats, _ = cv2.connectedComponentsWithStats(hair)
    hair = (ids > 0) & (stats[ids, cv2.CC_STAT_AREA] >= RES)
    invalid = lab == 255
    x, y = ORIGIN

    def edge(row, blocked):
        hits = np.flatnonzero(row)
        if not len(hits) or hits[-1] == len(row) - 1 or blocked[hits[-1] + 1]:
            return np.nan
        return (hits[-1] + 1) / RES

    crown, fringe, left, right = [], [], [], []
    for i in range(x - 120, x + 121, 6):
        col = hair[:y, i]
        crown.append(edge(col[::-1], invalid[:y, i][::-1]))
        if abs(i - x) <= 96:
            hits = np.flatnonzero(col)
            # Only trust the lower edge against visible forehead skin.
            j = hits[-1] + 1 if len(hits) else y
            fringe.append((y - j) / RES if j < y and np.count_nonzero(lab[j:j+5, i] == 1) >= 3 else np.nan)
    for j in range(y - 132, y - 11, 6):
        left.append(edge(hair[j, :x][::-1], invalid[j, :x][::-1]))
        right.append(edge(hair[j, x:], invalid[j, x:]))
    return {k: np.asarray(v) for k, v in
            (("crown", crown), ("hairline", fringe), ("image_left", left), ("image_right", right))}


CONTROLS = ("hairlineOffsetMm", "lengthTopCm", "lengthSideCm", "crownVolume", "sideVolume")


def serialise(curves):
    return {k: [float(t) if np.isfinite(t) else None for t in v] for k, v in curves.items()}


def fit(start, observe, target, budget):
    """Bounded finite-difference fit. Every accepted vector is rendered in full."""
    # Native editor units. A single frontal view cannot determine nape,
    # back length or curl. Do not change them to compensate for volume.
    controls = {
        "hairlineOffsetMm": (-12., 12., 5.),
        "lengthTopCm": (.5, 65., .35 * start["lengthTopCm"]),
        "lengthSideCm": (.5, 65., .35 * start["lengthSideCm"]),
        "crownVolume": (0., 2., .4),
        "sideVolume": (0., 2., .4),
    }
    keys = list(controls)
    base = np.array([start[k] for k in keys], float)
    lo, hi, step = np.array(list(controls.values())).T
    history = []
    baseline = observe(dict(zip(keys, base.tolist())))
    groups = {}
    for name, ref in target.items():
        valid = np.isfinite(ref) & np.isfinite(baseline[name])
        if valid.sum() >= len(ref) / 2:
            groups[name] = valid
    if 'crown' not in groups or 'hairline' not in groups:
        raise ValueError("Need an uncropped crown and visible frontal hairline")

    def residual(measured):
        blocks = []
        for name, valid in groups.items():
            diff = (measured[name] - target[name])[valid]
            # A missing contour cannot earn a better score by dropping terms.
            if not np.isfinite(diff).all():
                return None
            blocks.append(diff / np.sqrt(len(diff)))
        return np.concatenate(blocks)

    def record(x, measured):
        r = residual(measured)
        score = None if r is None else float(np.linalg.norm(r) / np.sqrt(len(groups)))
        history.append(dict(fields=dict(zip(keys, x.tolist())), rms_iod=score,
                            curves=serialise(measured)))
        return r

    r0 = record(base, baseline)
    design, columns = [], []
    # Increasing a length/volume normally pushes its boundary out.
    # Start on the side indicated by the signed boundary residual.
    def bias(names):
        return np.mean([np.mean((target[k] - baseline[k])[groups[k]]) for k in names if k in groups] or [0.])

    top = bias(['crown'])
    side = bias(['image_left', 'image_right'])
    for i, error in enumerate([bias(['hairline']), top, side, top, side]):
        if len(history) >= budget - 1:
            break
        if i in (2, 4) and not any(k in groups for k in ('image_left', 'image_right')):
            continue
        x = base.copy()
        x[i] = np.clip(base[i] + np.copysign(step[i], error), lo[i], hi[i])
        if x[i] == base[i]:
            continue
        r = record(x, observe(dict(zip(keys, x.tolist()))))
        if r is not None:
            design.append((x - base) / step)
            columns.append(r - r0)
    if columns and len(history) < budget:
        # A one-pixel penalty per step regularises poorly observed combinations
        # (e.g. crown volume and length can have nearly identical responses).
        J = np.stack(columns, axis=1) @ np.linalg.pinv(np.asarray(design).T)
        active = np.flatnonzero(np.linalg.norm(J, axis=0))
        if len(active):
            def solve(z):
                return np.r_[r0 + J[:, active] @ z, z / RES]
            bounds = (np.maximum(-2., (lo - base) / step)[active],
                      np.minimum(2., (hi - base) / step)[active])
            z = least_squares(solve, np.zeros(len(active)), bounds=bounds).x
            for scale in (1., .5):
                if len(history) >= budget:
                    break
                x = base.copy()
                x[active] += scale * step[active] * z
                record(x, observe(dict(zip(keys, x.tolist()))))
    best = min((i for i, trial in enumerate(history) if trial["rms_iod"] is not None),
               key=lambda i: history[i]["rms_iod"])
    if history[0]["rms_iod"] - history[best]["rms_iod"] < 1 / RES:
        best = 0
    return dict(history=history, selected=best, accepted=best != 0, fields=history[best]["fields"])


def safe_groom(before, after):
    """Use the native SDF/ear checks and reject increased maximum gaps."""
    return (after["strands"] > 0 and after["guides"] > 0
            and all(after[k] == 0 for k in ("invalid_segments", "ear_roots", "ear_pinna", "penetrating"))
            and 0 <= after["min_root_mm"] <= after["max_root_mm"]
            and all(after[k] <= before[k] for k in ("max_root_mm", "max_step_mm", "max_guide_step_mm")))
