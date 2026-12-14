"""Camera-fair 2D likeness metric: MediaPipe 478 landmarks on photo vs native render.

The render's landmarks are similarity-aligned (Umeyama, no shear/perspective freedom) to the photo's,
so the metric does not depend on the disputed camera fit. Errors are reported in % of the photo
inter-ocular distance (outer canthi), per facial region, plus scale-free proportion ratios.

usage:
  likeness_mp.py photo-target <subject> <out.json>            # median photo landmarks over all front panels
  likeness_mp.py score <target.json> <render.png> [...]        # prints JSON per render
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cc_paths import ROOT, FACE_LANDMARKER as MP_MODEL   # noqa: E402

# MediaPipe FaceMesh index groups
REGIONS = {
    "contour": [10, 338, 297, 332, 284, 251, 389, 356, 454, 323, 361, 288, 397, 365, 379, 378, 400, 377, 152,
                148, 176, 149, 150, 136, 172, 58, 132, 93, 234, 127, 162, 21, 54, 103, 67, 109],
    "brows": [70, 63, 105, 66, 107, 55, 65, 52, 53, 46, 300, 293, 334, 296, 336, 285, 295, 282, 283, 276],
    "eyes": [33, 7, 163, 144, 145, 153, 154, 155, 133, 173, 157, 158, 159, 160, 161, 246,
             263, 249, 390, 373, 374, 380, 381, 382, 362, 398, 384, 385, 386, 387, 388, 466],
    "nose": [168, 6, 197, 195, 5, 4, 1, 19, 94, 2, 98, 327, 129, 358, 64, 294, 48, 278, 219, 439, 115, 344],
    "mouth": [61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 185, 40, 39, 37, 0, 267, 269, 270, 409,
              78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 191, 80, 81, 82, 13, 312, 311, 310, 415],
}
INTERIOR = sorted(set(REGIONS["brows"] + REGIONS["eyes"] + REGIONS["nose"] + REGIONS["mouth"]))
ALL = sorted(set(INTERIOR + REGIONS["contour"]))


def detect(bgr: np.ndarray):
    import mediapipe as mp
    from mediapipe.tasks import python as mpp
    from mediapipe.tasks.python import vision
    rgb = np.ascontiguousarray(cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB))
    opts = vision.FaceLandmarkerOptions(base_options=mpp.BaseOptions(model_asset_path=str(MP_MODEL)),
                                        output_face_blendshapes=True, num_faces=1,
                                        min_face_detection_confidence=0.2, min_face_presence_confidence=0.2)
    with vision.FaceLandmarker.create_from_options(opts) as det:
        r = det.detect(mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb))
    if not r.face_landmarks:
        return None, None
    h, w = rgb.shape[:2]
    P = np.array([[p.x * w, p.y * h] for p in r.face_landmarks[0]])
    bs = {c.category_name: float(c.score) for c in r.face_blendshapes[0]}
    return P, bs


def umeyama(src, dst):
    """Similarity transform mapping src -> dst (least squares)."""
    ms, md = src.mean(0), dst.mean(0)
    a, b = src - ms, dst - md
    U, S, Vt = np.linalg.svd(b.T @ a / len(src))
    D = np.eye(2)
    if np.linalg.det(U @ Vt) < 0:
        D[1, 1] = -1
    R = U @ D @ Vt
    s = np.trace(np.diag(S) @ D) / (a ** 2).sum(1).mean()
    return lambda p: s * (p - ms) @ R.T + md


def iod(P):
    return float(np.linalg.norm(P[33] - P[263]))


def ratios(P):
    d = iod(P)
    eye_ap = (np.linalg.norm(P[159] - P[145]) + np.linalg.norm(P[386] - P[374])) / 2
    eye_w = (np.linalg.norm(P[33] - P[133]) + np.linalg.norm(P[263] - P[362])) / 2
    return {
        "eye_aperture_over_width": eye_ap / eye_w,
        "eye_width_over_iod": eye_w / d,
        "inner_canthi_over_iod": np.linalg.norm(P[133] - P[362]) / d,
        "alar_width_over_iod": np.linalg.norm(P[129] - P[358]) / d,
        "mouth_width_over_iod": np.linalg.norm(P[61] - P[291]) / d,
        "face_width_over_iod": np.linalg.norm(P[234] - P[454]) / d,
        "jaw_width_over_iod": np.linalg.norm(P[172] - P[397]) / d,
        "brow_to_eye_over_iod": (np.linalg.norm(P[105] - P[159]) + np.linalg.norm(P[334] - P[386])) / 2 / d,
        "nose_len_over_iod": np.linalg.norm(P[168] - P[2]) / d,
        "lower_face_over_iod": np.linalg.norm(P[2] - P[152]) / d,
        "upper_lip_over_iod": np.linalg.norm(P[2] - P[13]) / d,
    }


def _patch(img, p, r=2):
    x, y = int(round(p[0])), int(round(p[1]))
    return img[max(y - r, 0):y + r + 1, max(x - r, 0):x + r + 1].reshape(-1, 3).astype(np.float64).mean(0)


def _poly_mean(img, pts):
    m = np.zeros(img.shape[:2], np.uint8)
    cv2.fillPoly(m, [np.round(pts).astype(np.int32)], 1)
    return img[m > 0].astype(np.float64).mean(0)


def appearance(img, P):
    """Scale-free photometric descriptors, all relative to the same image's cheek skin (BGR)."""
    lab = cv2.cvtColor(img, cv2.COLOR_BGR2LAB)
    cheek = (np.mean([_patch(img, P[i], 4) for i in (50, 280, 101, 330)], 0))
    cheekL = cheek @ np.array([0.11, 0.59, 0.30])
    L = lambda c: float(c @ np.array([0.11, 0.59, 0.30]))
    sc = []
    for c0, (a, b) in ((468, (33, 133)), (473, (263, 362))):
        for k in (a, b):
            sc.append(_patch(img, P[c0] + (P[k] - P[c0]) * 0.55, 1))
    iris = np.mean([_patch(img, P[c], 1) for c in (469, 470, 471, 472, 474, 475, 476, 477)], 0) * 0 + \
        np.mean([_patch(img, (P[c] + P[c0]) / 2, 1) for c0, cs in ((468, (469, 470, 471, 472)), (473, (474, 475, 476, 477))) for c in cs], 0)
    under = np.mean([_patch(img, P[i], 3) for i in (230, 450, 229, 449)], 0)     # infra-orbital (tear trough)
    upper_lid = np.mean([_patch(img, P[i], 2) for i in (27, 257, 28, 258)], 0)
    alar = np.mean([_patch(img, P[i], 2) for i in (64, 294)], 0)                 # alar base / nostril margin
    lips = _poly_mean(img, P[[61, 185, 40, 39, 37, 0, 267, 269, 270, 409, 291, 375, 321, 405, 314, 17, 84, 181, 91, 146]])
    cheek_lab = np.mean([lab[int(P[i][1]), int(P[i][0])].astype(float) for i in (50, 280, 101, 330)], 0)
    return {
        "sclera_over_cheek": L(np.mean(sc, 0)) / cheekL,
        "iris_over_cheek": L(iris) / cheekL,
        "iris_bgr_norm": (iris / max(iris.sum(), 1)).round(4).tolist(),
        "undereye_over_cheek": L(under) / cheekL,
        "upper_lid_over_cheek": L(upper_lid) / cheekL,
        "alar_over_cheek": L(alar) / cheekL,
        "lips_over_cheek": L(lips) / cheekL,
        "lips_redness": float((lips[2] - lips[1]) / max(lips.sum(), 1)),
        "mouth_inner_over_cheek": L(_poly_mean(img, P[[78, 191, 80, 81, 82, 13, 312, 311, 310, 415, 308, 324, 318, 402, 317, 14, 87, 178, 88, 95]])) / cheekL,
        "mouth_inner_yellowness": float((lambda c: (c[2] + c[1]) / 2 - c[0])(_poly_mean(img, P[[78, 191, 80, 81, 82, 13, 312, 311, 310, 415, 308, 324, 318, 402, 317, 14, 87, 178, 88, 95]])) / max(cheekL, 1)),
        "cheek_chroma_ab": [float(cheek_lab[1] - 128), float(cheek_lab[2] - 128)],
        "cheek_bgr_norm": (cheek / cheek.sum()).round(4).tolist(),
    }


