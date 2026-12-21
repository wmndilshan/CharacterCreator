"""Shared, validated front-photo observations for the photo builder.

A front-only build (photo modal, drag-and-drop, --from-photo, agent builds) used to reach the fitter without a face
parse, so the face-outline stage, the cranium outline rays and the BiSeNet skin-keep mask never ran on the most common
path, while a separate BiSeNet call inside the hair metrics parsed its own crop and threw the result away.

front_parse() runs BiSeNet once, on the same crop the Photo Workspace uses (prepare_photo_views.py: landmark centre,
2.2x the landmark extent, flip-averaged softmax), checks that the labels agree with the MediaPipe landmarks, and
returns the label map for every consumer (outline, cranium, skin mask, facial-hair ROI, brows, hair metrics) or None
with the reason. None keeps the previous landmark-only behaviour.

The step is opt-in (CC_FRONT_PARSE=on). On the scan ground-truth benchmark (docs/research/identity-accuracy.md) a
front-only parse driving the face-outline and cranium stages raised the mean surface error (scanstore front 1.46 ->
1.79 mm, LeePerrySmith front 1.99 -> 2.27 mm with the cranium stage off), so the default keeps the landmark-only path.
"""
from __future__ import annotations

import os
import time

import cv2
import numpy as np

FACE = (1, 2, 3, 4, 5, 10, 11, 12, 13)      # CelebAMask-HQ skin, brows, eyes, nose, mouth, lips
# acceptance thresholds (validated output, otherwise the landmark-only fallback)
MIN_INNER_AGREEMENT = 0.90     # inner 68-point landmarks (brows .. mouth) that fall on face labels
MIN_HULL_COVERAGE = 0.85       # landmark convex hull pixels labelled face (glasses / hands / hair over the face fail)
MIN_IOD_PX = 40.0              # below this the 512 px parse of a 2.2x crop is too coarse to trust a face edge


def enabled() -> bool:
    return os.environ.get("CC_FRONT_PARSE", "off").lower() in ("1", "on", "auto", "true", "yes")


def crop_box(lms478: np.ndarray) -> tuple[int, int, int]:
    """the Photo Workspace's front crop (prepare_photo_views.main): landmark mean +- 1.1x the landmark extent"""
    L = np.asarray(lms478, dtype=np.float64)[:, :2]
    c = L.mean(0)
    s = int(max(np.ptp(L[:, 0]), np.ptp(L[:, 1])) * 2.2)
    return int(c[0] - s / 2), int(c[1] - s / 2), s


def validate(lab: np.ndarray, obs68: np.ndarray) -> dict:
    """agreement between the parse and the landmarks; 'valid' only if every check passes"""
    H, W = lab.shape
    P = np.round(np.asarray(obs68, dtype=np.float64)).astype(int)
    inside = (P[:, 0] >= 0) & (P[:, 0] < W) & (P[:, 1] >= 0) & (P[:, 1] < H)
    inner = np.arange(17, 68)
    ok_in = inside[inner]
    on_face = np.isin(lab[P[inner[ok_in], 1], P[inner[ok_in], 0]], FACE)
    agree = float(on_face.mean()) if ok_in.any() else 0.0
    hull = np.zeros((H, W), np.uint8)
    cv2.fillConvexPoly(hull, cv2.convexHull(P[:, :2].astype(np.int32)), 1)
    hm = hull.astype(bool)
    cover = float(np.isin(lab[hm], FACE).mean()) if hm.any() else 0.0
    present = set(np.unique(lab).tolist())
    iod = float(np.linalg.norm(np.asarray(obs68[45], float) - np.asarray(obs68[36], float)))
    checks = {
        "inner_landmark_agreement": round(agree, 4),
        "hull_face_coverage": round(cover, 4),
        "skin_present": 1 in present,
        "eye_present": bool({4, 5} & present),
        "nose_present": 10 in present,
        "iod_px": round(iod, 1),
    }
    reasons = []
    if agree < MIN_INNER_AGREEMENT:
        reasons.append(f"inner landmark agreement {agree:.2f} < {MIN_INNER_AGREEMENT}")
    if cover < MIN_HULL_COVERAGE:
        reasons.append(f"hull face coverage {cover:.2f} < {MIN_HULL_COVERAGE}")
    if not (checks["skin_present"] and checks["nose_present"]):     # eyes may be closed (no eye label): not a failure
        reasons.append("skin / nose label missing")
    if iod < MIN_IOD_PX:
        reasons.append(f"face too small (IOD {iod:.0f} px < {MIN_IOD_PX:.0f})")
    return {"valid": not reasons, "checks": checks, "rejected": reasons}


def front_parse(bgr: np.ndarray, lms478: np.ndarray, obs68: np.ndarray, out_png=None):
    """(label map or None, report). Never raises: any failure is a recorded fallback to landmark-only fitting."""
    report = {"source": "bisenet_celebamaskhq19", "crop": "workspace_front_2.2x", "used": False}
    if not enabled():
        report["fallback"] = "disabled (CC_FRONT_PARSE is off; set CC_FRONT_PARSE=on)"
        return None, report
    t0 = time.time()
    try:
        from prepare_photo_views import BISENET_W, load_net, parse
        if not BISENET_W.exists():
            report["fallback"] = f"BiSeNet weights missing ({BISENET_W.name})"
            return None, report
        torch, net = load_net()
        box = crop_box(lms478)
        lab = parse(torch, net, bgr, box)
    except Exception as e:      # missing torch / model code, bad image: keep the landmark-only path
        report["fallback"] = f"segmentation failed: {type(e).__name__}: {e}"[:300]
        return None, report
    report["time_s"] = round(time.time() - t0, 3)
    report["parse_box"] = list(box)
    v = validate(lab, obs68)
    report.update(v)
    if not v["valid"]:
        report["fallback"] = "parse rejected: " + "; ".join(v["rejected"])
        return None, report
    report["used"] = True
    if out_png is not None:
        cv2.imwrite(str(out_png), lab)
        report["parsing_png"] = str(out_png)
    return lab, report