def score(target, P):
    T = np.asarray(target["landmarks"])
    f = umeyama(P[INTERIOR], T[INTERIOR])
    A = f(P)
    d = iod(T)
    out = {"iod_px": d}
    for k, idx in REGIONS.items():
        out[f"rms_{k}_pct_iod"] = 100 * float(np.sqrt(np.mean(np.sum((A[idx] - T[idx]) ** 2, 1)))) / d
    out["rms_interior_pct_iod"] = 100 * float(np.sqrt(np.mean(np.sum((A[INTERIOR] - T[INTERIOR]) ** 2, 1)))) / d
    out["rms_all_pct_iod"] = 100 * float(np.sqrt(np.mean(np.sum((A[ALL] - T[ALL]) ** 2, 1)))) / d
    rr, rt = ratios(P), target["ratios"]
    out["ratios_render"] = rr
    out["ratio_rel_err_pct"] = {k: 100 * (rr[k] - rt[k]) / rt[k] for k in rr}
    out["mean_abs_ratio_err_pct"] = float(np.mean([abs(v) for v in out["ratio_rel_err_pct"].values()]))
    return out


def photo_target(subject: str, out: Path, images: list[Path] | None = None):
    """Median landmark target over one or more front photos of the same person."""
    imgs = [(p.stem, p) for p in (images or [])]
    Ps, per, bss, apps = [], {}, [], []
    for k, p in imgs:
        P, bs = detect(cv2.imread(str(p)))
        if P is None:
            continue
        per[k] = P
        Ps.append(P)
        bss.append(bs)
        apps.append(appearance(cv2.imread(str(p)), P))
    # align all panels to the first, then median (removes per-sheet pose/expression jitter)
    ref = Ps[0]
    al = [umeyama(P[INTERIOR], ref[INTERIOR])(P) for P in Ps]
    M = np.median(np.stack(al), 0)
    spread = [100 * float(np.sqrt(np.mean(np.sum((A[INTERIOR] - M[INTERIOR]) ** 2, 1)))) / iod(M) for A in al]
    rep = {"subject": subject, "sources": [str(p) for _, p in imgs], "landmarks": M.tolist(),
           "ratios": ratios(M), "n_panels": len(Ps),
           "inter_panel_interior_rms_pct_iod": spread,
           "appearance_median": {k: (float(np.median([a[k] for a in apps])) if not isinstance(apps[0][k], list)
                                     else np.median([a[k] for a in apps], 0).tolist()) for k in apps[0]},
           "blendshapes_median": {k: float(np.median([b[k] for b in bss])) for k in bss[0]}}
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(rep, indent=1))
    print(json.dumps({"n": len(Ps), "spread": [round(s, 2) for s in spread], "ratios": rep["ratios"]}, indent=1))


if __name__ == "__main__":
    if sys.argv[1] == "photo-target":
        photo_target(sys.argv[2], Path(sys.argv[3]), [Path(a) for a in sys.argv[4:]])   # photo-target <name> <out.json> <img>...
    else:
        target = json.loads(Path(sys.argv[2]).read_text())
        res = {}
        for p in sys.argv[3:]:
            P, bs = detect(cv2.imread(p))
            if P is None:
                res[p] = None
                continue
            s = score(target, P)
            img = cv2.imread(p)
            ap = appearance(img, P)
            s["appearance"] = ap
            tap = target.get("appearance_median", {})
            s["appearance_err"] = {k: round(ap[k] - tap[k], 4) for k in ap if k in tap and not isinstance(ap[k], list)}
            s["blendshapes_top"] = {k: round(v, 3) for k, v in sorted(bs.items(), key=lambda t: -t[1])[:6]}
            res[p] = s
        print(json.dumps(res, indent=1))
