#!/usr/bin/env python3
"""FaceBuilder Photo-to-3D Human Reconstructor (Headshot -> Neutrally Posed 3D Head + Rig + 2048px UV Skin + Hair/Eye Profile).

Usage:
  photo_to_character.py --front <path> [--left <path>] [--right <path>] [--gender auto|female|male] --out <dir>
"""
from __future__ import annotations

import argparse
import copy
import json
import os
import subprocess
import sys
import types
from pathlib import Path

# numerical execution contract (pipeline/numerics.py): thread counts are fixed before numpy / scipy / cv2 load, for
# this process and every child it starts (face parsing, profile points, identity prior)
sys.path.insert(0, str(Path(__file__).resolve().parent))
import numerics  # noqa: E402
try:
    numerics.configure(strict=__name__ == "__main__")
except numerics.NumericsError as _e:
    print(f"photo_to_character: {_e}", file=sys.stderr)
    raise SystemExit(2)

import cv2  # noqa: E402
import numpy as np  # noqa: E402
from PIL import Image  # noqa: E402
from scipy.ndimage import gaussian_filter  # noqa: E402
from scipy.optimize import least_squares as _scipy_least_squares  # noqa: E402
import scipy.sparse as sp  # noqa: E402
import scipy.sparse.linalg as spla  # noqa: E402

sys.dont_write_bytecode = True

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cc_paths import ROOT as P13, FACE_LANDMARKER as MP_MODEL, FLAME_DIR, asset, flame_model   # noqa: E402
from face_detail import install_normal_map, mesh_texel_size_mm, write_photo_relief  # noqa: E402


# every nonlinear solve of the fit, in order: whether it converged (status > 0) or stopped at its evaluation cap
# (status 0), how many evaluations, the final cost and first-order optimality. Recorded in the meta (numerics.solver);
# docs/research/numerical-reproducibility-phase7.md
SOLVER_TRACE: list[dict] = []


def least_squares(fun, x0, *a, **k):
    sol = _scipy_least_squares(fun, x0, *a, **k)
    f = sys._getframe(1)
    SOLVER_TRACE.append({"at": f"{f.f_code.co_name}:{f.f_lineno}", "n": int(np.size(sol.x)), "status": int(sol.status),
                         "nfev": int(sol.nfev), "max_nfev": k.get("max_nfev"), "cost": float(sol.cost),
                         "optimality": float(sol.optimality)})
    return sol
LMK_EMB = FLAME_DIR / "landmark_embedding.npy"
FLAME_MASKS = FLAME_DIR / "FLAME_masks.pkl"
TRANSFER_NPZ = asset("parametric/studio_transfer.npz")
NEUTRAL_OBJ = asset("heads/neutral_studio_head.obj")
NEUTRAL_RIG = asset("heads/neutral_studio_rig.json")
SKIN_NEUTRAL = asset("skin/skin_neutral_base.png")

BROW_RIBBONS = ([70, 63, 105, 66, 107, 55, 65, 52, 53, 46],
                [300, 293, 334, 296, 336, 285, 295, 282, 283, 276])

# MediaPipe 478 -> iBUG 68 (same vetted mapping as phase_f51/src/f51_flame.py)
MP_TO_IBUG68 = [
    162, 234, 93, 58, 172, 136, 149, 148, 152, 377, 378, 365, 397, 288, 323, 454, 389,
    70, 63, 105, 66, 107, 336, 296, 334, 293, 300,
    168, 6, 197, 4, 98, 97, 2, 326, 327,
    33, 160, 158, 133, 153, 144, 362, 385, 387, 263, 373, 380,
    61, 39, 37, 0, 267, 269, 291, 405, 314, 17, 84, 181, 78, 82, 13, 312, 308, 317, 14, 87,
]


def install_chumpy_shim() -> None:
    class _ChArray:
        def __init__(self, *a, **kw):
            pass

        def __setstate__(self, st):
            self.x = st["x"] if isinstance(st, dict) and "x" in st else st

        def __array__(self, dtype=None, copy=None):
            return np.asarray(self.x, dtype=dtype)

    ch_mod = types.ModuleType("chumpy")
    ch_ch = types.ModuleType("chumpy.ch")
    ch_ch.Ch = _ChArray
    ch_mod.Ch = _ChArray
    ch_mod.ch = ch_ch
    sys.modules["chumpy"] = ch_mod
    sys.modules["chumpy.ch"] = ch_ch
    sys.modules["chumpy.re"] = types.ModuleType("chumpy.re")
    sys.modules["chumpy.ch_ops"] = types.ModuleType("chumpy.ch_ops")


def detect_face(img_path: Path):
    import mediapipe as mp
    from mediapipe.tasks import python as mpp
    from mediapipe.tasks.python import vision

    bgr = cv2.imread(str(img_path))
    if bgr is None:
        return None, None, None, f"Cannot read image: {img_path}"
    rgb = np.ascontiguousarray(cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB))
    base_kw = {"model_asset_path": str(MP_MODEL)}
    if hasattr(mpp.BaseOptions, "Delegate"):
        base_kw["delegate"] = mpp.BaseOptions.Delegate.CPU
    opts = vision.FaceLandmarkerOptions(
        base_options=mpp.BaseOptions(**base_kw),
        output_face_blendshapes=True,
        num_faces=1,
        min_face_detection_confidence=0.25,
        min_face_presence_confidence=0.25,
    )
    with vision.FaceLandmarker.create_from_options(opts) as det:
        res = det.detect(mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb))
    if not res.face_landmarks:
        return None, None, None, f"No human face detected in: {img_path}"
    h, w = rgb.shape[:2]
    lms = np.array([[p.x * w, p.y * h, p.z * w] for p in res.face_landmarks[0]], dtype=np.float64)
    bs = {c.category_name: float(c.score) for c in res.face_blendshapes[0]} if res.face_blendshapes else {}
    return bgr, lms, bs, ""


def apply_transfer(delta_5023: np.ndarray, op) -> np.ndarray:
    n_obj = int(op["n_obj"])
    n_f = int(op["n_flame"])
    harm_ids = op["harm_ids"]
    nu = len(harm_ids)

    out = np.zeros((n_obj, 3), dtype=np.float64)
    out[:n_f] = delta_5023
    out[op["eyeball_5023"]] = 0.0

    L_uu = sp.csc_matrix((op["luu_d"], (op["luu_r"], op["luu_c"])), shape=(nu, nu))
    L_ub = sp.csr_matrix((op["lub_d"], (op["lub_r"], op["lub_c"])), shape=(nu, n_f))
    out[harm_ids] = spla.spsolve(L_uu, -(L_ub @ out[:n_f]))

    aux_ids = op["aux_ids"]
    if len(aux_ids) > 0:
        out[aux_ids] = (out[op["aux_knn_idx"]] * op["aux_knn_w"][:, :, None]).sum(axis=1)

    if len(op["eye_l_v"]) > 0 and len(op["eye_l_mask"]) > 0:
        out[op["eye_l_v"]] = delta_5023[op["eye_l_mask"]].mean(axis=0)
    if len(op["eye_r_v"]) > 0 and len(op["eye_r_mask"]) > 0:
        out[op["eye_r_v"]] = delta_5023[op["eye_r_mask"]].mean(axis=0)
    if len(op["dental_upper_v"]) > 0:
        out[op["dental_upper_v"]] = delta_5023[op["upper_lip_anc"]].mean(axis=0)
    if len(op["dental_lower_v"]) > 0:
        out[op["dental_lower_v"]] = delta_5023[op["chin_anc"]].mean(axis=0)
    return out


def photo_eye_controls(blendshapes: dict) -> dict:
    """Map MediaPipe's expression-only eye observations to the native eye rig."""
    import math

    def value(name: str) -> float:
        result = float(blendshapes.get(name, 0.0))
        if not math.isfinite(result):
            raise ValueError(f"Non-finite MediaPipe blendshape: {name}")
        return min(1.0, max(0.0, result))

    blink_l = value("eyeBlinkLeft")
    blink_r = value("eyeBlinkRight")
    yaw_l = value("eyeLookOutLeft") - value("eyeLookInLeft")
    yaw_r = value("eyeLookInRight") - value("eyeLookOutRight")
    pitch_l = value("eyeLookUpLeft") - value("eyeLookDownLeft")
    pitch_r = value("eyeLookUpRight") - value("eyeLookDownRight")
    return {
        "blink": 0.5 * (blink_l + blink_r),
        "blink_left": blink_l,
        "blink_right": blink_r,
        "gaze_yaw_deg": 24.0 * 0.5 * (yaw_l + yaw_r),
        "gaze_pitch_deg": 14.0 * 0.5 * (pitch_l + pitch_r),
        "eye_observation_source": "MediaPipe Face Landmarker blendshapes; expression only",
    }


def safe_lip_motion(posed, correction, faces):
    """Reject flipped triangles and new crossings of non-adjacent lip surfaces."""
    moving = np.any(correction != 0, axis=1)
    ids = np.flatnonzero(moving[faces].any(axis=1))
    if not len(ids):
        return False
    candidate = posed + correction

    def normals(vertices):
        a, b, c = vertices[faces[ids]].transpose(1, 0, 2)
        return np.cross(b - a, c - a)

    if np.any(np.sum(normals(posed) * normals(candidate), axis=1) <= 0):
        return False

    def crossings(vertices):
        # Cull disjoint bounding boxes, then intersect edges against the
        # opposite triangle in both directions (Möller-Trumbore).
        tri = vertices[faces]
        lo, hi = tri.min(axis=1), tri.max(axis=1)
        pairs = []
        for i in ids:
            js = np.flatnonzero(np.all((lo <= hi[i]) & (hi >= lo[i]), axis=1))
            for j in js[~np.isin(faces[js], faces[i]).any(axis=1)]:
                pairs.extend(((i, j), (j, i)))
        if not pairs:
            return set()
        i, j = np.asarray(pairs).T
        start = tri[i]
        direction = np.roll(start, -1, axis=1) - start
        a, b, c = np.split(tri[j], 3, axis=1)
        h = np.cross(direction, c - a)
        q = np.cross(start - a, b - a)
        det = np.sum((b - a) * h, axis=2)
        with np.errstate(divide="ignore", invalid="ignore"):
            u = np.sum((start - a) * h, axis=2) / det
            v = np.sum(direction * q, axis=2) / det
            t = np.sum((c - a) * q, axis=2) / det
            hit = (u >= 0) & (v >= 0) & (u + v <= 1) & (t > 0) & (t < 1)
        return {tuple(sorted(pair)) for pair, ok in zip(pairs, hit.any(axis=1)) if ok}

    return crossings(candidate) <= crossings(posed)


def photo_lip_correction(posed, landmarks, observed, jaw_weights, blendshapes, rotation):
    """Return an expression-only displacement for a confidently closed frontal mouth.

    The expression PCA can part the inner lips while fitting the outer lip
    contour. Fit the missing closure along the mouth's local superior axis.
    Coordinates are metres on the mesh and pixels in the photo.
    """
    zero = np.zeros_like(posed)
    jaw = float((blendshapes or {}).get("jawOpen", np.nan))
    if not 0 <= jaw < 0.08 or rotation[2, 2] < 0.95 or not np.isfinite(observed[48:68]).all():
        return zero
    upper, lower = [61, 62, 63], [67, 66, 65]
    across = observed[54] - observed[48]
    span = np.linalg.norm(across)
    if span < 32 or across[0] < 0.9 * span:
        return zero
    down = np.array([-across[1], across[0]]) / span
    aperture = (observed[lower] - observed[upper]) @ down / span
    # Require ordered, paired inner landmarks and a visible outer lip band.
    if (aperture.min() < -0.005 or aperture.max() > 0.03
            or np.max(np.linalg.norm(observed[lower] - observed[upper], axis=1)) > 0.05 * span
            or min((observed[62] - observed[51]) @ down, (observed[57] - observed[66]) @ down) < 0.04 * span
            or not np.all(np.diff(observed[60:65] @ across) > 0)):
        return zero

    axis = landmarks[54] - landmarks[48]
    width = np.linalg.norm(axis)
    if not 0.025 < width < 0.075 or axis[0] < 0.9 * width:
        return zero
    axis = axis / width
    up = np.cross([0., 0., 1.], axis)
    up /= np.linalg.norm(up)
    gap = (landmarks[upper] - landmarks[lower]) @ up
    # Keep a small clearance for the lip surfaces behind the embedded rim.
    target = width * np.maximum(aperture, 0.015)
    excess = gap - target
    if excess.min() <= 0 or not 0.0005 < excess[1] < 0.0035:
        return zero

    center = (landmarks[62] + landmarks[66]) / 2
    # Compact support keeps the corners fixed. Limit the common amplitude
    # by both flanking pairs to preserve asymmetry and avoid crossing them.
    def taper(points):
        local = points - center
        x = local @ axis
        radial = local - x[:, None] * axis
        return np.maximum(0., 1 - (np.abs(x) / (0.22 * width)) ** 3) ** 2 * np.maximum(
            0., 1 - np.sum(radial ** 2, axis=1) / (0.26 * width) ** 2) ** 2

    weight = taper((landmarks[upper] + landmarks[lower]) / 2)
    closure = np.min(excess / np.maximum(weight, 1e-6))
    # The existing mandible skinning weights distinguish the two lip sheets
    # even where their heights overlap. No rigid jaw or dental transform.
    side = np.clip((np.asarray(jaw_weights) - 0.5) / 0.35, -1., 1.)
    return (0.5 * closure * side * taper(posed))[:, None] * up


def photo_flame_rig_entry(V_neutral_5023: np.ndarray, V_posed_5023: np.ndarray, op,
                          blendshapes: dict | None = None) -> dict:
    """Exact expression-only FLAME deformation in the editable studio mesh's coordinate system."""
    neutral = np.asarray(V_neutral_5023, dtype=np.float64)
    posed = np.asarray(V_posed_5023, dtype=np.float64)
    if neutral.shape != posed.shape or neutral.ndim != 2 or neutral.shape[1] != 3:
        raise ValueError("FLAME neutral and posed meshes must have matching (N, 3) shapes")
    if int(op["n_flame"]) != len(neutral) or not np.isfinite(neutral).all() or not np.isfinite(posed).all():
        raise ValueError("Invalid FLAME meshes or transfer topology")
    delta = apply_transfer(posed - neutral, op)
    if not np.isfinite(delta).all() or np.linalg.norm(delta, axis=1).max(initial=0.0) > 0.10:
        raise ValueError("Transferred photo expression is non-finite or exceeds 100 mm")
    entry = {
        "schema": "cc_photo_flame_expression_v1",
        "space": "studio_head_metres",
        "source": "existing FLAME expression PCA fit; transferred with studio_transfer.npz",
        "vertex_delta": delta.tolist(),
    }
    if blendshapes is not None:
        entry.update(photo_eye_controls(blendshapes))
    return entry


def parse_skin_triangles(obj_path: Path):
    """Parse all Material_Skin triangles (including subdivided nose/face vertices) for crisp UV baking."""
    uvs = []
    tris_v = []
    tris_vt = []
    cur_m = ""
    with open(obj_path, "r") as f:
        for line in f:
            if line.startswith("vt "):
                p = line.split()
                uvs.append([float(p[1]), float(p[2])])
            elif line.startswith("usemtl "):
                cur_m = line.strip().split()[1]
            elif line.startswith("f ") and cur_m == "Material_Skin":
                toks = line.split()[1:]
                vids = [int(t.split("/")[0]) - 1 for t in toks]
                vtids = [int(t.split("/")[1]) - 1 for t in toks]
                for k in range(1, len(vids) - 1):
                    tris_v.append([vids[0], vids[k], vids[k + 1]])
                    tris_vt.append([vtids[0], vtids[k], vtids[k + 1]])
    return np.asarray(uvs, dtype=np.float64), np.asarray(tris_v, dtype=np.int32), np.asarray(tris_vt, dtype=np.int32)


BEARD_STRANDS_MIN = 0.35     # below this coverage (stubble up to ~3.5 mm) the photographed skin shows the beard by itself


def project_persp(V_rot: np.ndarray, sc: float, f_px: float, tx: float, ty: float):
    d_cam = max(0.05, f_px / max(sc, 1e-3))
    denom = np.maximum(0.25 * d_cam, d_cam - V_rot[:, 2])
    ps = f_px / denom
    px = np.stack([ps * V_rot[:, 0] + tx, -ps * V_rot[:, 1] + ty], axis=1)
    return px, ps


def sample_iris_profile_and_make_eye(bgr: np.ndarray, lms: np.ndarray, eye_script: Path, out_eye_png: Path, photo_tone: bool = False) -> bool:
    """Extract radial iris+sclera BGR profile around landmarks 468/473 and synthesize eye.png via eye_texture.py."""
    if not eye_script.exists():
        return False
    H, W = bgr.shape[:2]
    bins = np.linspace(0.20, 1.35, 9)
    bgr_accum = np.zeros((len(bins) - 1, 3), dtype=np.float64)
    w_accum = np.zeros(len(bins) - 1, dtype=np.float64)
    bgr_f = bgr.astype(np.float64) / 255.0
    yy, xx = np.mgrid[0:H, 0:W]
    # Phase 20 likeness: sample ONLY inside the eye opening (MediaPipe eye contour). The old ring at 1.0-1.35 iris radii
    # was mostly eyelid skin and lashes on a smiling (narrowed) eye; with that dark "sclera" as the reference the iris
    # came out far too light. The sclera reference is now the bright visible white outside the iris.
    contours = [[33, 246, 161, 160, 159, 158, 157, 173, 133, 155, 154, 153, 145, 144, 163, 7],
                [263, 466, 388, 387, 386, 385, 384, 398, 362, 382, 381, 380, 374, 373, 390, 249]]
    sclera_px = []
    for c_idx, ring in ((468, (469, 470, 471, 472)), (473, (474, 475, 476, 477))):
        c = lms[c_idx, :2]
        r_iris = float(np.median([np.linalg.norm(lms[ri, :2] - c) for ri in ring]))
        if not np.isfinite(r_iris) or r_iris < 3.0:
            continue
        cont = next((np.round(lms[ci, :2]).astype(np.int32) for ci in contours
                     if cv2.pointPolygonTest(np.round(lms[ci, :2]).astype(np.float32), (float(c[0]), float(c[1])), False) >= 0), None)
        x0, x1 = max(0, int(c[0] - 2.6 * r_iris)), min(W, int(c[0] + 2.6 * r_iris) + 1)
        y0, y1 = max(0, int(c[1] - 1.6 * r_iris)), min(H, int(c[1] + 1.6 * r_iris) + 1)
        if x1 <= x0 or y1 <= y0:
            continue
        ap = np.zeros((H, W), np.uint8)
        if cont is not None:
            cv2.fillPoly(ap, [cont], 1)
            ap = cv2.erode(ap, np.ones((3, 3), np.uint8))       # drop the lash line itself
        else:
            ap[y0:y1, x0:x1] = 1
        apm = ap[y0:y1, x0:x1].astype(bool)
        rr = np.hypot(xx[y0:y1, x0:x1] - c[0], yy[y0:y1, x0:x1] - c[1]) / max(r_iris, 1e-4)
        patch = bgr_f[y0:y1, x0:x1]
        lum = patch.mean(axis=2)
        for bi in range(len(bins) - 1):
            if bins[bi] >= 1.0:
                continue
            m = (rr >= bins[bi]) & (rr < bins[bi + 1]) & apm & (lum < np.percentile(lum[apm], 97) if apm.any() else True)   # no specular
            if m.sum() >= 4:
                bgr_accum[bi] += np.median(patch[m], axis=0)
                w_accum[bi] += 1.0
        ms = apm & (rr > 1.12)
        if ms.sum() >= 6:
            vals = patch[ms]
            l = vals.mean(axis=1)
            sclera_px.append(np.median(vals[l >= np.percentile(l, 50)], axis=0))   # the brighter half: white, not lash shadow
    if not sclera_px:
        return False
    scl = np.median(np.array(sclera_px), axis=0)
    for bi in range(len(bins) - 1):
        if bins[bi] >= 1.0:
            bgr_accum[bi] = scl; w_accum[bi] = 1.0
    if np.any(w_accum == 0):
        return False
    prof_bgr = bgr_accum / w_accum[:, None]
    prof_path = out_eye_png.parent / "iris_profile.json"
    prof = {"bins": bins.tolist(), "bgr": prof_bgr.tolist()}
    if photo_tone:
        # the lids and lashes shade the iris in a photo and the renderer shades it again; an iris that is light in the photo
        # is not in shade (the sky mirrored in it makes brown eyes look hazel), so it is not lightened
        seen = float(prof_bgr[(bins[:-1] >= 0.3) & (bins[:-1] < 0.8)].mean())
        prof["photo_lift"] = float(np.clip(1.45 - 3.4 * (seen - 0.08), 0.90, 1.45))
    prof_path.write_text(json.dumps(prof, indent=2))
    # with the photographed skin around it a studio-white eyeball glares: lift the photo's shadowed white only part of the way
    # (in portraits the white is 0.4-1.3 log units darker than the cheek, never as light as skin in the lamp)
    was = float(np.clip(1.5 * float(np.mean(scl)), 0.52, 0.78))
    white = float(np.clip(1.15 * float(np.mean(scl)), 0.40, 0.62)) if photo_tone else 0.78
    try:
        # iris_gain 0.75: the photo-relative iris read ~1.3x too light against the subject's photo in the camera-matched
        # comparison (likeness_eval compare_front_camera.png)
        rc = subprocess.run([sys.executable, str(eye_script), str(prof_path), str(out_eye_png), f"{white:g}", f"{0.75 * (was / white if photo_tone else 1.0):g}"], check=False).returncode
        return rc == 0 and out_eye_png.exists()
    except Exception:
        return False


def project_frontal_uv_skin(
    bgr: np.ndarray,
    lms_px: np.ndarray,
    V_posed: np.ndarray,
    R_cam: np.ndarray,
    scale: float,
    tx: float,
    ty: float,
    uvs: np.ndarray,
    tris_v: np.ndarray,
    tris_vt: np.ndarray,
    eyeball_set: set[int],
    skin_neutral_path: Path,
    out_skin_path: Path,
    f_px: float = 1e6,
    front_parsing: np.ndarray | None = None,
    side_views: list[tuple[np.ndarray, np.ndarray | None, dict]] | None = None,
    facial_hair: dict | None = None,
):
    """Project photo face RGB onto 2048x2048 FLAME UV space and blend seamlessly over tone-matched neutral skin."""
    H_img, W_img = bgr.shape[:2]
    rgb_img = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB).astype(np.float32)

    # Posed vertices rotated & projected into image pixels (+Y down in image vs +Y up in FLAME!)
    Vp = (R_cam @ V_posed.T).T
    px_pts, _ = project_persp(Vp, scale, f_px, tx, ty)
    px_x, px_y, px_z = px_pts[:, 0], px_pts[:, 1], Vp[:, 2]

    # Build exclusion polygon mask on photo so brows, open mouth interior/teeth, and eyes aren't baked into albedo!
    keep_photo = np.ones((H_img, W_img), dtype=np.float32)
    # 1) Mouth inner opening (if mouth slightly open/smiling) + whole inner lip cavity
    inner_mouth = np.round(lms_px[[78, 191, 80, 81, 82, 13, 312, 311, 310, 415, 308, 324, 318, 402, 317, 14, 87, 178, 88, 95], :2]).astype(np.int32)
    cv2.fillPoly(keep_photo, [inner_mouth], 0.0)
    # 2) Eye apertures (palpebral fissures + lids margin)
    eye_L = np.round(lms_px[[33, 246, 161, 160, 159, 158, 157, 173, 133, 155, 154, 153, 145, 144, 163, 7], :2]).astype(np.int32)
    eye_R = np.round(lms_px[[263, 466, 388, 387, 386, 385, 384, 398, 362, 382, 381, 380, 374, 373, 390, 249], :2]).astype(np.int32)
    cv2.fillPoly(keep_photo, [eye_L], 0.0)
    cv2.fillPoly(keep_photo, [eye_R], 0.0)
    # the lash line and lid margin around the opening are dark too (they baked as rings): grow the openings,
    # and the inner mouth (teeth) slightly. These exclusions are HARD (re-applied after the feather below).
    iod0 = float(np.linalg.norm(lms_px[33, :2] - lms_px[263, :2]))
    hard = np.zeros((H_img, W_img), dtype=np.uint8)
    cv2.fillPoly(hard, [eye_L, eye_R], 1)
    hard = cv2.dilate(hard, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (max(3, int(iod0 * 0.075)) | 1,) * 2))
    mouth_hard = np.zeros((H_img, W_img), dtype=np.uint8)
    cv2.fillPoly(mouth_hard, [inner_mouth], 1)
    mouth_hard = cv2.dilate(mouth_hard, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (max(3, int(iod0 * 0.03)) | 1,) * 2))
    hard |= mouth_hard
    # 3) Eyebrow ribbons (dilated slightly so 3D brow hairs sit on clean skin, not double dark brows!)
    brow_mask = np.zeros((H_img, W_img), dtype=np.uint8)
    for ids in BROW_RIBBONS:
        cv2.fillPoly(brow_mask, [np.round(lms_px[ids, :2]).astype(np.int32)], 255)
    iod = float(np.linalg.norm(lms_px[33, :2] - lms_px[263, :2]))
    k_dil = max(3, int(round(iod * 0.055)) | 1)
    brow_mask = cv2.dilate(brow_mask, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (k_dil, k_dil)))
    keep_photo = np.minimum(keep_photo, 1.0 - (brow_mask.astype(np.float32) / 255.0))
    # 4) Exclude photo pixels above the forehead top / hairline so bangs/hair never bake onto scalp UV
    y_hair_cut = float(lms_px[10, 1]) - 0.04 * iod
    yy = np.arange(H_img, dtype=np.float32)[:, None]
    forehead_keep = np.clip((yy - (y_hair_cut - 0.10 * iod)) / max(4.0, 0.14 * iod), 0.0, 1.0)
    keep_photo *= forehead_keep
    if front_parsing is not None and front_parsing.shape[:2] == (H_img, W_img):
        # BiSeNet keep: 1 skin, 10 nose, 11 mouth, 12/13 lips; zero hair(17), hat(18), bg(0), cloth(16), glasses(6)
        bmask = np.isin(front_parsing, [1, 10, 12, 13]).astype(np.float32)   # not 11: the mouth interior (teeth) is not skin
        bmask = cv2.erode(bmask, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (3, 3)))
        keep_photo *= bmask
    keep_photo = cv2.GaussianBlur(keep_photo, (0, 0), max(1.5, iod * 0.025))
    keep_photo[hard.astype(bool)] = 0.0        # the feather never leaks back into eyes / lashes / mouth interior
    # facial hair is a layer of its own (beard_coverage.png drives the 3D beard): its pixels are not skin albedo.
    # The excluded texels are filled from the subject's nearest observed clean skin below and marked as inferred in
    # skin_provenance.png (the skin under a beard is not observed).
    hair_cov_img = None
    if facial_hair is not None and facial_hair.get("detected"):
        fh_score = cv2.GaussianBlur(facial_hair["score"].astype(np.float32), (0, 0), max(1.0, iod * 0.012))
        keep_photo *= np.clip(1.0 - 2.5 * fh_score, 0.0, 1.0)
        hair_cov_img = facial_hair["coverage"].astype(np.float32)

    if DEBUG_STAGES:
        dbg = (bgr.astype(np.float32) * (0.25 + 0.75 * keep_photo[..., None])).astype(np.uint8)
        cv2.imwrite(str(out_skin_path.parent / "stage_keep_photo.jpg"), dbg)
    # Measure robust skin reference color from cheeks & forehead (BGR -> Lab)
    cheek_idx = [50, 280, 101, 330, 118, 347, 151, 9]
    cheek_samples = []
    r_p = max(2, int(round(iod * 0.02)))
    for idx in cheek_idx:
        cx, cy = int(round(lms_px[idx, 0])), int(round(lms_px[idx, 1]))
        patch = rgb_img[max(0, cy - r_p):min(H_img, cy + r_p + 1), max(0, cx - r_p):min(W_img, cx + r_p + 1)]
        if patch.size > 0:
            cheek_samples.append(patch.reshape(-1, 3))
    cheek_rgb_med = np.median(np.vstack(cheek_samples), axis=0) if cheek_samples else np.array([185.0, 145.0, 125.0], dtype=np.float32)

    # Load neutral base skin and Lab-harmonize its overall tone to match photo's skin tone
    base_rgb = np.asarray(Image.open(skin_neutral_path).convert("RGB"), dtype=np.uint8)
    base_lab = cv2.cvtColor(base_rgb, cv2.COLOR_RGB2LAB).astype(np.float32)
    # Neutral base cheek UV sample center ~(0.36, 0.50) and (0.64, 0.50)
    bh, bw = base_lab.shape[:2]
    c_patch = np.concatenate([
        base_lab[int(0.45 * bh):int(0.54 * bh), int(0.32 * bw):int(0.39 * bw)].reshape(-1, 3),
        base_lab[int(0.45 * bh):int(0.54 * bh), int(0.61 * bw):int(0.68 * bw)].reshape(-1, 3),
    ], axis=0)
    base_cheek_lab = np.median(c_patch, axis=0)
    photo_cheek_lab = cv2.cvtColor(np.clip(cheek_rgb_med[None, None, :], 0, 255).astype(np.uint8), cv2.COLOR_RGB2LAB).astype(np.float32)[0, 0]

    # Clamp Lab luminance gently so very bright/dark flash photos don't wash out or blacken the PBR skin
    dL = np.clip(photo_cheek_lab[0] - base_cheek_lab[0], -42.0, 32.0)
    da = np.clip(photo_cheek_lab[1] - base_cheek_lab[1], -14.0, 14.0)
    db = np.clip(photo_cheek_lab[2] - base_cheek_lab[2], -18.0, 18.0)
    matched_lab = base_lab.copy()
    matched_lab[:, :, 0] = np.clip(matched_lab[:, :, 0] + dL, 28.0, 232.0)
    matched_lab[:, :, 1] = np.clip(matched_lab[:, :, 1] + da, 0.0, 255.0)
    matched_lab[:, :, 2] = np.clip(matched_lab[:, :, 2] + db, 0.0, 255.0)
    matched_rgb = cv2.cvtColor(matched_lab.astype(np.uint8), cv2.COLOR_LAB2RGB).astype(np.float32)

    # Bake photo onto 1024x1024 UV canvas using triangle affine warps (crisp + ~0.25s!)
    UV_SZ = 1024
    uv_px = np.stack([uvs[:, 0] * UV_SZ, (1.0 - uvs[:, 1]) * UV_SZ], axis=1).astype(np.float32)
    proj_uv = np.zeros((UV_SZ, UV_SZ, 3), dtype=np.float32)
    proj_w = np.zeros((UV_SZ, UV_SZ), dtype=np.float32)
    cov_uv = np.zeros((UV_SZ, UV_SZ), dtype=np.float32)      # facial-hair coverage, front view
    fhv_w = np.zeros((UV_SZ, UV_SZ), dtype=np.float32)       # its visibility weight

    v0 = Vp[tris_v[:, 0]]
    v1 = Vp[tris_v[:, 1]]
    v2 = Vp[tris_v[:, 2]]
    fn = np.cross(v1 - v0, v2 - v0)
    fn_norm = np.linalg.norm(fn, axis=1, keepdims=True) + 1e-12
    fn_z = (fn / fn_norm)[:, 2]
    mean_z = (px_z[tris_v[:, 0]] + px_z[tris_v[:, 1]] + px_z[tris_v[:, 2]]) / 3.0
    mean_y = (V_posed[tris_v[:, 0], 1] + V_posed[tris_v[:, 1], 1] + V_posed[tris_v[:, 2], 1]) / 3.0
    mean_absx = np.abs(V_posed[tris_v[:, 0], 0] + V_posed[tris_v[:, 1], 0] + V_posed[tris_v[:, 2], 0]) / 3.0

    for ti in range(len(tris_v)):
        a, b, c = tris_v[ti]
        if a in eyeball_set or b in eyeball_set or c in eyeball_set:
            continue
        # Only visible front facial region (skip rear scalp, ears, under-chin neck, and recessed inner nostrils)
        if fn_z[ti] < 0.14 or mean_z[ti] < 0.006 or mean_y[ti] < -0.072 or mean_y[ti] > 0.095 or mean_absx[ti] > 0.072:
            continue

        src_tri = px_pts[tris_v[ti]].astype(np.float32)
        dst_tri = uv_px[tris_vt[ti]].astype(np.float32)
        if (src_tri[:, 0].min() < 2 or src_tri[:, 0].max() >= W_img - 2 or
                src_tri[:, 1].min() < 2 or src_tri[:, 1].max() >= H_img - 2):
            continue

        x0, y0, w_box, h_box = cv2.boundingRect(dst_tri)
        if w_box <= 1 or h_box <= 1 or x0 < 0 or y0 < 0 or x0 + w_box > UV_SZ or y0 + h_box > UV_SZ:
            continue
        sx0, sy0, sw, sh = cv2.boundingRect(src_tri)
        if sw <= 1 or sh <= 1:
            continue

        src_local = src_tri - np.array([[sx0, sy0]], dtype=np.float32)
        dst_local = dst_tri - np.array([[x0, y0]], dtype=np.float32)
        M = cv2.getAffineTransform(src_local, dst_local)
        patch_rgb = rgb_img[sy0:sy0 + sh, sx0:sx0 + sw]
        patch_k = keep_photo[sy0:sy0 + sh, sx0:sx0 + sw]
        w_rgb = cv2.warpAffine(patch_rgb, M, (w_box, h_box), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT_101)
        w_k = cv2.warpAffine(patch_k, M, (w_box, h_box), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_CONSTANT, borderValue=0)

        tri_mask = np.zeros((h_box, w_box), dtype=np.float32)
        cv2.fillConvexPoly(tri_mask, np.round(dst_local).astype(np.int32), 1.0)
        conf = tri_mask * w_k * float(np.clip((fn_z[ti] - 0.12) / 0.30, 0.0, 1.0))

        cur_w = proj_w[y0:y0 + h_box, x0:x0 + w_box]
        take = conf > cur_w
        proj_w[y0:y0 + h_box, x0:x0 + w_box][take] = conf[take]
        proj_uv[y0:y0 + h_box, x0:x0 + w_box][take] = w_rgb[take]
        if hair_cov_img is not None:
            vis = tri_mask * float(np.clip((fn_z[ti] - 0.12) / 0.30, 0.0, 1.0))
            w_c = cv2.warpAffine(hair_cov_img[sy0:sy0 + sh, sx0:sx0 + sw], M, (w_box, h_box), flags=cv2.INTER_LINEAR,
                                 borderMode=cv2.BORDER_REFLECT_101)
            tk = vis > fhv_w[y0:y0 + h_box, x0:x0 + w_box]
            fhv_w[y0:y0 + h_box, x0:x0 + w_box][tk] = vis[tk]
            cov_uv[y0:y0 + h_box, x0:x0 + w_box][tk] = w_c[tk]

    # Optional side-view BiSeNet skin blend for cheeks/jaw/temple regions seen poorly from front
    if side_views:
        for sbgr, sparse, spts in side_views:
            if sbgr is None or not spts or "nasion" not in spts or "chin_bottom" not in spts and "menton" not in spts:
                continue
            s_rgb = cv2.cvtColor(sbgr, cv2.COLOR_BGR2RGB).astype(np.float32)
            sH, sW = sbgr.shape[:2]
            # Fit 2D scale/offset + yaw sign using nasion, pronasale, menton/chin_bottom, tragus
            p_nas = spts.get("nasion")
            p_tip = spts.get("pronasale")
            p_chin = spts.get("menton") or spts.get("pogonion")
            p_trag = spts.get("tragus")
            if not (p_nas and p_tip and p_chin):
                continue
            facing = -1.0 if (p_tip[0] < p_nas[0]) else 1.0  # -1 facing left (-X in image -> yaw -85 deg)
            yaw_rad = np.radians(82.0 * facing)
            Rs = np.array([[np.cos(yaw_rad), 0.0, np.sin(yaw_rad)], [0.0, 1.0, 0.0], [-np.sin(yaw_rad), 0.0, np.cos(yaw_rad)]])
            Vps = (Rs @ V_posed.T).T
            # Match vertical distance nasion(27)->menton(8) & X position of tragus/tip
            # Find posed iBUG points via mesh bounding landmarks
            v_span_y = max(0.05, float(V_posed[:, 1].max() - V_posed[:, 1].min()))
            h_2d = abs(float(p_chin[1]) - float(p_nas[1]))
            s_sc = h_2d / 0.118
            v_nas = Rs @ np.array([0.0, 0.024, 0.052])
            s_tx = float(p_nas[0]) - s_sc * v_nas[0]
            s_ty = float(p_nas[1]) + s_sc * v_nas[1]
            s_px = np.stack([s_sc * Vps[:, 0] + s_tx, -s_sc * Vps[:, 1] + s_ty], axis=1).astype(np.float32)
            s_keep = np.ones((sH, sW), dtype=np.float32)
            if sparse is not None and sparse.shape[:2] == (sH, sW):
                s_keep = np.isin(sparse, [1, 10, 7, 8]).astype(np.float32)
                s_keep = cv2.GaussianBlur(s_keep, (0, 0), 3.0)
            s_v0, s_v1, s_v2 = Vps[tris_v[:, 0]], Vps[tris_v[:, 1]], Vps[tris_v[:, 2]]
            s_fn = np.cross(s_v1 - s_v0, s_v2 - s_v0)
            s_fnz = (s_fn / (np.linalg.norm(s_fn, axis=1, keepdims=True) + 1e-12))[:, 2]
            for ti in range(len(tris_v)):
                if s_fnz[ti] < 0.45 or fn_z[ti] > 0.35 or mean_absx[ti] < 0.036 or mean_y[ti] < -0.075 or mean_y[ti] > 0.085:
                    continue
                a, b, c = tris_v[ti]
                if a in eyeball_set or b in eyeball_set or c in eyeball_set:
                    continue
                src_t = s_px[tris_v[ti]].astype(np.float32)
                dst_t = uv_px[tris_vt[ti]].astype(np.float32)
                if src_t[:, 0].min() < 2 or src_t[:, 0].max() >= sW - 2 or src_t[:, 1].min() < 2 or src_t[:, 1].max() >= sH - 2:
                    continue
                x0, y0, wb, hb = cv2.boundingRect(dst_t)
                sx0, sy0, sw, sh = cv2.boundingRect(src_t)
                if wb <= 1 or hb <= 1 or sw <= 1 or sh <= 1 or x0 < 0 or y0 < 0 or x0 + wb > UV_SZ or y0 + hb > UV_SZ:
                    continue
                M = cv2.getAffineTransform(src_t - np.array([[sx0, sy0]], dtype=np.float32), dst_t - np.array([[x0, y0]], dtype=np.float32))
                w_rgb = cv2.warpAffine(s_rgb[sy0:sy0 + sh, sx0:sx0 + sw], M, (wb, hb), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT_101)
                w_k = cv2.warpAffine(s_keep[sy0:sy0 + sh, sx0:sx0 + sw], M, (wb, hb), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_CONSTANT, borderValue=0)
                tmask = np.zeros((hb, wb), dtype=np.float32)
                cv2.fillConvexPoly(tmask, np.round(dst_t - np.array([[x0, y0]], dtype=np.float32)).astype(np.int32), 1.0)
                conf = tmask * w_k * float(np.clip((s_fnz[ti] - 0.35) / 0.45, 0.0, 1.0)) * 0.65
                cur_w = proj_w[y0:y0 + hb, x0:x0 + wb]
                take = conf > cur_w
                proj_w[y0:y0 + hb, x0:x0 + wb][take] = conf[take]
                proj_uv[y0:y0 + hb, x0:x0 + wb][take] = w_rgb[take]

    matched_1024 = cv2.resize(matched_rgb, (UV_SZ, UV_SZ), interpolation=cv2.INTER_AREA)
    if DEBUG_STAGES:
        cv2.imwrite(str(out_skin_path.parent / "stage_uv_proj.png"), cv2.cvtColor(np.clip(proj_uv, 0, 255).astype(np.uint8), cv2.COLOR_RGB2BGR))
        cv2.imwrite(str(out_skin_path.parent / "stage_uv_weight.png"), (np.clip(proj_w, 0, 1) * 255).astype(np.uint8))
    # Diffuse valid photo texels smoothly into small UV crevices (nose wings, mouth corners) so no flat patches show
    valid_m = proj_w > 0.35       # a texel must be properly observed (0.08 let feathered lash / iris pixels in)
    delighted = matched_1024.copy()
    if valid_m.sum() > 500:
        w0_f = valid_m.astype(np.float32)
        # fill sources: observed skin only. The lips stay as observed but do not bleed their colour into a removed
        # moustache or the corners around them (that read as a brown ring once the beard was taken out)
        lip_src = cv2.dilate(uv_region_mask(uvs, tris_v, tris_vt, ("Upper lip", "Lower lip"), UV_SZ).astype(np.float32),
                             cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (9, 9)))
        w0_src = w0_f * (1.0 - np.clip(lip_src, 0.0, 1.0)) if hair_cov_img is not None else w0_f
        filled_uv = proj_uv * w0_src[:, :, None]
        fine_num = gaussian_filter(filled_uv, sigma=(3.0, 3.0, 0.0))
        fine_den = gaussian_filter(w0_src, sigma=3.0)[:, :, None]
        # Fill tiny UV crevices (< 4 px wide) from neighbors, wider masked regions gently fall back to matched_1024
        blend_hole = np.clip(fine_den / 0.15, 0.0, 1.0)
        # larger unobserved patches (nose wings / sill / columella face away from the front camera) were filled
        # with the neutral base skin -> pale flat blotches. Fill them from the subject's own nearest observed skin
        # (multi-scale normalised convolution, push-pull style); the base skin is used only far from any observation.
        coarse = matched_1024.copy()
        got = np.zeros(w0_f.shape, np.float32)
        for sig in (40.0, 16.0, 6.0):
            num_s = gaussian_filter(filled_uv, sigma=(sig, sig, 0.0))
            den_s = gaussian_filter(w0_src, sigma=sig)[:, :, None]
            ok_s = np.clip(den_s[:, :, 0] / 0.05, 0.0, 1.0)
            coarse = coarse * (1.0 - ok_s[:, :, None]) + (num_s / np.maximum(den_s, 1e-4)) * ok_s[:, :, None]
            got = np.maximum(got, ok_s)
        hole_fill = np.where(fine_den > 1e-3, (fine_num / np.maximum(fine_den, 1e-3)) * blend_hole + coarse * (1.0 - blend_hole), coarse)
        proj_filled = np.where(valid_m[:, :, None], proj_uv, hole_fill)

        cov_w = np.clip(np.maximum(w0_f, np.clip(fine_den[:, :, 0] * 1.5, 0.0, 1.0)), 0.0, 1.0)
        num = gaussian_filter(proj_filled * cov_w[:, :, None], sigma=(28.0, 28.0, 0.0))
        den = np.maximum(gaussian_filter(cov_w, sigma=28.0), 1e-4)[:, :, None]
        local_low = num / den
        base_low = gaussian_filter(matched_1024, sigma=(28.0, 28.0, 0.0))
        delighted = np.clip(proj_filled - 0.55 * (local_low - base_low), 0.0, 255.0)
        # Phase 20 likeness: frequency-separated bake. A smiling photo's mid-frequency shading (raised-cheek bulges under
        # the eyes, deep nasolabial shadows, lid-crease shadows) reads as eye bags and age on a neutral head. Keep the
        # fine detail (pores, freckles, moles) fully, only ~30 % of the mid band, and rebuild the broad tone from the
        # smoothed skin colour; the lips keep their own mid band (their colour shape is identity).
        f_hi = gaussian_filter(proj_filled, sigma=(2.0, 2.0, 0.0))
        f_mid = gaussian_filter(proj_filled, sigma=(14.0, 14.0, 0.0))
        tone = local_low - 0.55 * (local_low - base_low)
        lip_uv = uv_region_mask(uvs, tris_v, tris_vt, ("Upper lip", "Lower lip"), UV_SZ)
        mid_keep = 0.30 + 0.70 * gaussian_filter(lip_uv, 4.0)[:, :, None]
        hi_band = proj_filled - f_hi
        mid_band = f_hi - f_mid
        low_band = f_mid - local_low
        nl_uv = gaussian_filter(uv_region_mask(uvs, tris_v, tris_vt, ("Nasolabial",), UV_SZ), 6.0)[:, :, None]
        hi_keep = 1.0 - 0.55 * nl_uv          # smile creases beside the nose are expression, not identity
        # eyelids / sockets: the excluded lash line is filled from darker lid-crease shading -> keep mostly the skin tone
        lid_uv = gaussian_filter(uv_region_mask(uvs, tris_v, tris_vt, ("Upper eyelid", "Lower eyelid", "Eye socket"), UV_SZ), 5.0)[:, :, None]
        low_band = low_band * (1.0 - 0.7 * lid_uv)
        mid_keep = mid_keep * (1.0 - 0.6 * lid_uv)
        delighted = np.clip(tone + 0.45 * low_band + mid_keep * mid_band + hi_keep * hi_band, 0.0, 255.0)
        proj_w = np.maximum(proj_w, np.clip(fine_den[:, :, 0] * 0.85, 0.0, 1.0))

    # Erode slightly then feather with smooth UV elliptical face mask so forehead/temple/nose borders vanish smoothly
    w_clip = np.clip(proj_w, 0.0, 1.0)
    w_eroded = cv2.erode(w_clip, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (3, 3)))
    blend_1024 = cv2.GaussianBlur(w_eroded, (0, 0), 11.0)
    yy_u, xx_u = np.mgrid[0:UV_SZ, 0:UV_SZ].astype(np.float32) / float(UV_SZ)
    ell = ((xx_u - 0.50) / 0.195) ** 2 + ((yy_u - 0.52) / 0.225) ** 2
    uv_ell = np.clip(1.0 - np.clip((ell - 0.65) / 0.40, 0.0, 1.0), 0.0, 1.0)
    blend_1024 = cv2.GaussianBlur(blend_1024 * uv_ell, (0, 0), 6.0)
    delighted_2048 = cv2.resize(delighted, (bw, bh), interpolation=cv2.INTER_CUBIC)
    blend_2048 = cv2.resize(blend_1024, (bw, bh), interpolation=cv2.INTER_LINEAR)[:, :, None]
    final_rgb = matched_rgb * (1.0 - blend_2048) + delighted_2048 * blend_2048
    # Phase 20 micro detail: the colour bake runs at 1024 and is upsampled, but the photo resolves more than that on the
    # face (pores, freckles, fine lines). Bake the photo's fine detail (high-pass, ~1.6 photo px) directly at atlas
    # resolution and add it where the photo observed the skin; damped on the lids and beside the nose (expression lines).
    hp_src = rgb_img - cv2.GaussianBlur(rgb_img, (0, 0), 1.6)
    uv_hp = np.stack([uvs[:, 0] * bw, (1.0 - uvs[:, 1]) * bh], axis=1).astype(np.float32)
    hp_uv = np.zeros((bh, bw, 3), np.float32)
    hp_w = np.zeros((bh, bw), np.float32)
    for ti in range(len(tris_v)):
        a, b, c = tris_v[ti]
        if a in eyeball_set or b in eyeball_set or c in eyeball_set:
            continue
        if fn_z[ti] < 0.25 or mean_z[ti] < 0.006 or mean_y[ti] < -0.072 or mean_y[ti] > 0.095 or mean_absx[ti] > 0.072:
            continue
        src_tri = px_pts[tris_v[ti]].astype(np.float32)
        dst_tri = uv_hp[tris_vt[ti]].astype(np.float32)
        if src_tri[:, 0].min() < 2 or src_tri[:, 0].max() >= W_img - 2 or src_tri[:, 1].min() < 2 or src_tri[:, 1].max() >= H_img - 2:
            continue
        x0, y0, w_box, h_box = cv2.boundingRect(dst_tri)
        sx0, sy0, sw, sh = cv2.boundingRect(src_tri)
        if w_box <= 1 or h_box <= 1 or sw <= 1 or sh <= 1 or x0 < 0 or y0 < 0 or x0 + w_box > bw or y0 + h_box > bh:
            continue
        M = cv2.getAffineTransform(src_tri - np.float32([[sx0, sy0]]), dst_tri - np.float32([[x0, y0]]))
        w_rgb = cv2.warpAffine(hp_src[sy0:sy0 + sh, sx0:sx0 + sw], M, (w_box, h_box), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REFLECT_101)
        w_k = cv2.warpAffine(keep_photo[sy0:sy0 + sh, sx0:sx0 + sw], M, (w_box, h_box), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_CONSTANT, borderValue=0)
        tri_mask = np.zeros((h_box, w_box), np.float32)
        cv2.fillConvexPoly(tri_mask, np.round(dst_tri - np.float32([[x0, y0]])).astype(np.int32), 1.0)
        conf = tri_mask * w_k * float(np.clip((fn_z[ti] - 0.25) / 0.35, 0.0, 1.0))
        take = conf > hp_w[y0:y0 + h_box, x0:x0 + w_box]
        hp_w[y0:y0 + h_box, x0:x0 + w_box][take] = conf[take]
        hp_uv[y0:y0 + h_box, x0:x0 + w_box][take] = w_rgb[take]
    hp_gain = np.clip((hp_w - 0.35) / 0.4, 0.0, 1.0)
    damp = 1.0 - 0.7 * cv2.resize(gaussian_filter(uv_region_mask(uvs, tris_v, tris_vt, ("Upper eyelid", "Lower eyelid", "Eye socket", "Nasolabial"), 512), 2.0), (bw, bh))
    final_rgb = final_rgb + 0.9 * hp_uv * (hp_gain * damp)[:, :, None] * blend_2048
    if DEBUG_STAGES:
        cv2.imwrite(str(out_skin_path.parent / "stage_hp_detail.png"), np.clip(128 + 2.0 * hp_uv[..., ::-1], 0, 255).astype(np.uint8))
    relief_gain = float(os.environ.get("CC_PHOTO_RELIEF_GAIN", "0"))
    if relief_gain > 0.0:
        relief_conf = np.clip(hp_gain * damp * blend_2048[..., 0], 0.0, 1.0)
        texel_mm = mesh_texel_size_mm(V_posed, tris_v, uvs, tris_vt, (bh, bw))
        write_photo_relief(out_skin_path.parent, hp_uv, relief_conf, texel_mm, relief_gain)
        install_normal_map(out_skin_path.parent / "head.mtl", "photo_relief_normal.png")
    out_skin_path.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(np.clip(np.round(final_rgb), 0, 255).astype(np.uint8)).save(out_skin_path)
    # provenance: R = skin observed in the photo, G = skin inferred under facial hair, B = not observed (base skin)
    observed = np.clip(cv2.resize(blend_1024, (UV_SZ, UV_SZ)) * np.clip(proj_w, 0, 1), 0.0, 1.0)
    cov_vis = np.where(fhv_w > 0.15, cov_uv, 0.0).astype(np.float32)
    if hair_cov_img is not None:
        # fill the coverage a little into texels the front camera saw obliquely (jaw sides) and smooth to ~2 mm
        num = gaussian_filter(cov_vis * (fhv_w > 0.15), 6.0)
        den = gaussian_filter((fhv_w > 0.15).astype(np.float32), 6.0)
        cov_vis = np.where(den > 0.25, num / np.maximum(den, 1e-4), 0.0).astype(np.float32)
        # texels the front camera never saw (under the jaw, behind the jaw angle): unobserved is not clean shaven, so
        # the coverage continues from the nearest observed texels (normalised convolution, ~7 mm reach) and is
        # marked inferred in the provenance map; observed texels keep their measured value, cheeks included
        seen = (fhv_w > 0.15).astype(np.float32)
        num2 = gaussian_filter(cov_vis * seen, 22.0)
        den2 = gaussian_filter(seen, 22.0)
        ext = np.where(den2 > 0.04, num2 / np.maximum(den2, 1e-4), 0.0) * np.clip((0.5 - den) / 0.5, 0.0, 1.0)
        cov_ext = gaussian_filter(np.where(seen > 0, cov_vis, np.maximum(cov_vis, ext)), 2.5).astype(np.float32)
        unseen_fill = np.clip(cov_ext - cov_vis, 0.0, 1.0)
        cov_vis = cov_ext
    else:
        unseen_fill = np.zeros_like(cov_vis)
    inferred = np.clip(np.clip(cov_vis * 1.4, 0.0, 1.0) * np.clip(gaussian_filter((fhv_w > 0.15).astype(np.float32), 3.0) * 1.5, 0.0, 1.0)
                       + unseen_fill * 1.4, 0.0, 1.0)
    prov = np.stack([observed * (1.0 - inferred), inferred, 1.0 - np.clip(observed + inferred, 0.0, 1.0)], -1)
    Image.fromarray((prov * 255).round().astype(np.uint8)).save(out_skin_path.parent / "skin_provenance.png")
    if hair_cov_img is not None:
        Image.fromarray((np.clip(cov_vis, 0, 1) * 255).round().astype(np.uint8)).save(out_skin_path.parent / "beard_coverage.png")

    # Extract Iris RGB, Brow Eumelanin, and Hair Eumelanin/Pheomelanin priors
    iris_pts = []
    for c0, ring in ((468, (469, 470, 471, 472)), (473, (474, 475, 476, 477))):
        for r_i in ring:
            p = 0.5 * (lms_px[c0, :2] + lms_px[r_i, :2])
            ix, iy = int(round(p[0])), int(round(p[1]))
            if 1 <= ix < W_img - 1 and 1 <= iy < H_img - 1:
                iris_pts.append(rgb_img[iy - 1:iy + 2, ix - 1:ix + 2].reshape(-1, 3))
    if iris_pts:
        ir = np.median(np.vstack(iris_pts), axis=0) / 255.0
        # Normalize tint around 1.0 while keeping iris hue (hazel/blue/green/brown)
        ir_mean = max(float(ir.mean()), 0.08)
        iris_tint = np.clip((ir / ir_mean) * np.array([1.0, 0.98, 0.95]), 0.55, 1.38).tolist()
        iris_bright = float(np.clip(0.55 + 0.95 * ir_mean, 0.62, 1.05))
    else:
        iris_tint = [1.0, 1.0, 1.0]
        iris_bright = 0.80

    # Brow darkness sample inside left/right brow polygon
    bm_bin = (brow_mask > 128)
    if bm_bin.sum() > 20:
        brow_rgb = np.percentile(rgb_img[bm_bin], 10, axis=0) / 255.0   # the hairs, not the skin between them
        brow_l = float(brow_rgb @ np.array([0.2126, 0.7152, 0.0722]))
        brow_eu = float(np.clip(9.2 - brow_l * 10.5, 2.2, 8.8))
    else:
        brow_eu = 6.4

    # Crown hair sample just above forehead landmark 10
    fh = lms_px[10, :2]
    chin = lms_px[152, :2]
    up_vec = fh - chin
    crown_pt = fh + up_vec * 0.24
    hx, hy = int(round(crown_pt[0])), int(round(crown_pt[1]))
    hr = max(4, int(round(iod * 0.10)))
    hpatch = rgb_img[max(0, hy - hr):min(H_img, hy + hr), max(0, hx - hr):min(W_img, hx + hr)]
    if hpatch.size > 30:
        h_rgb = np.median(hpatch.reshape(-1, 3), axis=0) / 255.0
        h_l = float(h_rgb @ np.array([0.2126, 0.7152, 0.0722]))
        hair_eu = float(np.clip(10.0 - h_l * 12.0, 1.2, 9.5))
        warmth = float(max(0.0, (h_rgb[0] - h_rgb[2]) / max(h_l, 0.05)))
        hair_pheo = float(np.clip(0.20 + warmth * 1.4, 0.15, 2.1))
    else:
        hair_eu, hair_pheo = 7.5, 0.35

    return iris_tint, iris_bright, brow_eu, hair_eu, hair_pheo


def rodrigues(rv: np.ndarray) -> np.ndarray:
    R, _ = cv2.Rodrigues(rv.astype(np.float64))
    return R


VIEW_ROUTING = os.environ.get("CC_VIEW_ROUTING", "on")   # off: no pose check of the input photos (before phase 3)


def flame_mean_landmarks() -> np.ndarray:
    """the 68 landmarks of the generic FLAME mean face (the rigid pose of photo_view)"""
    import pickle
    install_chumpy_shim()
    fd = pickle.load(open(flame_model("generic_model.pkl"), "rb"), encoding="latin1")
    vt, F = np.asarray(fd["v_template"], np.float64), np.asarray(fd["f"], np.int64)
    e = np.load(LMK_EMB, allow_pickle=True, encoding="latin1").item()
    lf = np.asarray(e["full_lmk_faces_idx"]).reshape(-1).astype(np.int64)
    return np.einsum("lk,lkc->lc", np.asarray(e["full_lmk_bary_coords"]).reshape(-1, 3), vt[F[lf]])


def check_views(slots: dict) -> tuple[dict, dict | None]:
    """photo_view on every input photo ({'front': path, 'left': path|None, ...}) -> (report, front rejection or None).
    The report keeps each photo's cc_photo_view_v1 record and its route; a rejected side photo is marked unused."""
    import time
    import photo_view
    t0 = time.perf_counter()
    L3 = flame_mean_landmarks()
    rep = {"schema": photo_view.SCHEMA, "views": {}, "warnings": []}
    for slot, path in slots.items():
        if path is None:
            continue
        t1 = time.perf_counter()
        bgr, lms, _, err = detect_face(path)
        t_mp = time.perf_counter() - t1
        if bgr is None:
            bgr = cv2.imread(str(path))
        rec = photo_view.observe(bgr, lms[MP_TO_IBUG68, :2] if lms is not None else None, L3)
        rec["source"] = str(path)
        rec.setdefault("timing_s", {})["mediapipe"] = round(t_mp, 3)
        r = photo_view.route(rec, "aux" if slot.startswith("aux") else slot)
        rec["route"] = r
        rep["views"][slot] = rec
        if r["message"]:
            (rep["warnings"] if r["accept"] else rep.setdefault("rejected", [])).append(f"{slot}: {r['message']}")
            print(f"photo view [{slot}]: {r['code']}: {r['message']}", file=sys.stderr)
        else:
            print(f"photo view [{slot}]: {rec.get('view_class')} (yaw {rec.get('yaw_deg', float('nan')):+.1f} deg)",
                  file=sys.stderr)
    lv, rv = rep["views"].get("left"), rep["views"].get("right")
    if lv and rv and lv["route"]["accept"] and rv["route"]["accept"] and lv.get("view_class") == rv.get("view_class") \
            and lv.get("view_class", "").startswith("profile_"):
        dup = "right" if lv["view_class"] == "profile_left" else "left"     # keep the photo that is in its own slot
        msg = (f"Both side photos show the subject's {lv['view_class'][8:]} side; the {dup} profile photo is left out "
               f"(a second photo of the same side adds no new view).")
        rep["views"][dup]["route"] = {"accept": False, "code": "duplicate_side", "message": msg}
        rep.setdefault("rejected", []).append(f"{dup}: {msg}")
        print(f"photo view [{dup}]: duplicate_side: {msg}", file=sys.stderr)
    rep["timing_s"] = round(time.perf_counter() - t0, 3)
    fr = rep["views"].get("front", {}).get("route")
    return rep, (fr if fr is not None and not fr["accept"] else None)


AUX_LAMBDA = float(os.environ.get("CC_AUX_LAMBDA", "0.25"))        # weight of an extra view's landmarks vs the front's
AUX_TAU = float(os.environ.get("CC_AUX_TAU", "0.15"))              # landmark visible if its surface normal z > tau
AUX_CONTOUR = os.environ.get("CC_AUX_CONTOUR", "near")             # jaw contour in extra views: near / all / none
AUX_GATE = os.environ.get("CC_AUX_GATE", "on")                     # off: accept every fitted extra view (research)
AUX_MAX_RMS_IOD = float(os.environ.get("CC_AUX_MAX_RMS_IOD", "0.10"))   # per-view visible-landmark RMS / eye distance
AUX_SET = os.environ.get("CC_AUX_SET", "all")                       # all / inner (no brows, no contour)
AUX_MAX_YAW_DIFF = 25.0                                           # fitted camera yaw vs the observed yaw (deg)


def fit_aux_stage(aux_views, qx, res_joint, lb, ub, ib, K, L_T, L_S, L_E, T_T, T_S, w_lmk, expr_reg, iod_front, obs2d,
                  landmarks3d, aux_fixed) -> dict:
    """Stage 2d (aux_views.py): extra photos as perspective cameras on the shared identity. Gate (observable only): the
    front landmark RMS may not rise more than 10 % + 0.5 px; each view's visible-landmark RMS must stay under
    AUX_MAX_RMS_IOD x its eye distance and its fitted yaw within 25 deg of the observed yaw; failing views are dropped
    and the rest refitted once; with none left the front-only fit stands. Accepted views go into aux_fixed."""
    import time
    import aux_views as av
    t0 = time.perf_counter()
    rep = {"schema": av.SCHEMA, "settings": {"lambda": AUX_LAMBDA, "tau": AUX_TAU, "contour": AUX_CONTOUR, "gate": AUX_GATE,
                                             "max_rms_iod": AUX_MAX_RMS_IOD}, "views": [], "accepted": False}

    def front_rms(q):
        px, _ = project_persp((rodrigues(q[1:4]) @ landmarks3d(q).T).T, np.exp(q[0]), float(np.exp(q[6])), q[4], q[5])
        return float(np.sqrt(np.mean(np.sum((px - obs2d) ** 2, axis=1))))
    L3 = L_T + L_S @ qx[ib:ib + K]
    views = []
    for path, rec in aux_views:
        v = {"name": Path(path).name, "source": str(path)}
        bgr, lms, _, err = detect_face(Path(path))
        if bgr is None:
            v.update(used=False, reason=err); rep["views"].append(v); continue
        H, W = bgr.shape[:2]
        obs = lms[MP_TO_IBUG68, :2].astype(np.float64)
        if rec is None:                                      # view routing off: observe the pose here (no SCRFD)
            import photo_view
            rec = photo_view.observe(bgr, obs, flame_mean_landmarks(), scrfd=None)
        yaw0 = float(rec.get("yaw_deg") or 0.0)
        f = 2.5 * float(max(H, W))
        iod = float(np.linalg.norm(obs[45] - obs[36]))       # outer eye corners: the front's iod_px definition
        fh = float(np.linalg.norm(obs[8] - obs[27]))         # nasion -> chin: the yaw-invariant scale
        v.update(image_size=[W, H], f_px=f, iod_px=iod, face_height_px=fh, observed_yaw_deg=yaw0, view_class=rec.get("view_class"))
        views.append({"obs": obs, "f": f, "iod": iod, "fh": fh, "yaw0": yaw0, "rep": v,
                      "cam": av.init_camera(L3, obs, f, np.radians(yaw0))})
        rep["views"].append(v)
    model = dict(L_T=L_T, L_S=L_S, L_E=L_E, T_T=T_T, T_S=T_S, w_lmk=w_lmk, expr_reg=expr_reg)
    before = front_rms(qx)
    rep["front_rms_px_before"] = before
    live = list(views)
    for attempt in range(2):
        if not live:
            break
        fv = [{"obs": v["obs"], "f": v["f"], "cam": v["cam"]} for v in live]
        fh_front = float(np.linalg.norm(obs2d[8] - obs2d[27]))
        lam = [AUX_LAMBDA * fh_front / max(v["fh"], 1e-6) for v in live]   # each view's pixels -> the front's scale
        q, out = av.fit(model, {"res": res_joint, "q": qx, "lb": lb, "ub": ub, "ib": ib, "K": K}, fv,
                        tau=AUX_TAU, contour=AUX_CONTOUR, lam_per_view=lam,
                        drop=(list(range(0, 27)) if AUX_SET == "inner" else None))
        after = front_rms(q)
        bad = []
        for v, o in zip(live, out):
            r = o["rms_px"] / max(v["iod"], 1e-6) if o["rms_px"] is not None else np.inf
            dyaw = abs(o["yaw_deg"] - v["yaw0"])
            v["rep"].update(fitted_yaw_deg=o["yaw_deg"], rms_px=o["rms_px"], rms_iod=r, n_visible=o["n_visible"],
                            yaw_diff_deg=dyaw)
            v["fit"] = o
            if AUX_GATE != "off" and (r > AUX_MAX_RMS_IOD or dyaw > AUX_MAX_YAW_DIFF):
                bad.append(v)
        front_ok = AUX_GATE == "off" or after <= 1.10 * before + 0.5
        rep["front_rms_px_after"] = after
        if front_ok and not bad:
            rep["accepted"] = True
            rep["q"] = q
            for v, l_ in zip(live, lam):
                v["rep"]["used"] = True
                aux_fixed.append({"cam": v["fit"]["cam"], "psi": v["fit"]["psi"], "obs": v["obs"], "f": v["f"],
                                  "vis": v["fit"]["vis"], "lam": l_})
            break
        for v in bad:
            v["rep"].update(used=False, reason=f"gate: rms/iod {v['rep']['rms_iod']:.3f}, yaw diff {v['rep']['yaw_diff_deg']:.1f}")
        if not front_ok:
            for v in live:
                v["rep"].update(used=False, reason=f"gate: front landmark RMS {before:.2f} -> {after:.2f} px")
            break
        drop_ids = {id(v) for v in bad}
        live = [v for v in live if id(v) not in drop_ids]
    rep["n_used"] = len(aux_fixed)
    rep["timing_s"] = round(time.perf_counter() - t0, 2)
    print("aux views:", json.dumps({k: v for k, v in rep.items() if k != "q"}, default=float), file=sys.stderr)
    return rep


def write_rejection(out_dir: Path, meta_name: str, rej: dict, rep: dict) -> dict:
    """a refused input: an ok=false meta with the reason (the app shows 'error'; nothing is built or replaced)"""
    out_dir.mkdir(parents=True, exist_ok=True)
    res = {"ok": False, "error": rej["message"], "code": rej["code"], "photo_views": rep}
    (out_dir / meta_name).write_text(json.dumps(res, indent=2))
    print(json.dumps({"ok": False, "error": rej["message"], "code": rej["code"]}, indent=2), file=sys.stderr)
    return res


def detect_photo_only(front_path: Path, out_dir: Path) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    if VIEW_ROUTING != "off":
        rep, rej = check_views({"front": front_path})
        if rej is not None:
            return write_rejection(out_dir, "detect_meta.json", rej, rep)
    bgr, lms, _, err = detect_face(front_path)
    if bgr is None:
        return {"ok": False, "error": err}
    h_img, w_img = bgr.shape[:2]
    pts68 = lms[MP_TO_IBUG68, :2].tolist()
    meta = {
        "ok": True,
        "front_photo": str(front_path.resolve()),
        "img_width": int(w_img),
        "img_height": int(h_img),
        "landmarks_68_px": [[float(x), float(y)] for x, y in pts68],
    }
    with open(out_dir / "detect_meta.json", "w") as f:
        json.dump(meta, f, indent=2)
    print(json.dumps(meta, indent=2))
    return meta


DEBUG_STAGES = bool(int(__import__("os").environ.get("FB_PHOTO_DEBUG", "0")))
STAGE_DUMP = __import__("os").environ.get("CC_STAGE_DUMP", "0") == "1"   # research: per-stage neutrals
RBF_CAP_M = float(__import__("os").environ.get("FB_RBF_CAP_MM", "0")) / 1000.0   # 0 disables the landmark warp


def write_flame_obj(path: Path, V: np.ndarray, F: np.ndarray) -> None:
    with open(path, "w") as f:
        for v in V:
            f.write(f"v {v[0]:.6f} {v[1]:.6f} {v[2]:.6f}\n")
        for t in F:
            f.write(f"f {t[0] + 1} {t[1] + 1} {t[2] + 1}\n")


def write_obj_like(path: Path, V: np.ndarray) -> None:
    """the studio head topology (NEUTRAL_OBJ) with new vertex positions"""
    lines, vi = [], 0
    for line in open(NEUTRAL_OBJ):
        if line.startswith("v "):
            lines.append(f"v {V[vi][0]:.6f} {V[vi][1]:.6f} {V[vi][2]:.6f}\n"); vi += 1
        elif not line.startswith("mtllib") and not line.startswith("usemtl"):
            lines.append(line)
    path.write_text("".join(lines))


def uv_region_mask(uvs, tris_v, tris_vt, names, size) -> np.ndarray:
    """UV-space mask (size x size, float 0/1) of the studio-head triangles in the given anatomical regions"""
    regp = asset("heads/neutral_studio_regions.json")
    m = np.zeros((size, size), np.float32)
    if not regp.exists():
        return m
    reg = json.load(open(regp))
    ids = [reg["names"].index(n) for n in names if n in reg["names"]]
    vr = np.asarray(reg["vertex_region"])
    sel = np.isin(vr[tris_v[:, 0]], ids)
    uv_px = np.stack([uvs[:, 0] * size, (1.0 - uvs[:, 1]) * size], axis=1)
    for t in np.nonzero(sel)[0]:
        cv2.fillConvexPoly(m, np.round(uv_px[tris_vt[t]]).astype(np.int32), 1.0)
    return m


def landmark_brow_mask(bgr, lms, iod_px):
    """Estimate only skin (1) and brows (2, 3) for unparsed photos, never for UV exclusion."""
    gray = cv2.cvtColor(bgr, cv2.COLOR_BGR2GRAY)
    labels = np.zeros_like(gray)
    for label, ids in enumerate(BROW_RIBBONS, 2):
        polygon = np.round(lms[ids, :2]).astype(np.int32)
        # Sample the same strip just above the brow for a local skin reference.
        ribbon = np.zeros_like(gray)
        offset = np.array([0, round(0.12 * iod_px)], np.int32)
        cv2.fillPoly(ribbon, [polygon - offset], 1)
        skin = gray[ribbon != 0]
        labels[ribbon != 0] = 1
        ribbon.fill(0)
        cv2.fillPoly(ribbon, [polygon], 1)
        band = gray[ribbon != 0]
        if min(skin.size, band.size) < 20:
            return None
        light = np.median(skin)
        dark = np.percentile(band, 20)
        if light - dark < 0.1 * 255:
            return None  # avoid interpreting flat skin or weak shadows as hair
        labels[(ribbon != 0) & (gray < (light + dark) / 2)] = label
    return labels


def appearance_hints(alignment_dir, al_views: dict, front_bgr: np.ndarray, front_parse, iod_px: float, lms=None) -> dict:
    """Hair hints from parsed views and brow fullness from parsing or frontal landmarks."""
    out = {}
    if alignment_dir is None:
        al_views = {}
    hair_px, views = [], {}
    for name, v in al_views.items():
        try:
            img = cv2.imread(str(alignment_dir / v["image"]))
            lab = np.array(Image.open(alignment_dir / v["parsing"]))
            lab = lab[..., 0] if lab.ndim == 3 else lab
        except Exception:
            continue
        if img is None or lab.shape[:2] != img.shape[:2]:
            continue
        views[name] = (img, lab, v.get("points", {}))
        m = cv2.erode((lab == 17).astype(np.uint8), np.ones((5, 5), np.uint8)).astype(bool)
        if m.sum() > 500:
            px = img[m][:, ::-1].astype(np.float64) / 255.0
            hair_px.append(px[np.random.default_rng(0).choice(len(px), min(len(px), 40000), replace=False)])
    if hair_px:
        px = np.concatenate(hair_px)
        lum = px @ np.array([0.2126, 0.7152, 0.0722])
        px, lum = px[(lum > np.percentile(lum, 5)) & (lum < np.percentile(lum, 97))], lum[(lum > np.percentile(lum, 5)) & (lum < np.percentile(lum, 97))]
        base = np.median(px, axis=0)
        bl = float(base @ np.array([0.2126, 0.7152, 0.0722]))
        out["hair_eumelanin"] = float(np.clip(10.0 - bl * 12.0, 1.2, 9.5))
        warm = (px[:, 0] - px[:, 2]) / np.maximum(lum, 0.03)
        out["hair_pheomelanin"] = float(np.clip(0.20 + float(np.median(warm)) * 1.4, 0.15, 2.1))
        hl = warm > np.percentile(warm, 50) + 0.35          # clearly redder than the typical strand: highlights
        frac = float(hl.mean())
        if frac > 0.05:
            hpx = np.median(px[hl], axis=0)
            out["hair_highlight_fraction"] = float(np.clip(frac, 0.0, 0.6))
            # lighter than the base by their measured luminance ratio (the absolute mapping put auburn strands at near-black)
            hl_l = float(hpx @ np.array([0.2126, 0.7152, 0.0722]))
            out["hair_highlight_eumelanin"] = float(np.clip(out["hair_eumelanin"] - 3.0 * (hl_l / max(bl, 0.02) - 1.0) - 1.5, 2.0, 8.0))
            out["hair_highlight_pheomelanin"] = float(np.clip(0.2 + float(np.median(warm[hl])) * 1.4, 0.3, 3.0))
    # hairstyle hint from the side views (BiSeNet parses only a crop around the head, so the back view rarely shows the
    # tail): hair continuing well below the earlobe as a narrow band = tied (ponytail); as a wide sheet = loose long;
    # ending above the earlobe in every side view = short. No confident evidence = no hint (the app keeps the style).
    votes = []
    for name in ("left", "right"):
        if name not in views:
            continue
        img, lab, pts = views[name]
        if "ear_bottom" not in pts or "glabella" not in pts:
            continue
        hair = lab == 17
        ys = np.nonzero(hair.any(axis=1))[0]
        if len(ys) < 50:
            continue
        eb = int(pts["ear_bottom"]["y"])
        head_w = float(hair[int(pts["glabella"]["y"])].sum()) or 1.0
        below = [hair[y].sum() for y in range(eb + int(0.1 * head_w), ys.max() + 1)]
        ext = (ys.max() - eb) / head_w
        if ys.max() < eb:
            votes.append("pixie_short")
        elif ext > 0.25 and below and float(np.median(below)) < 0.35 * head_w:
            votes.append("ponytail_low")
        elif ext > 0.25 and below and float(np.median(below)) > 0.7 * head_w:
            votes.append("long_straight_layered")
        out.setdefault("hair_side_evidence", []).append({"view": name, "extent_below_ear_over_head": float(ext),
                                                         "median_width_below_over_head": float(np.median(below) / head_w) if below else 0.0})
    if votes and all(v == votes[0] for v in votes):
        out["hair_style_hint"] = votes[0]
    if front_parse is None and lms is not None:
        front_parse = landmark_brow_mask(front_bgr, lms, iod_px)
    # brows: vertical thickness of the parsed brows relative to the eye span; fullness from their contrast to skin
    if front_parse is not None and front_parse.shape[:2] == front_bgr.shape[:2]:
        th = []
        for cls in (2, 3):
            m = front_parse == cls
            cols = np.nonzero(m.any(axis=0))[0]
            if len(cols) > 10:
                th.append(float(np.median([m[:, c].sum() for c in cols[len(cols) // 5: -len(cols) // 5 or None]])))
        if th:
            ratio = float(np.mean(th)) / max(iod_px, 1.0)
            out["brow_thickness"] = float(np.clip(0.96 * ratio / 0.050, 0.55, 1.7))   # 0.050 IOD ~ the generator's default band
            out["brow_thickness_over_iod"] = ratio
            brow = np.isin(front_parse, [2, 3]); skin = front_parse == 1
            if brow.sum() > 50 and skin.sum() > 500:
                g = cv2.cvtColor(front_bgr, cv2.COLOR_BGR2GRAY).astype(np.float64) / 255.0
                contrast = float(np.median(g[skin]) - np.percentile(g[brow], 30))
                out["brow_density"] = float(np.clip(0.9 + contrast * 2.2, 0.8, 1.9))
    return out


def build_side_targets(side_views_data, F, side_names=None) -> list:
    """Side-view fit targets from the Photo Workspace (alignment.json points + BiSeNet parsing): facing direction, the
    named profile points (px) and the face's forward contour per image row (the profile silhouette)."""
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import photo_points as pp
    out = []
    for k, (sbgr, sparse, spts) in enumerate(side_views_data):
        if sparse is None or not all(n in spts for n in ("nasion", "pronasale", "menton")):
            continue
        import fit_silhouette as fsil
        if not fsil.is_profile(sparse):
            print(f"side view {k}: both eyes visible (three-quarter view), not used as a profile", file=sys.stderr)
            continue
        face = np.isin(sparse, pp.FACE)
        import profile_observations as pobs
        if (sparse == pp.NOSE).sum() < pobs.NOSE_MIN_AREA * face.sum():
            # the parse lost the front of the face: its edge runs across the cheek and would bend the head to that line
            print(f"side view {k}: no nose in the face parse, not used as a profile", file=sys.stderr)
            continue
        facing = "right" if spts["pronasale"][0] > spts.get("tragus", (spts["nasion"][0] - 1, 0))[0] else "left"
        dirn = 1 if facing == "right" else -1
        fr = pp._rows_front(face, dirn)
        ok = ~np.isnan(fr)
        if ok.sum() < 50:
            continue
        rows = np.nonzero(ok)[0].astype(np.float64)
        h = abs(spts["menton"][1] - spts["nasion"][1])
        y_lo = spts.get("glabella", spts["nasion"])[1] - 0.15 * h
        y_hi = spts["menton"][1] - 0.03 * h
        out.append({"name": f"side{k}", "facing": facing, "parse": sparse, "view_index": k, "view": side_names[k] if side_names else "",
                    "pts": {n: np.asarray(v, dtype=np.float64) for n, v in spts.items()},
                    "rows": rows, "front": fr[ok], "y_lo": y_lo, "y_hi": y_hi, "w_curve": 0.55, "ear": ""})
    return out


CRANIUM_FIT = __import__("os").environ.get("FB_CRANIUM_FIT", "1") != "0"
FACE_OUTLINE_FIT = __import__("os").environ.get("FB_FACE_OUTLINE_FIT", "1") != "0"
W_OUTLINE = 0.35        # per row target, px; the 68 landmarks weigh ~1 each
# Learned identity prior (--identity-prior): the shape regulariser pulls toward the prior instead of the mean face.
IDENTITY_FUSION = os.environ.get("CC_IDENTITY_FUSION", "on") != "off"     # several photos -> one identity (identity_fusion.py)
PRIOR_WEIGHT = float(os.environ.get("CC_IDENTITY_PRIOR_WEIGHT", "4.0"))
PRIOR_MAX_COEFF = 8.0
JAW_FIT_MODE = os.environ.get("CC_JAW_FIT", "auto").lower()     # auto (open-mouth photos), on, off
# A turned head degrades the 2D landmarks (MediaPipe's contour, brows and far eye are guessed past ~30 deg) while the
# learned identity estimate degrades far less, so the prior's weight grows with head yaw: x(1 + gain * sin^2 yaw).
# Frontal photos are unchanged. 0 disables. See docs/research/identity-generalization.md.
PRIOR_YAW_GAIN = float(os.environ.get("CC_PRIOR_YAW_GAIN", "4.0"))


def prior_yaw_gain(yaw_rad: float, gain: float = PRIOR_YAW_GAIN) -> float:
    """multiplier of the identity-prior regulariser for a head turned by yaw_rad (1 when frontal or gain <= 0)"""
    if not np.isfinite(yaw_rad) or gain <= 0:
        return 1.0
    return 1.0 + gain * float(np.sin(yaw_rad) ** 2)
JAW_OPEN_GATE = 0.08    # MediaPipe jawOpen; below it photo_lip_correction treats the mouth as closed
JAW_MAX_RAD = 0.45      # ~26 deg, a wide-open mouth   # |coefficient| in FLAME std units; larger is not a face the shape space describes


def load_identity_prior(path: Path, vt: np.ndarray, S: np.ndarray, gen_fd) -> tuple:
    """A learned identity estimate for the fit (schema cc_identity_prior_v1, written by an offline estimator such as
    MICA): {"schema", "model": "generic_flame2020", "shape": [<= 300 FLAME-2020 generic shape coefficients]}.

    The prior mesh V_p = generic template + generic shapedirs @ shape is re-expressed in the basis being fitted (the
    gender model's first N PCs): beta_p = least squares of (V_p - vt) on S, and the remainder D = V_p - vt - S beta_p
    (the prior's components beyond N, plus any template difference between the gender and generic models) is kept as a
    fixed offset of the template. vt + D + S beta_p equals V_p exactly, so nothing is copied across bases blindly.
    Returns (beta_p, D, report), or (None, None, report) with the reason; the caller then fits without a prior."""
    import hashlib
    rep = {"used": False, "path": str(path)}
    try:
        raw = Path(path).read_bytes()
        d = json.loads(raw)
        if d.get("schema") != "cc_identity_prior_v1":
            raise ValueError(f"schema {d.get('schema')!r}")
        if d.get("model") != "generic_flame2020":
            raise ValueError(f"model {d.get('model')!r} (only generic_flame2020)")
        c = np.asarray(d.get("shape", []), dtype=np.float64).ravel()
        n_gen = int(np.asarray(gen_fd["shapedirs"]).shape[2]) - 100      # FLAME 2020: 300 shape + 100 expression
        if not (S.shape[2] <= len(c) <= n_gen):
            raise ValueError(f"{len(c)} coefficients (need {S.shape[2]}..{n_gen})")
        if not np.all(np.isfinite(c)) or np.abs(c).max() > PRIOR_MAX_COEFF:
            raise ValueError("coefficients non-finite or beyond the shape space")
    except Exception as e:
        rep["fallback"] = f"invalid identity prior: {e}"[:300]
        return None, None, rep
    sd_g = np.asarray(gen_fd["shapedirs"], dtype=np.float64)[:, :, :len(c)]
    V_p = np.asarray(gen_fd["v_template"], dtype=np.float64) + sd_g @ c
    A = S.reshape(-1, S.shape[2])
    beta_p = np.linalg.lstsq(A, (V_p - vt).ravel(), rcond=None)[0]
    D = V_p - vt - S @ beta_p
    # sha256 = the file; coeff_sha256 = the coefficient vector alone (the file also holds timings, so two runs with
    # identical coefficients have different file hashes)
    rep.update({"used": True, "source": str(d.get("source", ""))[:200], "sha256": hashlib.sha256(raw).hexdigest(),
                "coeff_sha256": hashlib.sha256(np.ascontiguousarray(c, dtype="<f8").tobytes()).hexdigest(),
                "n_coeffs": int(len(c)), "weight": PRIOR_WEIGHT, "beta_prior_norm": float(np.linalg.norm(beta_p)),
                "offset_rms_mm": float(np.sqrt(np.mean(np.sum(D ** 2, axis=1))) * 1000.0)})
    return beta_p, D, rep


def fit_cranium(q0, side_fits, front_parse, obs2d, img_shape, out_dir, side_views_data, m) -> tuple[dict, np.ndarray | None]:
    """Stage 2c (see the call site). Returns (report, accepted parameter vector or None when the gate rejects)."""
    import pickle
    import fit_silhouette as fsil
    vt, S50, b0, b1, total_q = m["vt"], m["S50"], m["idx_b0"], m["idx_e0"], m["total_q"]
    masks = pickle.load(open(FLAME_MASKS, "rb"), encoding="latin1")
    drop = np.zeros(len(vt), bool)
    for k in ("left_ear", "right_ear", "neck", "left_eyeball", "right_eyeball"):
        drop[np.asarray(masks[k])] = True
    cand = np.nonzero(~drop)[0]

    def proj_front(q, V):
        return project_persp((rodrigues(q[1:4]) @ V.T).T, np.exp(q[0]), float(np.exp(q[6])), q[4], q[5])[0]

    def proj_side(k):
        o = m["base"] + k * m["n_side"]

        def f(q, V):
            Y = V @ rodrigues(q[o:o + 3]).T
            s_ = np.exp(q[o + 3])
            return np.stack([s_ * Y[:, 0] + q[o + 4], -s_ * Y[:, 1] + q[o + 5]], axis=1)
        return f

    views = []   # (name, centre, rays, projector, wedge)
    fh_front = float(obs2d[8, 1] - obs2d[27, 1])
    if front_parse is not None and front_parse.shape[:2] == tuple(img_shape[:2]):
        c = 0.5 * (obs2d[0] + obs2d[16])
        rays = fsil.outline_targets(front_parse, c, np.arange(-88, 89, 4), 0.0, float(obs2d[17:27, 1].min()), 2.4 * fh_front, "front",
                                    m["parse_boxes"].get("front"))
        if rays:
            views.append(("front", c, rays, proj_front, max(6.0, 0.035 * fh_front)))
    for k, sf in enumerate(side_fits):
        if sf.get("parse") is None or "tragus" not in sf["pts"]:
            continue
        fh = abs(sf["pts"]["menton"][1] - sf["pts"]["nasion"][1])
        c = sf["pts"]["tragus"]
        rays = fsil.outline_targets(sf["parse"], c, np.arange(-70, 101, 4), 1.0 if sf["facing"] == "right" else -1.0,
                                    float(sf["pts"].get("glabella", sf["pts"]["nasion"])[1]), 2.0 * fh, sf["name"],
                                    m["parse_boxes"].get(sf["view"]))
        if rays:
            views.append((sf["name"], c, rays, proj_side(k), max(6.0, 0.035 * fh)))
    if not views:
        return {"skipped": "no head outline targets"}, None

    W_RAY = 0.8
    beta = q0[b0:b1]
    V0 = vt + S50 @ beta                      # the identity from stages 2/2b; this stage leaves it untouched
    deform = CraniumDeform(V0, m["L_T"] + m["L_S"] @ beta, m["F"])

    def geom(c, idx):
        return deform.apply(V0, c)[idx]

    def qof(x):              # x = [cranium log-scales (4), front camera (7: log s, rot, tx, ty, log f)]
        q = q0.copy()
        q[0:7] = x[CraniumDeform.N:]
        return q

    def corr(x):
        out = []
        Vc = deform.apply(V0, x[:CraniumDeform.N])
        q = qof(x)
        for _, cen, rays, pf, wedge in views:
            P = np.zeros((len(vt), 2))
            P[cand] = pf(q, Vc[cand])
            idx = fsil.ray_vertices(P, cand, cen, rays, wedge)
            sel = idx >= 0
            out.append((cen, [r for r, s in zip(rays, sel) if s], idx[sel], pf))
        return out

    def crane_res(x, cs):
        Vc = deform.apply(V0, x[:CraniumDeform.N])
        q = qof(x)
        return np.concatenate([fsil.ray_residuals(pf(q, Vc[idx]), cen, rays, W_RAY) for cen, rays, idx, pf in cs])

    def lmk_rms(q):
        L3 = m["lmk3"](q)
        return float(np.sqrt(np.mean(np.sum((proj_front(q, L3) - obs2d) ** 2, axis=1))))

    def rms(r):
        return float(np.sqrt(np.mean(r ** 2))) if r.size else 0.0

    nC = CraniumDeform.N
    x0 = np.concatenate([np.zeros(nC), q0[0:7]])
    before = {"cranium_rms_px": rms(crane_res(x0, corr(x0)) / W_RAY), "lmk_rms_px": lmk_rms(q0), "focal_px": float(np.exp(q0[6]))}
    x = x0.copy()
    L3b = m["L_T"] + m["L_S"] @ beta
    px_per_m = fh_front / max(abs(float(L3b[27, 1] - L3b[8, 1])), 1e-3)
    lo = np.concatenate([CraniumDeform.LO, m["bounds"][0][0:7]])
    hi = np.concatenate([CraniumDeform.HI, m["bounds"][1][0:7]])
    x = np.clip(x, lo + 1e-9, hi - 1e-9)
    # the front landmarks stay in the objective: the camera may only move where they agree (mostly the focal length,
    # i.e. how strongly the face is in front of the skull - landmarks alone barely see it)
    for _ in range(4):
        cs = corr(x)
        x = least_squares(lambda y: np.concatenate([m["res_joint"](qof(y)[:total_q]), crane_res(y, cs), deform.reg(y[:nC], px_per_m)]), x,
                          bounds=(lo, hi), loss="soft_l1", f_scale=6.0, max_nfev=80).x
    qx_ = qof(x)
    after = {"cranium_rms_px": rms(crane_res(x, corr(x)) / W_RAY), "lmk_rms_px": lmk_rms(qx_), "focal_px": float(np.exp(qx_[6]))}
    after["per_view_rms_px"] = {n: rms(crane_res(x, [cs_]) / W_RAY) for (n, *_), cs_ in zip(views, corr(x))}
    after["per_view_bias_px"] = {n: float(np.mean(crane_res(x, [cs_]) / W_RAY)) for (n, *_), cs_ in zip(views, corr(x))}
    ok = after["cranium_rms_px"] < 0.9 * before["cranium_rms_px"] and after["lmk_rms_px"] <= 1.10 * before["lmk_rms_px"] + 0.5
    c = x[:nC]
    # profile gate (profile_gate.py): the silhouette above the brows may be hair or a cast edge, not the skull; a fit
    # that reshapes FLAME's forehead (visible skin, part of the face) by more than the bound is refused
    import profile_gate as pg
    fh_disp = pg.displacement_mm(deform.apply(V0, c), V0, np.asarray(masks["forehead"]))
    cg = pg.cranium_candidate(fh_disp)
    gate = {"enabled": pg.ENABLED, "fit_ok": bool(ok), **cg}
    if pg.ENABLED:
        ok = ok and cg["accept"]
    rep = {"views": {n: {"rays": len(r), "hair_rays": int(sum(y["hair"] for y in r))} for n, _, r, _, _ in views},
           "before": before, "after": after, "params": dict(zip(CraniumDeform.NAMES, map(float, c))), "accepted": bool(ok),
           "profile_gate": gate}

    # diagnostic overlays: target outline points (green skin, orange hair), accepted model outline points (blue)
    xa = x if ok else x0
    ca, qa = xa[:nC], qof(xa)
    for (name, cen, rays, pf, _), (_, rays_c, idx, _) in zip(views, corr(xa)):
        img = m["images"].get(name)
        if img is None:
            continue
        img = img.copy()
        for r in rays:
            cv2.circle(img, tuple(int(v) for v in r["xy"]), 5, (0, 165, 255) if r["hair"] else (0, 255, 0), -1)
        for p in pf(qa, geom(ca, idx)):
            cv2.circle(img, (int(p[0]), int(p[1])), 4, (255, 80, 0), -1)
        cv2.circle(img, (int(cen[0]), int(cen[1])), 6, (255, 0, 255), -1)
        cv2.imwrite(str(out_dir / f"crane_fit_{name}.png"), img)
    return rep, ((deform, ca, qa) if ok else None)


class CraniumDeform:
    """Region-limited skull reshaping on the FLAME vertices (topology, UVs and rig untouched; the studio head follows
    through the usual FLAME->studio transfer). About a pivot at brow height in the head centre:
      width       log-scale of x,
      arc_<deg>   radial offset (m) of a smooth bump on the sagittal arc (0 = top of the head, 90 = back, -60 = forehead).
    The blend weight is 0 at and below the brows / ears and in front of the face, so face geometry is never moved."""
    ARC = (-60, -30, 0, 30, 60, 90, 120)
    SIGMA = 24.0
    N = 1 + len(ARC)
    NAMES = ("width",) + tuple(f"arc_{a}" for a in ARC)
    LO = np.array([-0.40] + [-0.045] * len(ARC))
    HI = np.array([0.20] + [0.025] * len(ARC))

    def __init__(self, V: np.ndarray, L3: np.ndarray, F: np.ndarray | None = None):
        brow_y = float(L3[17:27, 1].mean())
        brow_top = float(L3[17:27, 1].max()) + 0.005
        ear_y = float(0.5 * (L3[0, 1] + L3[16, 1]))
        head = V[V[:, 1] > ear_y]
        self.p = np.array([0.0, brow_y, float(0.5 * (head[:, 2].min() + head[:, 2].max()))])
        face_z = float(L3[27, 2])
        t_up = np.clip((V[:, 1] - brow_top) / 0.03, 0.0, 1.0)
        t_up = t_up * t_up * (3 - 2 * t_up)
        # the back of the skull: also below brow height (down to the ears), but never the face or the neck
        t_back = np.clip((V[:, 1] - (ear_y - 0.03)) / max(brow_y - ear_y + 0.03, 1e-3), 0.0, 1.0) * np.clip((self.p[2] - V[:, 2]) / 0.05, 0.0, 1.0)
        t_back = t_back * t_back * (3 - 2 * t_back)
        w = np.maximum(t_up, t_back) * (V[:, 2] < face_z + 0.01)
        # diffuse the weight over the mesh so no crease forms where a ramp ends (e.g. behind the ears); the face below
        # the brows and in front of the pivot stays pinned at zero, the skull above stays near one
        import pickle
        masks = pickle.load(open(FLAME_MASKS, "rb"), encoding="latin1")
        face_v = np.zeros(len(V), bool)
        for k in ("face", "eye_region", "nose", "lips", "left_eyeball", "right_eyeball"):
            face_v[np.asarray(masks[k])] = True
        pin0 = (face_v & (V[:, 1] < brow_top)) | ((V[:, 1] < ear_y - 0.03) & (V[:, 2] > self.p[2]))
        pin1 = t_up >= 1.0
        if F is not None:
            n = len(V)
            e = np.concatenate([F[:, [0, 1]], F[:, [1, 2]], F[:, [2, 0]]])
            A = __import__("scipy.sparse", fromlist=["coo_matrix"]).coo_matrix(
                (np.ones(2 * len(e)), (np.r_[e[:, 0], e[:, 1]], np.r_[e[:, 1], e[:, 0]])), shape=(n, n)).tocsr()
            A.data[:] = 1.0
            deg = np.asarray(A.sum(1)).ravel()
            for _ in range(40):
                w = 0.5 * w + 0.5 * (A @ w) / np.maximum(deg, 1)
                w[pin0] = 0.0
                w[pin1] = 1.0
        self.w = w
        d = V - self.p
        self.dx = d[:, 0]
        # the arc angle is measured about a left-right axis at ear level (the weight is ~0 there), not at brow height:
        # near that axis the angle is undefined, so the bumps also fade within 3 cm of it
        pa = np.array([0.0, ear_y - 0.01, self.p[2]])
        da = V - pa
        self.u = da / np.maximum(np.linalg.norm(da, axis=1, keepdims=True), 1e-6)
        th = np.degrees(np.arctan2(-da[:, 2], da[:, 1]))        # 0 up, +90 back, -90 front
        rho = np.hypot(da[:, 1], da[:, 2])
        fade = np.clip(rho / 0.03, 0.0, 1.0)
        fade = fade * fade * (3 - 2 * fade)
        self.B = fade[:, None] * np.exp(-0.5 * ((th[:, None] - np.asarray(self.ARC)[None]) / self.SIGMA) ** 2)   # (V, K)

    def apply(self, V: np.ndarray, c: np.ndarray) -> np.ndarray:
        out = V.copy()
        out[:, 0] += self.w * (np.exp(c[0]) - 1) * self.dx
        out += (self.w * (self.B @ c[1:]))[:, None] * self.u
        return out

    def reg(self, c: np.ndarray, px_per_m: float) -> np.ndarray:
        a = c[1:]
        return np.concatenate([[0.25 * 0.12 * px_per_m * c[0]], 0.25 * px_per_m * a, 0.6 * px_per_m * np.diff(a)])


FACIAL_HAIR = os.environ.get("FB_FACIAL_HAIR", "1") != "0"


def melanin_sigma(eu: float, ph: float) -> np.ndarray:
    """absorption the renderers use for a pigment (core/include/fbhair/Melanin.hpp melaninSigma)"""
    e, p = eu * np.array([0.419, 0.697, 1.37]), ph * np.array([0.187, 0.4, 1.05])
    return np.array([0.658 * e[0] ** 0.920, 0.607 * e[1] ** 0.755 + 0.732 * p[1], 0.693 * e[2] ** 0.535 + 0.384 * p[2]])


def melanin_from_colour(lin_rgb) -> tuple[float, float]:
    """Eumelanin / pheomelanin whose fibre colour (core/include/fbhair/Melanin.hpp, melaninAlbedo) best matches a
    measured linear hair colour. A grid search: the model is 2-D and cheap."""
    c = np.clip(np.asarray(lin_rgb, np.float64), 1e-4, 1.0)
    best, arg = 1e9, (6.0, 0.3)
    for eu in np.linspace(0.5, 12.0, 47):
        for ph in np.linspace(0.0, 4.0, 21):
            alb = np.exp(-melanin_sigma(eu, ph) * 1.6)
            err = float(np.sum((np.log(alb) - np.log(c)) ** 2))
            if err < best:
                best, arg = err, (float(eu), float(ph))
    return arg


def analyse_facial_hair(bgr: np.ndarray, lms: np.ndarray, parse) -> tuple[dict | None, dict]:
    """Facial-hair layer of the front photo (pipeline/facial_hair.py): coverage map, per-region coverage, colour."""
    if not FACIAL_HAIR:
        return None, {"detected": False, "disabled": True}
    try:
        import facial_hair as fhm
        r = fhm.analyse(bgr, P=lms, parse=parse if parse is not None and parse.shape[:2] == bgr.shape[:2] else None)
    except Exception as e:   # never fail a build on the optional layer
        return None, {"detected": False, "error": str(e)}
    if r is None:
        return None, {"detected": False}
    info = r["info"]
    reg = info.get("regions", {})
    peak = max([v["coverage"] for v in reg.values()] or [0.0])
    detected = peak >= 0.10   # clean-shaven / female subjects measure <= 0.075 in every region (7-subject check)
    r["detected"] = detected
    meta = {"detected": bool(detected), "coverage_mean": info.get("coverage_mean"), "peak_region_coverage": round(peak, 3),
            "regions": reg, "hair_lin_rgb": info.get("hair_lin_rgb"), "skin_ref": info.get("skin_ref")}
    if detected and info.get("hair_lin_rgb"):
        eu, ph = melanin_from_colour(info["hair_lin_rgb"])
        meta["eumelanin_est"], meta["pheomelanin_est"] = round(eu, 2), round(ph, 2)
    if detected:
        # Stubble cannot hide the skin, so the densest region's apparent coverage bounds the length: light stubble
        # (<= 0.15) ~1 mm, heavy stubble ~3 mm, a short beard (>= 0.55) 6-12 mm. Grey share: unpigmented hair pixels.
        meta["length_mm_est"] = round(float(np.interp(peak, [0.10, 0.20, 0.35, 0.55, 0.80], [0.8, 1.8, 3.5, 6.5, 12.0])), 2)
        meta["gray_est"] = round(min(0.8, 1.6 * float(info.get("grey_fraction", 0.0))), 3)
        meta["density_est"] = 1.0
        meta["shadow_est"] = round(float(np.interp(peak, [0.10, 0.55], [0.45, 0.8])), 2)
    return r, meta


def photo_hair_metrics(bgr, lms, front_parse, left_path, right_path, three_quarter=(), short_likely=False) -> dict:
    """Hairline / silhouette measurements of the photos (pipeline/hair_analysis.py), the targets of the hairstyle fit."""
    try:
        import hair_analysis as ha
        out = {"front": ha.front_metrics(front_parse, lms, bgr) if front_parse is not None and front_parse.shape[:2] == bgr.shape[:2]
               else ha.analyse(bgr, P=lms)}
        for k, pth in (("left", left_path), ("right", right_path)):
            if pth and Path(pth).exists():
                img = cv2.imread(str(pth))
                if img is not None:
                    out[k] = ha.analyse(img, view="side")
        if "left" not in out and "right" not in out:
            out["three_quarter"] = [ha.side_metrics(p) for p in three_quarter]
            out["short_likely"] = bool(short_likely)
        init = ha.hair_init(out)
        if init:
            out["init"] = init
        return out
    except Exception as e:   # optional layer: never fail a build on it
        return {"error": str(e)}


def fit_cheek_width(posed, masks, observed, rotation, scale, focal, tx, ty, image_width):
    """One symmetric lateral residual for frontal portraits without a parsed outline.

    Compare visible extrema, not fixed jaw vertices. Only fit the shared part
    of the two sides' errors. A translation or one occluded cheek cannot by
    itself justify widening the head. All distances on the mesh are metres.
    """
    import fit_silhouette as fsil

    unchanged = np.zeros(len(posed))
    iod = np.linalg.norm(observed[45] - observed[36])
    if iod < 60 or np.trace(rotation) < 1 + 2 * np.cos(np.deg2rad(10)):
        return unchanged, {}
    # iBUG rows 1..4 and their mirrors span the cheeks to the upper jaw.
    rows = [1, 2, 3, 4, 15, 14, 13, 12]
    points = observed[rows]
    if points[:, 0].min() < 0.04 * iod or points[:, 0].max() > image_width - 0.04 * iod:
        return unchanged, {}
    targets = [{"side": side, "y": y} for side, y in zip("llllrrrr", points[:, 1])]
    exclude = np.concatenate([masks[k] for k in ("left_ear", "right_ear", "neck", "left_eyeball", "right_eyeball")])
    candidates = np.setdiff1d(np.arange(len(posed)), exclude)
    signs = np.repeat([-1., 1.], 4)

    def errors(vertices):
        px, ps = project_persp(vertices @ rotation.T, scale, focal, tx, ty)
        ids = fsil.face_edge_vertices(px, candidates, targets, 0.03 * iod)
        if (ids < 0).any():
            return None
        return signs * (points[:, 0] - px[ids, 0]) / ps[ids]

    before = errors(posed)
    if before is None:
        return unchanged, {}
    left, right = np.median(before.reshape(2, 4), axis=1)
    if left * right <= 0 or abs(left - right) > 0.005 or max(abs(left), abs(right)) > 0.010:
        return unchanged, {}
    shift = float(np.clip(np.median(before), -0.005, 0.005))
    if abs(shift) < 0.001 or np.count_nonzero(before * shift > 0) < 6:
        return unchanged, {}

    # Smooth falloff to the central face, crown, neck and back of the skull.
    # The 5 mm cap keeps the lateral map monotone even for inward correction.
    def ramp(t):
        t = np.clip(t, 0., 1.)
        return t * t * (3 - 2 * t)

    x, y, z = posed.T
    lateral = ramp((np.abs(x) - 0.045) / 0.025)
    band = ramp((y + 0.090) / 0.045) * ramp((0.070 - y) / 0.055)
    dx = shift * np.sign(x) * lateral * band * ramp((z + 0.105) / 0.065) * ramp((0.045 - z) / 0.045)
    candidate = posed.copy()
    candidate[:, 0] += dx
    after = errors(candidate)
    if after is None or np.mean(abs(after)) >= np.mean(abs(before)):
        return unchanged, {}
    return dx, {"cheek_shift_mm": 1000 * shift, "edge_mae_mm_before": float(1000 * np.mean(abs(before))),
                "edge_mae_mm_after": float(1000 * np.mean(abs(after)))}


def fit_photo_3d(front_path: Path | None, left_path: Path | None, right_path: Path | None,
                 gender: str, out_dir: Path, landmarks_json: Path | None = None,
                 alignment_dir: Path | None = None, eye_render: Path | None = None,
                 identity_prior: Path | None = None, aux_views: list | None = None, around_photos: dict | None = None) -> dict:
    """aux_views: [(path, photo_view record or None)] extra camera views of the same person (Stage 2d);
    around_photos: {"left" | "right" | "back": path} for the ears and the hair (photo_around.py)"""
    out_dir.mkdir(parents=True, exist_ok=True)
    al_views = {}
    front_parse = None
    side_views_data: list[tuple[np.ndarray, np.ndarray | None, dict]] = []
    side_names: list[str] = []
    import profile_observations as pobs
    import profile_routing as proute       # phase 10 research routing switches (defaults = current behaviour)
    obs_reports: dict = {}       # side name -> observation record (phase 9; empty when the gate is off)
    if alignment_dir is not None and (alignment_dir / "alignment.json").exists():
        try:
            al = json.load(open(alignment_dir / "alignment.json"))
            al_views = al.get("views", {})
            fv = al_views.get("front", {})
            if (front_path is None or not front_path.is_file()) and fv.get("image"):
                cand = alignment_dir / fv["image"]
                if cand.is_file():
                    front_path = cand
            if fv.get("parsing") and (alignment_dir / fv["parsing"]).exists():
                pm = np.array(Image.open(alignment_dir / fv["parsing"]))
                front_parse = pm[..., 0] if pm.ndim == 3 else pm
            for sname in ("left", "right"):
                sv = al_views.get(sname)
                if not sv or not sv.get("image"):
                    continue
                img_p = alignment_dir / sv["image"]
                if not img_p.exists():
                    continue
                sbgr = cv2.imread(str(img_p))
                sparse = None
                if sv.get("parsing") and (alignment_dir / sv["parsing"]).exists():
                    pm = np.array(Image.open(alignment_dir / sv["parsing"]))
                    sparse = pm[..., 0] if pm.ndim == 3 else pm
                spts = {k: (float(pt["x"]), float(pt["y"])) for k, pt in sv.get("points", {}).items() if "x" in pt and "y" in pt}
                if sbgr is not None and proute.FORCE_REJECT:
                    obs_reports[sname] = proute.forced_rejection(pobs.SCHEMA)
                    print(f"side view {sname}: {obs_reports[sname]['reason']}", file=sys.stderr)
                    continue
                if sbgr is not None and pobs.ENABLED:
                    # phase 9 (profile_observations.py, opt-in): rejected points get no term; a rejected profile
                    # takes no part in any stage, as if it had not been supplied
                    spts, obs_reports[sname] = pobs.observe(sparse, spts)
                    if not obs_reports[sname]["accept"] or not spts:
                        print(f"side view {sname}: profile observations rejected - {obs_reports[sname].get('reason', '')}",
                              file=sys.stderr)
                        continue
                if sbgr is not None:
                    side_views_data.append((sbgr, sparse, spts))
                    side_names.append(sname)
                if sname == "left" and left_path is None:
                    left_path = img_p
                if sname == "right" and right_path is None:
                    right_path = img_p
        except Exception as e:
            print(f"Warning: ignoring invalid alignment.json ({e})", file=sys.stderr)

    bgr, lms, bs, err = detect_face(front_path) if front_path is not None else (None, None, None, "Missing --front image")
    if bgr is None:
        err_res = {"ok": False, "error": err}
        print(json.dumps(err_res, indent=2), file=sys.stderr)
        return err_res

    install_chumpy_shim()
    import pickle
    model_name = {"male": "male_model.pkl", "female": "female_model.pkl"}.get(gender, "generic_model.pkl")
    fd = pickle.load(open(flame_model(model_name), "rb"), encoding="latin1")
    vt = np.asarray(fd["v_template"], dtype=np.float64)
    sd = np.asarray(fd["shapedirs"], dtype=np.float64)
    N_PC = min(50, sd.shape[2])
    S50 = sd[:, :, :N_PC]
    E15 = sd[:, :, 300:315]
    F = np.asarray(fd["f"], dtype=np.int32)

    # Also compute generic template delta if fitting with generic model so we can express shape_pc cleanly
    gen_fd = fd if model_name == "generic_model.pkl" else pickle.load(open(flame_model("generic_model.pkl"), "rb"), encoding="latin1")
    vt_gen = np.asarray(gen_fd["v_template"], dtype=np.float64)

    import landmark_embedding as lmk_embed      # CC_LMK_EMBEDDING (phase 10, research); default file otherwise
    lmk_f, lmk_b, lmk_report = lmk_embed.load(LMK_EMB, len(F))

    # Learned identity prior: the template absorbs the prior's fixed remainder (every stage below, the side views and
    # the cranium included, sees the same template), the fit starts at the prior and is regularised toward it.
    beta_prior = np.zeros(N_PC)
    prior_report = {"used": False}
    if identity_prior is not None:
        bp, D_prior, prior_report = load_identity_prior(identity_prior, vt, S50, gen_fd)
        if bp is not None:
            beta_prior = np.clip(bp, -3.39, 3.39)
            vt = vt + D_prior + S50 @ (bp - beta_prior)      # a clipped coefficient keeps its excess in the offset
        print("identity prior:", json.dumps(prior_report), file=sys.stderr)

    # Barycentric landmark linear system: (68, 3), (68, 3, 50), (68, 3, 15)
    L_T = np.einsum("lk,lkc->lc", lmk_b, vt[F[lmk_f]])
    L_S = np.einsum("lk,lkcj->lcj", lmk_b, S50[F[lmk_f]])
    L_E = np.einsum("lk,lkcj->lcj", lmk_b, E15[F[lmk_f]])

    # FLAME jaw joint for open-mouth photos. Without it an open jaw can only be explained by the 15 expression PCs and
    # the identity, and the rest lands in the NEUTRAL head (a longer chin). FLAME's own LBS for the jaw joint alone
    # (global / neck / eyes at rest) plus its pose correctives; the joint is regressed from the shaped head, so it is
    # linear in beta and psi. Fitted only when MediaPipe sees an open jaw (the same jawOpen threshold the lip-closure
    # correction uses for 'closed'); otherwise the problem is exactly the one without a jaw.
    jaw_open_bs = float((bs or {}).get("jawOpen", 0.0))
    JAW_FIT = JAW_FIT_MODE == "on" or (JAW_FIT_MODE == "auto" and jaw_open_bs >= JAW_OPEN_GATE)
    Jreg = fd["J_regressor"]
    jreg = np.asarray(Jreg.todense() if hasattr(Jreg, "todense") else Jreg, dtype=np.float64)[2]
    J2_T, J2_S, J2_E = jreg @ vt, np.einsum("v,vcj->cj", jreg, S50), np.einsum("v,vcj->cj", jreg, E15)
    w_jaw = np.asarray(fd["weights"], dtype=np.float64)[:, 2]
    P_jaw = np.asarray(fd["posedirs"], dtype=np.float64)[:, :, 9:18]       # pose-feature block of joint 2 (jaw)
    lmk_vids = F[lmk_f].ravel()

    def posed(ids, beta_, psi_, jaw_):
        V = vt[ids] + S50[ids] @ beta_ + E15[ids] @ psi_
        if jaw_ == 0.0:
            return V
        Rj = rodrigues(np.array([jaw_, 0.0, 0.0]))
        J2 = J2_T + J2_S @ beta_ + J2_E @ psi_
        V = V + P_jaw[ids] @ (Rj - np.eye(3)).ravel()
        return V + w_jaw[ids, None] * ((V - J2) @ Rj.T + J2 - V)

    def landmarks3d(q):
        beta_, psi_ = q[idx_b0:idx_e0], q[idx_e0:idx_e1]
        if not JAW_FIT:
            return L_T + L_S @ beta_ + L_E @ psi_
        return np.einsum("lk,lkc->lc", lmk_b, posed(lmk_vids, beta_, psi_, float(q[idx_e1])).reshape(68, 3, 3))

    obs2d = lms[MP_TO_IBUG68, :2].copy()  # (68, 2)
    fv_pts = al_views.get("front", {}).get("points", {})
    if len(fv_pts) >= 68 and not (landmarks_json is not None and landmarks_json.exists()):
        try:
            pts = np.array([[float(fv_pts[str(i)]["x"]), float(fv_pts[str(i)]["y"])] for i in range(68)], dtype=np.float64)
            if pts.shape == (68, 2):
                obs2d = pts
                lms[MP_TO_IBUG68, :2] = obs2d
        except Exception:
            pass
    if landmarks_json is not None and landmarks_json.exists():
        try:
            lj = json.load(open(landmarks_json, "r"))
            pts = np.asarray(lj.get("landmarks_68_px", []), dtype=np.float64)
            if pts.shape == (68, 2):
                obs2d = pts.copy()
                lms[MP_TO_IBUG68, :2] = obs2d
        except Exception as e:
            print(f"Warning: ignoring invalid --landmarks-json ({e})", file=sys.stderr)
    # Shared observations: a front-only build gets the same validated BiSeNet parse the Photo Workspace would give it,
    # once, for every parse consumer below (face outline, cranium rays, skin-keep mask, facial-hair ROI, brows, hair
    # metrics). An unavailable or rejected parse keeps the landmark-only path and records why.
    observations = {"front_parse": {"source": "alignment_dir", "used": front_parse is not None}}
    if front_parse is None:
        import photo_observations
        front_parse, observations["front_parse"] = photo_observations.front_parse(bgr, lms, obs2d, out_dir / "front_parsing.png")
        print("front observations:", json.dumps({k: v for k, v in observations["front_parse"].items() if k != "checks"}), file=sys.stderr)

    # Interior landmarks weighted higher than jaw contour
    w_lmk = np.ones(68, dtype=np.float64)
    w_lmk[:17] = 0.65   # jaw contour
    w_lmk[27:36] = 1.45 # nose
    w_lmk[36:48] = 1.35 # eyes
    w_lmk[48:68] = 1.15 # lips

    # Collect multi-view Z-depth & cranial aspect constraints from side/back points when present
    side_ratios = []  # (nose_z_ratio, chin_z_ratio)
    for _, _, spts in (side_views_data if proute.SIDE_RATIOS else []):
        if all(k in spts for k in ("nasion", "pronasale", "tragus", "menton")):
            fh = max(1e-3, abs(spts["nasion"][1] - spts["menton"][1]))
            sgn = -1.0 if spts["pronasale"][0] < spts["tragus"][0] else 1.0
            rn = sgn * (spts["pronasale"][0] - spts["tragus"][0]) / fh
            rc = sgn * (spts["pogonion"][0] - spts["tragus"][0]) / fh if "pogonion" in spts else sgn * (spts["menton"][0] - spts["tragus"][0]) / fh
            if 0.45 < rn < 1.35:
                side_ratios.append((rn, rc))
    back_wh = None
    bv = al_views.get("back", {}).get("points", {})
    if all(k in bv for k in ("skull_l", "skull_r", "apex", "nape_l")):
        bw_px = abs(bv["skull_r"]["x"] - bv["skull_l"]["x"])
        bh_px = abs(bv["nape_l"]["y"] - bv["apex"]["y"])
        if 0.45 < bw_px / max(bh_px, 1e-3) < 1.25:
            back_wh = bw_px / max(bh_px, 1e-3)

    # Initial pose from outer eye span & mean eye center + portrait focal length
    H_img, W_img = bgr.shape[:2]
    iod_px = float(np.linalg.norm(obs2d[45] - obs2d[36]))
    L_init = L_T + L_S @ beta_prior          # the prior's landmarks (the mean face's without a prior)
    iod_3d = float(np.linalg.norm(L_init[45] - L_init[36]))
    s0 = iod_px / max(iod_3d, 1e-4)
    f0 = 2.5 * float(max(H_img, W_img))
    log_f0 = float(np.log(f0))
    c2d = obs2d[27:48].mean(axis=0)
    c3d = L_init[27:48].mean(axis=0)
    tx0 = c2d[0] - s0 * c3d[0]
    ty0 = c2d[1] + s0 * c3d[1]

    # Stage 1: Rigid Pose only (6 DoF: log_s, rv[3], tx, ty)
    def res_pose(p):
        sc = np.exp(p[0])
        R = rodrigues(p[1:4])
        X = (R @ L_init.T).T
        px, _ = project_persp(X, sc, f0, p[4], p[5])
        return ((px - obs2d) * w_lmk[:, None]).ravel()

    p0 = np.array([np.log(s0), 0.0, 0.0, 0.0, tx0, ty0], dtype=np.float64)
    sol_pose = least_squares(res_pose, p0, method="lm", max_nfev=80)

    expr_prior_reg = 0.040 * iod_px
    shape_reg = 0.022 * iod_px
    if prior_report.get("used"):
        shape_reg *= PRIOR_WEIGHT              # a learned per-subject estimate is tighter than the population prior
    R1 = rodrigues(sol_pose.x[1:4])
    yaw1 = float(np.arctan2(R1[0, 2], R1[2, 2]))            # head yaw from the rigid stage (rad)
    view_weights = {"yaw_deg": float(np.degrees(yaw1)), "prior_yaw_gain": 1.0}
    if prior_report.get("used"):
        view_weights["prior_yaw_gain"] = prior_yaw_gain(yaw1)
        shape_reg *= view_weights["prior_yaw_gain"]

    # Stage 2: Joint Pose (6) + Perspective Focal log_f (1) + Identity beta (N_PC=50) + Temp Expression psi (15)
    idx_b0 = 7
    idx_e0 = idx_b0 + N_PC
    idx_e1 = idx_e0 + 15
    total_q = idx_e1 + (1 if JAW_FIT else 0)          # + jaw pitch (rad) for an open mouth

    outline = {"idx": None, "x": None}
    aux_fixed: list[dict] = []
    import aux_views as aux_mod
    import profile_gate as pg

    def res_joint(q):
        sc = np.exp(q[0])
        R = rodrigues(q[1:4])
        tx, ty = q[4], q[5]
        f_px = float(np.exp(q[6]))
        beta = q[idx_b0:idx_e0]
        psi = q[idx_e0:idx_e1]
        jaw = float(q[idx_e1]) if JAW_FIT else 0.0
        L3 = landmarks3d(q)
        X = (R @ L3.T).T
        px, _ = project_persp(X, sc, f_px, tx, ty)
        data_err = ((px - obs2d) * w_lmk[:, None]).ravel()
        reg_b = shape_reg * (beta - beta_prior)
        reg_e = expr_prior_reg * (np.append(psi, jaw) if JAW_FIT else psi)
        reg_f = np.array([0.25 * iod_px * (q[6] - log_f0)], dtype=np.float64)
        extra = []
        if side_ratios:
            fh3 = max(0.05, float(L3[27, 1] - L3[8, 1]))
            tragus_z = 0.5 * (L3[0, 2] + L3[16, 2])
            rn3 = (L3[30, 2] - tragus_z) / fh3
            rc3 = (L3[8, 2] - tragus_z) / fh3
            for rn, rc in side_ratios:
                extra.extend([0.35 * iod_px * (rn3 - rn), 0.25 * iod_px * (rc3 - rc)])
        if back_wh is not None:
            jw3 = max(0.06, float(L3[16, 0] - L3[0, 0]))
            fh3 = max(0.05, float(L3[27, 1] - L3[8, 1]) * 1.45)
            extra.append(0.20 * iod_px * ((jw3 / fh3) - back_wh))
        for av_ in aux_fixed:              # accepted auxiliary views (Stage 2d): fixed cameras + expressions, shared beta
            pa = aux_mod.project(L_T + L_S @ beta + L_E @ av_["psi"], av_["cam"], av_["f"])
            extra.extend((av_["lam"] * (pa - av_["obs"]) * (w_lmk * av_["vis"])[:, None]).ravel())
            extra.extend(expr_prior_reg * av_["psi"])
        if outline["idx"] is not None:     # front face silhouette (cheeks / jaw), fixed correspondences per solve
            ids = outline["idx"]
            Vo = posed(ids, beta, psi, jaw)
            po, _ = project_persp((R @ Vo.T).T, sc, f_px, tx, ty)
            extra.extend(W_OUTLINE * (po[:, 0] - outline["x"]))
        return np.concatenate([data_err, reg_b, reg_e, reg_f, np.asarray(extra, dtype=np.float64)])

    q0 = np.zeros(total_q, dtype=np.float64)
    q0[:6] = sol_pose.x
    q0[6] = log_f0
    q0[idx_b0:idx_e0] = beta_prior
    lb = np.full(total_q, -np.inf)
    ub = np.full(total_q, np.inf)
    lb[6], ub[6] = log_f0 - 0.65, log_f0 + 0.65
    lb[idx_b0:idx_e0], ub[idx_b0:idx_e0] = -3.4, 3.4
    lb[idx_e0:idx_e1], ub[idx_e0:idx_e1] = -3.5, 3.5
    if JAW_FIT:
        lb[idx_e1], ub[idx_e1] = 0.0, JAW_MAX_RAD
        q0[idx_e1] = 0.5 * JAW_OPEN_GATE * JAW_MAX_RAD      # a small opening; the landmarks set the rest
    sol = least_squares(res_joint, q0, bounds=(lb, ub), max_nfev=95)
    qx = sol.x.copy()
    stage_dump = {}               # CC_STAGE_DUMP=1 (research): the neutral after each stage, stage_neutrals.npz
    stage_q = {}                  # and the parameter vector (camera, shape, expression, jaw) after each stage
    def dump_stage(name, q_):
        if STAGE_DUMP:
            stage_dump[name] = (vt + S50 @ q_[idx_b0:idx_e0]).astype(np.float32)
            stage_q[name] = np.asarray(q_[:total_q], np.float64).copy()
    dump_stage("s2_joint", qx)

    # Stage 2a: front face silhouette. The 68 landmarks' jaw contour is a 2D outline matched to fixed 3D points, and
    # nothing else sees the cheeks; the parsed face edge per row (eye line .. above the chin, rows next to hair or ears
    # skipped) constrains the face width directly. Correspondences: the model's outermost vertex in each row, refreshed
    # between solves. Every later stage keeps this term (it lives in res_joint).
    outline_report = {}
    import profile_gate as pg
    # the front parse comes with the profile alignment; the outline stage it enables was harmful on 12/12 profile
    # builds (and on front-only builds in phase 1): profile_gate.py. CC_ROUTE_OUTLINE (phase 10) overrides the rule.
    outline_skip = proute.outline_skip_reason(bool(pg.ENABLED and not pg.OUTLINE_IN_PROFILE and side_views_data),
                                              "profile build (CC_PROFILE_GATE)")
    if outline_skip and FACE_OUTLINE_FIT and front_parse is not None:
        outline_report = {"skipped": outline_skip}
    elif FACE_OUTLINE_FIT and front_parse is not None and front_parse.shape[:2] == bgr.shape[:2]:
        import fit_silhouette as fsil
        fh_px = float(obs2d[8, 1] - obs2d[27, 1])
        tg = fsil.face_edge_targets(front_parse, float(obs2d[36:48, 1].mean()), float(obs2d[8, 1] - 0.08 * fh_px))
        masks_o = pickle.load(open(FLAME_MASKS, "rb"), encoding="latin1")
        drop = np.zeros(len(vt), bool)
        for k in ("left_ear", "right_ear", "neck", "left_eyeball", "right_eyeball"):
            drop[np.asarray(masks_o[k])] = True
        cand_o = np.nonzero(~drop)[0]

        def edge_rms(q, ids, xs):
            Vo = posed(ids, q[idx_b0:idx_e0], q[idx_e0:idx_e1], float(q[idx_e1]) if JAW_FIT else 0.0)
            po, _ = project_persp((rodrigues(q[1:4]) @ Vo.T).T, np.exp(q[0]), float(np.exp(q[6])), q[4], q[5])
            return float(np.sqrt(np.mean((po[:, 0] - xs) ** 2)))

        def refresh(q):
            Vc = posed(cand_o, q[idx_b0:idx_e0], q[idx_e0:idx_e1], float(q[idx_e1]) if JAW_FIT else 0.0)
            P = np.zeros((len(vt), 2))
            P[cand_o], _ = project_persp((rodrigues(q[1:4]) @ Vc.T).T, np.exp(q[0]), float(np.exp(q[6])), q[4], q[5])
            idx = fsil.face_edge_vertices(P, cand_o, tg, max(3.0, 0.012 * fh_px))
            sel = idx >= 0
            return idx[sel], np.array([t["x"] for t, k in zip(tg, sel) if k])

        if len(tg) >= 20:
            ids0, xs0 = refresh(qx)
            before = edge_rms(qx, ids0, xs0)
            lmk_before = float(np.sqrt(np.mean(np.sum((project_persp((rodrigues(qx[1:4]) @ landmarks3d(qx).T).T, np.exp(qx[0]), float(np.exp(qx[6])), qx[4], qx[5])[0] - obs2d) ** 2, axis=1))))
            q_try = qx.copy()
            for _ in range(3):
                outline["idx"], outline["x"] = refresh(q_try)
                q_try = least_squares(res_joint, q_try, bounds=(lb, ub), max_nfev=60).x
            ids1, xs1 = refresh(q_try)
            after = edge_rms(q_try, ids1, xs1)
            lmk_after = float(np.sqrt(np.mean(np.sum((project_persp((rodrigues(q_try[1:4]) @ landmarks3d(q_try).T).T, np.exp(q_try[0]), float(np.exp(q_try[6])), q_try[4], q_try[5])[0] - obs2d) ** 2, axis=1))))
            accepted = after < before and lmk_after <= 1.10 * lmk_before + 0.5
            outline_report = {"targets": len(tg), "edge_rms_px_before": before, "edge_rms_px_after": after,
                              "lmk_rms_px_before": lmk_before, "lmk_rms_px_after": lmk_after, "accepted": bool(accepted)}
            if accepted:
                qx = q_try
                outline["idx"], outline["x"] = ids1, xs1      # keep the term (fresh correspondences) for later stages
            else:
                outline["idx"], outline["x"] = None, None
            print("face outline fit:", json.dumps(outline_report), file=sys.stderr)

    dump_stage("s2a_outline", qx)
    # Stage 2d: auxiliary views (three-quarters, a second front) as extra perspective cameras on the shared identity;
    # gated on what the build can observe (front landmark fit, per-view reprojection, camera vs observed yaw), else the
    # front-only result stands. Runs before 2b so the profile and cranium stages see the accepted views.
    aux_report = {}
    if aux_views:
        try:
            aux_report = fit_aux_stage(aux_views, qx, res_joint, lb, ub, idx_b0, N_PC, L_T, L_S, L_E, vt[F[lmk_f]],
                                       S50[F[lmk_f]], w_lmk, expr_prior_reg, iod_px, obs2d, landmarks3d, aux_fixed)
        except Exception as e:                                # an optional stage never fails the build
            aux_fixed.clear()
            aux_report = {"accepted": False, "error": f"{type(e).__name__}: {e}"}
            print(f"Warning: auxiliary views ignored ({aux_report['error']})", file=sys.stderr)
    if aux_report.get("accepted"):
        qx = aux_report.pop("q")
    aux_report.pop("q", None)

    dump_stage("s2d_aux", qx)
    # Stage 2b (Phase 20 likeness): joint multi-view fit. The front photo alone cannot see depth (nose projection,
    # forehead slope, lip and chin position): the side photos constrain it directly. One shared identity (beta) is fit
    # to the front 68 landmarks AND, per side view, its semantic profile points (nasion, nose tip, nose base, lips,
    # chin, ear) and its whole profile silhouette (FLAME midline vs the photo's parsed face contour), each side view
    # with its own orthographic camera and its own (small) expression.
    mv_report = {}
    gate_rep = None
    side_fits = build_side_targets(side_views_data, F, side_names) if side_views_data else []
    if side_fits:
        mid_idx = np.nonzero((np.abs(vt[:, 0]) < 0.0015) & (vt[:, 2] > L_T[0, 2]) & (vt[:, 1] > L_T[8, 1] - 0.004) & (vt[:, 1] < L_T[27, 1] + 0.055))[0]
        # keep only the outer profile: a midline vertex hidden behind another within +-3 mm height (lip interior) is dropped
        mz = vt[mid_idx]
        keep = [i for i, v in enumerate(mz) if not np.any((np.abs(mz[:, 1] - v[1]) < 0.003) & (mz[:, 2] > v[2] + 0.004))]
        mid_idx = mid_idx[keep]
        E10 = E15[:, :, :10]
        ear_idx = {}
        for side_name in ("left_ear", "right_ear"):
            ids = np.asarray(pickle.load(open(FLAME_MASKS, "rb"), encoding="latin1")[side_name])
            P0 = vt[ids]
            band = np.abs(P0[:, 1] - np.median(P0[:, 1])) < 0.25 * (P0[:, 1].max() - P0[:, 1].min())
            ear_idx[side_name] = {"ear_top": int(ids[np.argmax(P0[:, 1])]), "ear_bottom": int(ids[np.argmin(P0[:, 1])]),
                                  "tragus": int(ids[band][np.argmax(P0[band, 2])]), "x": float(P0[:, 0].mean())}
        for sf in side_fits:   # the visible ear: a profile facing right shows the subject's -x side (FLAME +x = subject's left)
            want = -1.0 if sf["facing"] == "right" else 1.0
            sf["ear"] = "left_ear" if np.sign(ear_idx["left_ear"]["x"]) == want else "right_ear"
        import profile_silhouette as psil
        import profile_camera as pcam
        if pg.SILHOUETTE_MODE.endswith("_anat"):
            # fixed per-vertex weights for the whole stage: midline height between the model nasion and menton of
            # the identity entering 2b, inside the image's trusted window (profile_silhouette.anatomical_weights)
            L3a = L_T + L_S @ qx[idx_b0:idx_e0]
            Ma = vt[mid_idx] + S50[mid_idx] @ qx[idx_b0:idx_e0]
            for sf in side_fits:
                sf["sil_anat_w"] = psil.anatomical_weights(Ma[:, 1], float(L3a[27, 1]), float(L3a[8, 1]), sf)
        PT_LMK = {"nasion": [27], "pronasale": [30], "subnasale": [33], "upper_lip": [51], "lower_lip": [57], "menton": [8], "stomion": [62, 66]}
        n_side = 6 + 10
        base = total_q

        def side_geometry(beta_, psi_s):
            L3 = L_T + L_S @ beta_ + L_E[:, :, :10] @ psi_s
            M3 = vt[mid_idx] + S50[mid_idx] @ beta_ + E10[mid_idx] @ psi_s
            return L3, M3

        def view_residuals(q, k, sf, geometric=False):
            """one side view's residual terms (geometric=True: only the unweighted point / silhouette distances, px)"""
            beta_ = q[idx_b0:idx_e0]
            out = []
            o = base + k * n_side
            R = rodrigues(q[o:o + 3])
            s_, tx_, ty_ = np.exp(q[o + 3]), q[o + 4], q[o + 5]
            psi_s = q[o + 6:o + 16]
            L3, M3 = side_geometry(beta_, psi_s)
            proj = lambda P: np.stack([s_ * (P @ R.T)[:, 0] + tx_, -s_ * (P @ R.T)[:, 1] + ty_], axis=1)
            wp, we, wc = (1.0, 1.0, 1.0) if geometric else (1.3, 0.5, sf["w_curve"])
            for name, ids in PT_LMK.items():
                if name in sf["pts"]:
                    p = proj(L3[ids].mean(axis=0, keepdims=True))[0]
                    out.extend(wp * (p - sf["pts"][name]))
            ear = ear_idx[sf["ear"]]
            for name in ("ear_top", "ear_bottom", "tragus"):
                if name in sf["pts"]:
                    v = vt[ear[name]] + S50[ear[name]] @ beta_
                    p = proj(v[None])[0]
                    out.extend(we * (p - sf["pts"][name]))
            # profile silhouette: the projected midline against the parsed contour, inside the trusted rows
            pm = proj(M3)
            inr = (pm[:, 1] >= sf["y_lo"]) & (pm[:, 1] <= sf["y_hi"])
            cx = np.interp(pm[:, 1], sf["rows"], sf["front"])
            if geometric:
                out.extend((pm[:, 0] - cx)[inr])
                return np.asarray(out, dtype=np.float64)
            if pg.SILHOUETTE_TAPER > 0 and pg.SILHOUETTE_MODE == "row":
                # continuous window (phase 7): weight ramps 0 -> 1 over the first / last taper rows inside the
                # trusted range, so a midline vertex crossing its edge does not switch its residual on or off (the
                # hard window made the solves stop on xtol at non-stationary points, path-dependent: numerics)
                r_ = max(1.0, pg.SILHOUETTE_TAPER * face_h(sf))
                ww = np.clip((pm[:, 1] - sf["y_lo"]) / r_, 0.0, 1.0) * np.clip((sf["y_hi"] - pm[:, 1]) / r_, 0.0, 1.0)
                out.extend(wc * ww * (pm[:, 0] - cx))
            else:   # phase 8 (profile_silhouette.py): "row" is the legacy term, the other modes are research
                out.extend(psil.residual(pm, sf, wc, pg.SILHOUETTE_MODE))
            out.extend(0.06 * iod_px * psi_s)
            out.extend(0.5 * iod_px * np.asarray(q[o:o + 3]) * np.array([1.0, 0.0, 1.0]) * 0.2)   # pitch / roll stay small
            if pcam.ENABLED:   # phase 9 (profile_camera.py): the side camera ~ the front camera turned +-90 deg
                out.extend(pcam.residual(rodrigues(q[1:4]), R, sf["facing"]))
            return np.asarray(out, dtype=np.float64)

        def side_residuals(q):
            return np.concatenate([view_residuals(q, k, sf) for k, sf in enumerate(side_fits)])

        def view_rms(q, k, sf):
            r = view_residuals(q, k, sf, geometric=True)
            return float(np.sqrt(np.mean(r ** 2))) if r.size else float("inf")

        def face_h(sf):
            return abs(float(sf["pts"]["nasion"][1] - sf["pts"]["menton"][1]))

        def res_mv(q):
            return np.concatenate([res_joint(q[:total_q]), side_residuals(q)])

        # per-side camera initialisation from the profile points (identity from stage 2)
        def init_cameras():
            qm = np.concatenate([qx, np.zeros(n_side * len(side_fits))])
            L3s = L_T + L_S @ qx[idx_b0:idx_e0]
            for k, sf in enumerate(side_fits):
                o = base + k * n_side
                yaw = np.pi / 2 if sf["facing"] == "right" else -np.pi / 2
                qm[o:o + 3] = [0.0, yaw, 0.0]
                R = rodrigues(qm[o:o + 3])
                h3 = abs(L3s[27, 1] - L3s[8, 1])
                hp = abs(sf["pts"]["nasion"][1] - sf["pts"]["menton"][1])
                s_ = hp / max(h3, 1e-4)
                qm[o + 3] = np.log(s_)
                a = (L3s[27] @ R.T)
                qm[o + 4] = sf["pts"]["nasion"][0] - s_ * a[0]
                qm[o + 5] = sf["pts"]["nasion"][1] + s_ * a[1]
            # rigid side cameras first (identity fixed), then everything jointly
            cam_mask = np.zeros(len(qm), bool)
            for k in range(len(side_fits)):
                cam_mask[base + k * n_side: base + k * n_side + 6] = True

            def res_cam(c):
                q = qm.copy(); q[cam_mask] = c
                return side_residuals(q)
            qm[cam_mask] = least_squares(res_cam, qm[cam_mask], loss="soft_l1", f_scale=6.0, max_nfev=200,
                                         x_scale=pg.PROFILE_X_SCALE).x
            return qm

        qm = init_cameras()
        gate_rep = {"schema": pg.SCHEMA, "enabled": pg.ENABLED, "views": {}}
        for k, sf in enumerate(side_fits):
            obs_ = pg.view_observation(view_rms(qm, k, sf), face_h(sf))
            gate_rep["views"][sf["view"] or sf["name"]] = {"observation": obs_}
        if pg.ENABLED:
            kept = [sf for sf in side_fits if gate_rep["views"][sf["view"] or sf["name"]]["observation"]["accept"]]
            if len(kept) != len(side_fits):
                side_fits[:] = kept           # the dropped views take no part in 2b or the cranium stage
                if side_fits:
                    qm = init_cameras()
    if side_fits:
        lb2 = np.concatenate([lb, np.full(n_side * len(side_fits), -np.inf)])
        ub2 = np.concatenate([ub, np.full(n_side * len(side_fits), np.inf)])
        for k in range(len(side_fits)):
            o = base + k * n_side
            lb2[o + 6:o + 16], ub2[o + 6:o + 16] = -2.5, 2.5
        qm = np.clip(qm, lb2 + 1e-9, ub2 - 1e-9)
        r_before = side_residuals(qm)
        qx_pre = qx.copy()
        if proute.PROFILE_FIT:
            solm = least_squares(res_mv, qm, bounds=(lb2, ub2), loss="soft_l1", f_scale=8.0, max_nfev=220,
                                 x_scale=pg.PROFILE_X_SCALE)
        else:                            # CC_ROUTE_PROFILE_FIT=off (phase 10): cameras only, the identity stays
            solm = proute.unsolved(qm)
        qx = solm.x[:total_q]
        dump_stage("s2b_raw", qx)        # research dump: the 2b solution before the candidate gate
        r_after = side_residuals(solm.x)
        mv_report = {"views": [sf["name"] for sf in side_fits], "side_residual_rms_before_px": float(np.sqrt(np.mean(r_before ** 2))),
                     "side_residual_rms_after_px": float(np.sqrt(np.mean(r_after ** 2))), "midline_vertices": int(len(mid_idx)),
                     "silhouette": psil.provenance(pg.SILHOUETTE_MODE), "camera_prior": pcam.provenance(),
                     "side_cameras": {(sf["view"] or sf["name"]): pcam.relative_angles_deg(
                         rodrigues(solm.x[1:4]), rodrigues(solm.x[base + k * n_side:base + k * n_side + 3]))
                         for k, sf in enumerate(side_fits)}}

        # candidate gate (profile_gate.py): keep the profile-fitted identity only if the front stays explained, every view
        # is still explained after the joint fit, and the face moved a plausible amount; else the pre-2b head stands
        def front_rms(q):
            px_, _ = project_persp((rodrigues(q[1:4]) @ landmarks3d(q).T).T, np.exp(q[0]), float(np.exp(q[6])), q[4], q[5])
            return float(np.sqrt(np.mean(np.sum((px_ - obs2d) ** 2, axis=1))))
        face_ids = np.asarray(pickle.load(open(FLAME_MASKS, "rb"), encoding="latin1")["face"])
        fdisp = pg.displacement_mm(vt + S50 @ solm.x[idx_b0:idx_e0], vt + S50 @ qx_pre[idx_b0:idx_e0], face_ids)
        views_after = [{"name": sf["view"] or sf["name"], "rms_px": view_rms(solm.x, k, sf), "face_h_px": face_h(sf)}
                       for k, sf in enumerate(side_fits)]
        fr_b, fr_a = front_rms(qx_pre), front_rms(solm.x[:total_q])
        cand = pg.profile_candidate(fr_b, fr_a, views_after, fdisp)
        gate_rep["candidate"] = {**cand, "face_disp": fdisp, "front_rms_px": [fr_b, fr_a], "views_after": views_after}
        if pg.ENABLED and not cand["accept"]:
            x_keep = solm.x.copy()
            x_keep[:total_q] = qx_pre        # the front fit; the fitted side cameras stay (overlays, cranium stage)
            solm.x = x_keep
            qx = qx_pre.copy()
        mv_report["accepted"] = bool(cand["accept"] or not pg.ENABLED)
        print("multi-view fit:", json.dumps(mv_report), file=sys.stderr)
        # diagnostic overlays: fitted midline (blue) + model profile points (red) on each side photo vs targets (green)
        for k, sf in enumerate(side_fits):
            o = base + k * n_side
            R = rodrigues(solm.x[o:o + 3]); s_, tx_, ty_ = np.exp(solm.x[o + 3]), solm.x[o + 4], solm.x[o + 5]
            L3, M3 = side_geometry(solm.x[idx_b0:idx_e0], solm.x[o + 6:o + 16])
            proj = lambda P: np.stack([s_ * (P @ R.T)[:, 0] + tx_, -s_ * (P @ R.T)[:, 1] + ty_], axis=1)
            img = side_views_data[sf["view_index"]][0].copy()
            for y, x in zip(sf["rows"].astype(int), sf["front"].astype(int)):
                cv2.circle(img, (x, y), 2, (0, 255, 0), -1)
            pm = proj(M3)
            order = np.argsort(pm[:, 1])
            cv2.polylines(img, [pm[order].astype(np.int32)], False, (255, 80, 0), 3)
            for name, ids in PT_LMK.items():
                if name in sf["pts"]:
                    p = proj(L3[ids].mean(axis=0, keepdims=True))[0]
                    cv2.circle(img, (int(p[0]), int(p[1])), 9, (0, 0, 255), 3)
                    cv2.circle(img, (int(sf["pts"][name][0]), int(sf["pts"][name][1])), 6, (0, 255, 0), -1)
            cv2.imwrite(str(out_dir / f"mv_fit_{sf['name']}.png"), img)

    if obs_reports:
        if gate_rep is None:
            gate_rep = {"schema": pg.SCHEMA, "enabled": pg.ENABLED, "views": {}}
        for sname_, orec_ in obs_reports.items():
            gate_rep["views"].setdefault(sname_, {})["points"] = pobs.summary(orec_)
        mv_report["observations"] = {k: v for k, v in obs_reports.items()}
    if gate_rep is not None:
        mv_report.setdefault("views", [])
        mv_report["profile_gate"] = gate_rep
        print("profile gate:", json.dumps(gate_rep, default=float), file=sys.stderr)
    dump_stage("s2b_profile", qx)
    # Stage 2e (research, CC_PROFILE_OUTLINE=anchored; profile_gate.py, docs/research/profile-geometry-phase6.md): the
    # front outline after the profile fit. The phase-6 ablation found the pre-profile outline stage (2a) moving the
    # forehead, nose and chin through the shared shape coefficients and the focal length, and fitting cast edges /
    # beards as cheeks. Here the camera, expression and jaw stay at the profile fit; only beta moves; the regions the
    # outline does not observe (forehead, nose, lips, eyes, the central face strip) are anchored to the profile fit;
    # an outline no head contour can explain is left out; the result passes the same candidate bounds as Stage 2b.
    if (pg.ENABLED and pg.OUTLINE_ANCHORED and side_views_data and FACE_OUTLINE_FIT and front_parse is not None
            and front_parse.shape[:2] == bgr.shape[:2] and outline["idx"] is None):
        import fit_silhouette as fsil
        fh_px = float(obs2d[8, 1] - obs2d[27, 1])
        tg = fsil.face_edge_targets(front_parse, float(obs2d[36:48, 1].mean()), float(obs2d[8, 1] - 0.08 * fh_px))
        masks_a = pickle.load(open(FLAME_MASKS, "rb"), encoding="latin1")
        drop = np.zeros(len(vt), bool)
        for k in ("left_ear", "right_ear", "neck", "left_eyeball", "right_eyeball"):
            drop[np.asarray(masks_a[k])] = True
        cand_a = np.nonzero(~drop)[0]
        Rf, scf, txf, tyf, ff = rodrigues(qx[1:4]), np.exp(qx[0]), qx[4], qx[5], float(np.exp(qx[6]))
        psi_f, jaw_f = qx[idx_e0:idx_e1], (float(qx[idx_e1]) if JAW_FIT else 0.0)
        beta0 = qx[idx_b0:idx_e0].copy()
        V0n = vt + S50 @ beta0
        face_a = np.zeros(len(vt), bool); face_a[np.asarray(masks_a["face"])] = True
        anch = np.zeros(len(vt), bool)
        for k in ("forehead", "nose", "lips", "eye_region"):
            anch[np.asarray(masks_a[k])] = True
        L3n = L_T + L_S @ beta0
        anch |= face_a & (np.abs(V0n[:, 0] - L3n[30, 0]) < 0.030)        # the central strip (nose to chin)
        anch_ids = np.nonzero(anch & ~drop)[0]
        free_ids = np.nonzero(face_a & ~anch)[0]
        px_per_m = fh_px / max(abs(float(L3n[27, 1] - L3n[8, 1])), 1e-3)

        def proj_a(beta_, ids):
            Vo = posed(ids, beta_, psi_f, jaw_f)
            return project_persp((Rf @ Vo.T).T, scf, ff, txf, tyf)[0]

        def refresh_a(beta_):
            P = np.zeros((len(vt), 2))
            P[cand_a] = proj_a(beta_, cand_a)
            idx = fsil.face_edge_vertices(P, cand_a, tg, max(3.0, 0.012 * fh_px))
            sel = idx >= 0
            return idx[sel], np.array([t["x"] for t, k in zip(tg, sel) if k])

        def edge_rms_a(beta_, ids, xs):
            return float(np.sqrt(np.mean((proj_a(beta_, ids)[:, 0] - xs) ** 2))) if len(ids) else float("inf")

        def lmk_rms_a(q):
            return float(np.sqrt(np.mean(np.sum((project_persp((rodrigues(q[1:4]) @ landmarks3d(q).T).T, np.exp(q[0]),
                                                                float(np.exp(q[6])), q[4], q[5])[0] - obs2d) ** 2, axis=1))))
        anchored_rep = {"stage": "2e_anchored", "targets": len(tg)}
        if len(tg) >= 20:
            ids_a, xs_a = refresh_a(beta0)
            e_before = edge_rms_a(beta0, ids_a, xs_a)
            obs_o = pg.outline_observation(e_before, fh_px)
            anchored_rep.update(edge_rms_px_before=e_before, observation=obs_o, lmk_rms_px_before=lmk_rms_a(qx))
            if obs_o["accept"]:
                S_anch = S50[anch_ids]                                    # (n, 3, 50)
                b = beta0.copy()
                for _ in range(3):
                    ids_a, xs_a = refresh_a(b)

                    # no res_joint here: it lacks the profile terms that set beta0 in 2b and pulls beta back to
                    # the pre-profile optimum (measured on scanstore: edge residual rose). The landmarks are held by
                    # the anchor (eyes, nose, lips) and checked after the fit; a ridge keeps beta near beta0.
                    def res_a(bb, ids_=ids_a, xs_=xs_a):
                        r_edge = proj_a(bb, ids_)[:, 0] - xs_
                        r_anch = pg.OUTLINE_ANCHOR_W * px_per_m * (S_anch @ (bb - beta0)).ravel()
                        return np.concatenate([r_edge, r_anch, pg.OUTLINE_RIDGE * (bb - beta0)])
                    b = least_squares(res_a, b, bounds=(lb[idx_b0:idx_e0], ub[idx_b0:idx_e0]), max_nfev=60).x
                q_try = qx.copy(); q_try[idx_b0:idx_e0] = b
                ids1, xs1 = refresh_a(b)
                e_after = edge_rms_a(b, ids1, xs1)
                V1n = vt + S50 @ b
                fd = pg.displacement_mm(V1n, V0n, np.asarray(masks_a["face"]))
                ad = pg.displacement_mm(V1n, V0n, anch_ids)
                l_after = lmk_rms_a(q_try)
                reasons = []
                if not e_after < e_before:
                    reasons.append(f"edge residual {e_before:.1f} -> {e_after:.1f} px")
                if not l_after <= (1 + pg.FRONT_MAX_RISE) * anchored_rep["lmk_rms_px_before"] + pg.FRONT_MAX_RISE_PX:
                    reasons.append(f"front landmark RMS {anchored_rep['lmk_rms_px_before']:.2f} -> {l_after:.2f} px")
                if not fd["max_mm"] <= pg.FACE_MAX_DISP_MM:
                    reasons.append(f"face moved {fd['max_mm']:.2f} mm (> {pg.FACE_MAX_DISP_MM})")
                if not ad["max_mm"] <= pg.CRANIUM_MAX_FOREHEAD_MM:
                    reasons.append(f"unobserved region moved {ad['max_mm']:.2f} mm (> {pg.CRANIUM_MAX_FOREHEAD_MM})")
                anchored_rep.update(edge_rms_px_after=e_after, lmk_rms_px_after=l_after, face_disp=fd, anchored_disp=ad,
                                    free_vertices=int(len(free_ids)), accepted=not reasons, reasons=reasons)
                if not reasons:
                    qx = q_try
        outline_report = {**outline_report, "anchored": anchored_rep}
        print("anchored outline:", json.dumps(anchored_rep, default=float), file=sys.stderr)
    dump_stage("s2e_outline", qx)
    # Stage 2c: cranium silhouette. Landmarks stop at the brows, so without this the skull stays FLAME's mean skull.
    # The photo's head outline above the brows (front + each profile) pulls the skull where it shows skin and only
    # caps it where hair covers it. Kept only if the landmark and profile fits stay as good (closed-loop gate).
    crane_report = {}
    crane_deform = None
    if CRANIUM_FIT:
        q_full = solm.x.copy() if side_fits else qx.copy()
        crane_report, q_new = fit_cranium(q_full, side_fits, front_parse, obs2d, bgr.shape, out_dir, side_views_data, dict(
            vt=vt, S50=S50, F=F, idx_b0=idx_b0, idx_e0=idx_e0, total_q=total_q, n_side=(16 if side_fits else 0),
            base=total_q, res_joint=res_joint, res_mv=(res_mv if side_fits else None), lmk3=landmarks3d,
            side_residuals=(side_residuals if side_fits else None), L_T=L_T, L_S=L_S, L_E=L_E,
            bounds=((lb2, ub2) if side_fits else (lb, ub)),
            parse_boxes={k: v.get("parse_box") for k, v in al_views.items()},
            images={"front": bgr, **{sf["name"]: side_views_data[sf["view_index"]][0] for sf in side_fits}}))
        crane_deform = q_new            # (CraniumDeform, params, q with the refined front camera) or None
        if crane_deform is not None:
            qx = qx.copy()
            qx[0:7] = crane_deform[2][0:7]
        print("cranium fit:", json.dumps(crane_report), file=sys.stderr)
        if mv_report is not None:
            mv_report["cranium"] = crane_report

    sc = float(np.exp(qx[0]))
    R_cam = rodrigues(qx[1:4])
    tx, ty = float(qx[4]), float(qx[5])
    f_px = float(np.exp(qx[6]))
    beta = qx[idx_b0:idx_e0]
    psi = qx[idx_e0:idx_e1]
    jaw_rad = float(qx[idx_e1]) if JAW_FIT else 0.0
    if prior_report.get("used"):     # how far the photo evidence moved the identity away from the learned prior
        prior_report["fit_departure_rms_mm"] = float(np.sqrt(np.mean(np.sum((S50 @ (beta - beta_prior)) ** 2, axis=1))) * 1000.0)

    # Measure raw FLAME landmark RMS
    L3_fit = landmarks3d(qx)
    X_fit = (R_cam @ L3_fit.T).T
    px_fit, ps_fit = project_persp(X_fit, sc, f_px, tx, ty)
    rms_px_raw = float(np.sqrt(np.mean(np.sum((px_fit - obs2d) ** 2, axis=1))))

    dump_stage("s2c_pre_hint", qx)
    # Legacy fallback left_path depth hint if no alignment.json side points were provided
    if not side_ratios and left_path and left_path.exists() and not obs_reports and proute.LEGACY_HINT:
        _, lms_l, _, _ = detect_face(left_path)
        if lms_l is not None:
            profile_span = abs(float(lms_l[4, 0] - lms_l[133, 0]))
            eye_ear_span = max(1e-4, abs(float(lms_l[133, 0] - lms_l[234, 0])))
            ratio_nose = profile_span / eye_ear_span
            if 0.25 < ratio_nose < 0.70:
                target_dz = np.clip((ratio_nose - 0.36) * 1.2, -1.5, 1.5)
                beta[4] = np.clip(0.5 * beta[4] + 0.5 * target_dz, -3.0, 3.0)

    # Reconstruct clean NEUTRAL-POSED identity 3D head (discard temporary expression psi!)
    V_neutral_5023 = vt + S50 @ beta
    if crane_deform is not None:
        V_neutral_5023 = crane_deform[0].apply(V_neutral_5023, crane_deform[1])
    if STAGE_DUMP:
        stage_dump["s2c_cranium"] = V_neutral_5023.astype(np.float32)
    # photo pose = expression + jaw, measured on the undeformed head (the cranium stage pins the face)
    V_posed_5023 = V_neutral_5023 + (posed(np.arange(len(vt)), beta, psi, jaw_rad) - (vt + S50 @ beta))

    masks = pickle.load(open(FLAME_MASKS, "rb"), encoding="latin1")
    # Stage 2f (phase 13): the photos' own skin detail measures the surface where two photos overlap. Accepted, it
    # replaces the landmark fit's shape, camera and photo expression; else everything above stands.
    import photo_refine
    import photo_skin
    import photo_stereo
    full_skin = photo_skin.MODE == "full" and np.all(obs2d >= 0) and landmarks_json is None
    photos, stereo = None, None
    if full_skin or photo_stereo.MODE != "off":
        yaw_front = -float(view_weights.get("yaw_deg", 0.0)) if isinstance(view_weights, dict) else 0.0
        photos = photo_refine.load_photos((front_path, bgr, lms, yaw_front), aux_views or [], detect_face, MP_TO_IBUG68)
        stereo_model = photo_stereo.load_model(gen_fd, lmk_f, lmk_b, np.r_[np.asarray(masks["left_eyeball"]), np.asarray(masks["right_eyeball"])])
        if prior_report.get("used") and len(photos) > 1:
            stereo = photo_refine.stereo(photos, identity_prior, stereo_model)
    stereo_used = bool(stereo and stereo["report"].get("accepted"))
    if stereo_used:
        fv = stereo["views"]["front"]
        V_neutral_5023 = vt_gen + stereo_model["S"] @ stereo["shape"]
        V_posed_5023 = V_neutral_5023 + stereo["expr_basis"] @ fv.psi
        cam_ = photo_refine.camera_from_view(fv, V_posed_5023[::7])
        stereo["report"]["front_camera_error_px"] = round(cam_["error_px"], 2)
        R_cam, sc, f_px, tx, ty = cam_["R"], cam_["sc"], cam_["f_px"], cam_["tx"], cam_["ty"]
        px_fit, ps_fit = project_persp((R_cam @ np.einsum("lk,lkc->lc", lmk_b, V_posed_5023[F[lmk_f]]).T).T, sc, f_px, tx, ty)
        rms_px_raw = float(np.sqrt(np.mean(np.sum((px_fit - obs2d) ** 2, axis=1))))
    # Stage 2g: the front photo's dense points (alae, lip outline, lids, brows) and face edge
    dense_report = {"accepted": False, "reason": "not run"}
    front_edited = any(isinstance(p_, dict) and p_.get("edited") for p_ in fv_pts.values())
    if full_skin and not stereo_used and not front_edited:
        import photo_dense
        V_neutral_5023, V_posed_5023, cam_, dense_report = photo_dense.fit(
            V_neutral_5023, V_posed_5023, np.asarray(gen_fd["shapedirs"]), masks,
            {"R": R_cam, "sc": sc, "f_px": f_px, "tx": tx, "ty": ty}, lms, iod_px,
            posed(np.arange(len(vt)), beta, 0.0 * psi, jaw_rad) - (vt + S50 @ beta) if jaw_rad else 0.0)
        if dense_report["accepted"]:
            psi = np.array(dense_report.pop("psi"))
            R_cam, sc, f_px, tx, ty = (cam_[k] for k in ("R", "sc", "f_px", "tx", "ty"))
            px_fit, ps_fit = project_persp(np.einsum("lk,lkc->lc", lmk_b, V_posed_5023[F[lmk_f]]) @ R_cam.T, sc, f_px, tx, ty)
        print("dense front fit:", json.dumps(dense_report), file=sys.stderr)
    lids_report = None
    if full_skin:
        balls = [np.asarray(masks["right_eyeball"]), np.asarray(masks["left_eyeball"])]
        L_n, L_p = (np.einsum("lk,lkc->lc", lmk_b, V[F[lmk_f]]) for V in (V_neutral_5023, V_posed_5023))
        px_l, ps_l = project_persp(L_p @ R_cam.T, sc, f_px, tx, ty)
        d_n, d_p, lids_report = photo_refine.fit_lids(V_neutral_5023, V_posed_5023, L_n, L_p, px_l, ps_l, obs2d, balls,
                                                      np.setdiff1d(np.arange(len(V_neutral_5023)), np.concatenate(balls)))
        V_neutral_5023, V_posed_5023 = V_neutral_5023 + d_n, V_posed_5023 + d_p
        print("eyelid opening:", json.dumps(lids_report), file=sys.stderr)
    # Stage 2h: what is left between the finished fit and the calibrated dense points of the front photo
    warp_report = {"accepted": False, "reason": "not run"}
    if full_skin and not stereo_used and not front_edited:
        import photo_warp
        if photo_warp.available():
            pts_w, sd_w = photo_warp.detect(bgr, [*obs2d.min(0), *obs2d.max(0)])
            d_n, d_p, cam_, warp_report = photo_warp.fit(V_neutral_5023, V_posed_5023, masks,
                                                         {"R": R_cam, "sc": sc, "f_px": f_px, "tx": tx, "ty": ty}, pts_w, sd_w, iod_px)
            if warp_report["accepted"]:
                V_neutral_5023, V_posed_5023 = V_neutral_5023 + d_n, V_posed_5023 + d_p
                turned = [photo_warp.detect(q["bgr"], [*q["lms68"].min(0), *q["lms68"].max(0)]) for q in photos[1:]]
                d_n, warp_report["nose"] = photo_warp.nose_from_turned(
                    V_posed_5023, F, np.r_[masks["left_eyeball"], masks["right_eyeball"]], cam_, pts_w, turned)
                V_neutral_5023, V_posed_5023 = V_neutral_5023 + d_n, V_posed_5023 + d_n
                R_cam, sc, f_px, tx, ty = (cam_[k] for k in ("R", "sc", "f_px", "tx", "ty"))
                px_fit, ps_fit = project_persp(np.einsum("lk,lkc->lc", lmk_b, V_posed_5023[F[lmk_f]]) @ R_cam.T, sc, f_px, tx, ty)
        else:
            warp_report["reason"] = "landmark model not installed"
        print("photo points:", json.dumps(warp_report), file=sys.stderr)
    # the person's own ears (phase 14): from here every stage sees the fitted auricles
    import photo_ears
    seen_views, ears_report, around, around_report = None, None, [], {}
    around_photos = {n: p for n, p in (around_photos or {}).items() if p}
    if full_skin:
        try:
            seen_views = photo_refine.photo_views(out_dir, photos, {"R": R_cam, "sc": sc, "f_px": f_px, "tx": tx, "ty": ty},
                                                  stereo if stereo_used else None, stereo_model, V_neutral_5023)
            try:                             # side and back photos: placed on the finished head, for the ears and the hair
                import photo_around
                around, around_report = photo_around.views_around(
                    out_dir, V_neutral_5023, F, [np.asarray(masks["right_eyeball"]), np.asarray(masks["left_eyeball"])],
                    [np.asarray(masks["left_ear"]), np.asarray(masks["right_ear"])],
                    np.einsum("lk,lkc->lc", lmk_b, V_neutral_5023[F[lmk_f]]), R_cam, seen_views[0],
                    [(n, p) for n, p in around_photos.items() if n != "back"], around_photos.get("back"), log=lambda s: print(s, file=sys.stderr))
            except (np.linalg.LinAlgError, cv2.error, ValueError) as e:
                around, around_report = [], {"error": f"{type(e).__name__}: {e}"[:200]}
            V_e, ears_report = photo_ears.fit(V_neutral_5023, F, masks["left_ear"], masks["right_ear"], seen_views + around,
                                              log=lambda s: print(s, file=sys.stderr))
            V_neutral_5023, V_posed_5023 = V_e, V_posed_5023 + (V_e - V_neutral_5023)
        except (np.linalg.LinAlgError, cv2.error, ValueError) as e:
            ears_report = {"accepted": False, "reason": f"failed: {type(e).__name__}: {e}"[:200]}
    if stereo is not None:
        print("photo stereo:", json.dumps(stereo["report"]), file=sys.stderr)
    op = np.load(TRANSFER_NPZ)
    eyeball_set = set(masks["left_eyeball"].tolist()) | set(masks["right_eyeball"].tolist())
    verts_f5 = np.asarray(op["verts_f5"], dtype=np.float64)

    V_obj = verts_f5 + apply_transfer(V_neutral_5023 - verts_f5[:5023], op)
    V_obj_posed = verts_f5 + apply_transfer(V_posed_5023 - verts_f5[:5023], op)

    if DEBUG_STAGES:
        write_obj_like(out_dir / "stage_transfer.obj", V_obj)
    # Stage 3: Regularized 3D Gaussian RBF landmark warp on high-res mesh (< 10 px RMS, smooth profile falloff)
    # Find FLAME transfer landmark coordinates on V_obj_posed matching L3_fit
    L_n_5023 = np.einsum("lk,lkc->lc", lmk_b, V_neutral_5023[F[lmk_f]])
    L_p_5023 = np.einsum("lk,lkc->lc", lmk_b, V_posed_5023[F[lmk_f]])
    err_2d = obs2d - px_fit  # (68, 2) px
    dx_cam = err_2d[:, 0] / np.maximum(ps_fit, 1e-3)
    dy_cam = -err_2d[:, 1] / np.maximum(ps_fit, 1e-3)
    d3_cam = np.stack([dx_cam, dy_cam, np.zeros_like(dx_cam)], axis=1)
    d3_lmk = (R_cam.T @ d3_cam.T).T
    # Phase 20 likeness: only landmarks whose MediaPipe and FLAME meanings agree may pull the mesh (brows, nose bridge,
    # eyes), by at most RBF_CAP_M. The jaw contour (2D silhouette vs fixed 3D points), the nostrils / alae (different
    # anatomical points) and the mouth (the photo smiles; the head is neutral) are held at zero - forcing them widened the
    # nose, blew up the nostrils, widened the mouth and dented the cheeks.
    trust = np.zeros(68, bool)
    trust[17:31] = True     # brows + nose bridge / tip line
    trust[36:48] = True     # eyes
    if stereo_used or dense_report["accepted"] or warp_report["accepted"]:
        trust[:] = False    # a measured surface is not bent back toward landmark guesses
    d3_lmk[~trust] = 0.0
    d3_norm = np.linalg.norm(d3_lmk, axis=1, keepdims=True)
    d3_lmk *= np.minimum(1.0, RBF_CAP_M / np.maximum(d3_norm, 1e-9))

    sigma_rbf = 0.022
    diff_ll = L_p_5023[:, None, :] - L_p_5023[None, :, :]
    K_ll = np.exp(-np.sum(diff_ll ** 2, axis=2) / (2.0 * sigma_rbf ** 2))
    W_rbf = np.linalg.solve(K_ll + 0.022 * np.eye(68), d3_lmk)

    # Evaluate smoothly across facial vertices (taper to 0 away from facial landmarks; shift eyeballs rigidly)
    face_ctr = L_p_5023.mean(axis=0)
    dist_ctr = np.linalg.norm(V_obj_posed - face_ctr[None, :], axis=1)
    face_w = np.clip((0.115 - dist_ctr) / 0.030, 0.0, 1.0)
    diff_vl = V_obj_posed[:, None, :] - L_p_5023[None, :, :]
    K_vl = np.exp(-np.sum(diff_vl ** 2, axis=2) / (2.0 * sigma_rbf ** 2))
    delta_v = (K_vl @ W_rbf) * face_w[:, None]
    dv_n = np.linalg.norm(delta_v, axis=1, keepdims=True)
    delta_v *= np.minimum(1.0, RBF_CAP_M / np.maximum(dv_n, 1e-9))
    for eye_idx in (op["eye_l_v"], op["eye_r_v"]):
        eye_shift = delta_v[eye_idx].mean(axis=0)
        delta_v[eye_idx] = eye_shift
    V_obj += delta_v
    V_obj_posed += delta_v

    # The cheek-width residual is the front-only fallback for the parsed outline stage: it runs when that stage did not
    # run or was rejected. Multi-view and Workspace fits stay under their own silhouette gates.
    if (FACE_OUTLINE_FIT and not outline_report.get("accepted") and not side_views_data and not left_path
            and not right_path and not al_views and landmarks_json is None and proute.cheek_fallback_allowed() and not stereo_used):
        dx, report = fit_cheek_width(V_posed_5023, masks, obs2d, R_cam, sc, f_px, tx, ty, W_img)
        if report:
            # Transfer the same residual to the editable head after the central landmark warp.
            # Keep the original photo projection for UV baking so the wider silhouette
            # cannot sample background or sideburns as cheek skin and facial hair.
            residual = np.zeros_like(V_posed_5023)
            residual[:, 0] = dx
            V_obj += apply_transfer(residual, op)
            V_neutral_5023[:, 0] += dx
            V_posed_5023[:, 0] += dx
            outline_report.update(report)
            L_p_5023 = np.einsum("lk,lkc->lc", lmk_b, V_posed_5023[F[lmk_f]])

    # the base head's own relief stays off this person's face
    import studio_surface
    settle = studio_surface.Settle(verts_f5, F, parse_skin_triangles(NEUTRAL_OBJ)[1], masks,
                                   np.r_[masks["left_eyeball"], masks["right_eyeball"]])
    V_obj = settle.place(V_obj, V_obj[:5023])
    V_obj_posed = settle.place(V_obj_posed, V_obj_posed[:5023])
    if (ears_report or {}).get("accepted"):
        import ear_surface
        head = ear_surface.read_skin(NEUTRAL_OBJ)
        auricles = ear_surface.ear_points(V_obj, head[1], head[2], head[3])
        V_obj, V_obj_posed = (ear_surface.smooth(q, head[2], auricles) for q in (V_obj, V_obj_posed))

    # Measure post-RBF landmark RMS including the independent silhouette correction
    L_warped = L_p_5023 + (K_ll @ W_rbf)
    X_after = (R_cam @ L_warped.T).T
    px_after, _ = project_persp(X_after, sc, f_px, tx, ty)
    rms_px = float(np.sqrt(np.mean(np.sum((px_after - obs2d) ** 2, axis=1))))

    # the subject's FLAME meshes (neutral identity and the photo pose) for the scan-base Headshot wrap (scan_wrap.py)
    np.save(out_dir / "flame_neutral.npy", V_neutral_5023.astype(np.float32))
    if STAGE_DUMP:
        np.savez(out_dir / "stage_neutrals.npz", final=V_neutral_5023.astype(np.float32), **stage_dump)
        np.savez(out_dir / "stage_q.npz", idx=np.array([idx_b0, idx_e0, idx_e1]), **stage_q)
    np.save(out_dir / "flame_posed.npy", V_posed_5023.astype(np.float32))
    if DEBUG_STAGES:
        write_flame_obj(out_dir / "stage_flame_neutral.obj", V_neutral_5023, F)

    # Write reconstructed head.obj, head.mtl, rig.json, eye.png, skin.png
    head_obj = out_dir / "head.obj"
    head_mtl = out_dir / "head.mtl"
    rig_json = out_dir / "rig.json"
    skin_png = out_dir / "skin.png"
    eye_png = out_dir / "eye.png"

    rig = json.load(open(NEUTRAL_RIG))
    rig["photo_flame_expression"] = photo_flame_rig_entry(V_neutral_5023, V_posed_5023, op, bs)
    smile = settle.place(np.asarray(rig["photo_flame_expression"]["vertex_delta"]), V_posed_5023 - V_neutral_5023)
    rig["photo_flame_expression"]["vertex_delta"] = smile.tolist()
    if lids_report and all(v["photo_mm"] >= 3.5 for v in lids_report.values()):
        # the fitted expression has the photo's eyelid opening already; the blink estimate on top would close the eyes further
        rig["photo_flame_expression"].update(blink=0.0, blink_left=0.0, blink_right=0.0)
    uvs, tris_v, tris_vt = parse_skin_triangles(NEUTRAL_OBJ)
    if eye_render and not (al_views or landmarks_json or left_path or right_path):
        from photo_orbit import socket_field, socket_shifts

        _, native, native_bs, error = detect_face(eye_render)
        if not error:
            centers = np.array([V_obj[op[key]].mean(axis=0) for key in ("eye_l_v", "eye_r_v")])
            camera = dict(R=R_cam, sc=sc, f_px=f_px)
            shifts = socket_shifts(lms[:, :2], native[:, :2], camera, centers, [bs, native_bs])
            if shifts is not None:
                field = socket_field(V_obj, centers, shifts)
                delta = np.asarray(rig["photo_flame_expression"]["vertex_delta"])
                # Include stationary neighbours around both supports. Check
                # the production skin, including the extra lining triangles.
                near = np.zeros(len(V_obj), dtype=bool)
                for center in centers:
                    near |= np.linalg.norm(V_obj - center, axis=1) < .030
                faces = tris_v[near[tris_v].any(axis=1)]
                if (not field[masks["nose"]].any()
                        and all(safe_lip_motion(V_obj + amount * delta, field, faces) for amount in (0., .5, 1.))):
                    V_obj += field
                    rig["photo_socket_shift_m"] = dict(zip(("left", "right"), shifts.tolist()))

    lines_out = []
    vi = 0
    with open(NEUTRAL_OBJ, "r") as f:
        for line in f:
            if line.startswith("mtllib "):
                lines_out.append("mtllib head.mtl\n")
            elif line.startswith("v "):
                x, y, z = V_obj[vi]
                lines_out.append(f"v {x:.6f} {y:.6f} {z:.6f}\n")
                vi += 1
            else:
                lines_out.append(line)
    head_obj.write_text("".join(lines_out))

    eye_ok = sample_iris_profile_and_make_eye(bgr, lms, P13 / "pipeline/eye_texture.py", eye_png, photo_tone=full_skin)
    mtl_txt = asset("heads/neutral_studio_head.mtl").read_text()
    mtl_txt = mtl_txt.replace("../skin/skin_neutral_base.png", "skin.png")
    if eye_ok:
        mtl_txt = mtl_txt.replace("map_Kd eye_face5_opushp.png", "map_Kd eye.png")
    else:
        eye_tex_abs = asset("heads/eye_face5_opushp.png").resolve().as_posix()
        mtl_txt = mtl_txt.replace("map_Kd eye_face5_opushp.png", f"map_Kd {eye_tex_abs}")
    head_mtl.write_text(mtl_txt)

    rig["eye_rig"]["left"]["center"] = [float(v) for v in V_obj[op["eye_l_v"]].mean(axis=0)]
    rig["eye_rig"]["right"]["center"] = [float(v) for v in V_obj[op["eye_r_v"]].mean(axis=0)]
    # Correct only the PhotoMatch rig delta. Keep the fitted FLAME meshes,
    # dental anchors, UV projection and editable rest pose unchanged.
    if (landmarks_json is None and not fv_pts and np.all(obs2d[48:] > 0)
            and np.all(obs2d[48:] < [W_img, H_img])):
        entry = rig["photo_flame_expression"]
        delta = np.asarray(entry["vertex_delta"])
        posed = V_obj[:len(vt)] + delta[:len(vt)]
        lm = np.einsum("lk,lkc->lc", lmk_b, posed[F[lmk_f]])
        correction = photo_lip_correction(posed, lm, obs2d, rig["jaw_rotation_weights"][:len(vt)], bs, R_cam)
        correction[np.setdiff1d(np.arange(len(vt)), masks["lips"])] = 0
        moving = np.flatnonzero(correction.any(axis=1))
        # Match AnatomyController's late smoothstep. A correction safe at full
        # intensity can still intersect the opposite lip during interpolation.
        if len(moving):
            for t in np.linspace(0.1, 1.0, 10):
                partial = V_obj[:len(vt)] + (0.8 + 0.2 * t) * delta[:len(vt)]
                if not safe_lip_motion(partial, correction * (t * t * (3 - 2 * t)), F):
                    break
            else:
                entry["lip_closure"] = [[int(i), *correction[i].tolist()] for i in moving]
    with open(rig_json, "w") as f:
        json.dump(rig, f)

    # Project frontal + optional side skin & extract eye/brow/hair appearance
    # hair lying over a jaw can read as beard coverage; an explicit "female" says there is none to grow
    fh_res, fh_meta = (None, {"detected": False, "skipped": "gender female"}) if gender == "female" else analyse_facial_hair(bgr, lms, front_parse)
    iris_tint, iris_bright, brow_eu, hair_eu, hair_pheo = project_frontal_uv_skin(
        bgr, lms, V_obj_posed, R_cam, sc, tx, ty, uvs, tris_v, tris_vt, eyeball_set, SKIN_NEUTRAL, skin_png,
        f_px=f_px, front_parsing=front_parse, side_views=side_views_data, facial_hair=fh_res
    )
    skin_report = {"mode": "legacy"}
    if full_skin and seen_views:
        try:
            def to_object(V):
                return verts_f5 + apply_transfer(V - verts_f5[:5023], op) + (delta_v if not stereo_used else 0.0)
            if warp_report["accepted"]:       # the head meets the photo's lids and lips; bent to the old landmarks they landed beside them
                seen_views[0]["obs68"] = None
            skin_report = {"mode": "full", **photo_refine.skin(
                out_dir, seen_views + around, V_obj_posed, np.einsum("lk,lkc->lc", lmk_b, V_obj_posed[F[lmk_f]]), to_object, stereo_model,
                uvs, tris_v, tris_vt, V_neutral_5023, np.r_[masks["left_ear"], masks["right_ear"]],
                ears_fitted=bool(ears_report and ears_report["accepted"]))}
            # brows and short stubble are in the skin now; strands on top would draw them twice
            # (a generated skin has no hair in it: there every beard, short stubble too, grows as strands)
            import skin_generate
            if skin_generate.MODE != "photo":
                pass
            elif fh_meta.get("detected") and fh_meta.get("peak_region_coverage", 0.0) < BEARD_STRANDS_MIN:
                fh_meta.update(detected=False, in_skin=True)
            elif fh_meta.get("detected"):
                photo_refine.dense_beard_only(out_dir / "beard_coverage.png")
        except Exception as e:      # the first baker's skin.png is still there
            skin_report = {"mode": "legacy", "error": f"{type(e).__name__}: {e}"[:300]}
            print(f"Warning: full-face skin failed, central skin kept ({skin_report['error']})", file=sys.stderr)
    if (out_dir / "beard_coverage.png").exists() and fh_meta.get("detected"):
        fh_meta["beard_coverage_png"] = str((out_dir / "beard_coverage.png").resolve())
    shaved = {}
    dense = fh_meta.get("peak_region_coverage", 0.0) >= BEARD_STRANDS_MIN
    if skin_report["mode"] == "full" and fh_meta.get("detected") and dense:      # the skin under the beard, for another beard or none
        import photo_beard
        shaved = photo_beard.build(out_dir)
    if skin_report["mode"] == "full" and skin_generate.MODE != "photo":
        try:                                                           # the projected photo is measured, the skin is generated
            made = skin_generate.build(out_dir, fresh=True, psi=psi, hairy=skin_generate.bearded(fh_meta))
            made.pop("skin_png")
            shaved = made
        except (cv2.error, OSError, ValueError, KeyError) as e:
            print(f"Warning: no generated skin, the photographed one is kept ({type(e).__name__}: {e})", file=sys.stderr)
    fh_meta["skin_provenance_png"] = str((out_dir / "skin_provenance.png").resolve())

    tq_parses = []
    if full_skin and skin_report["mode"] == "full":
        for q in photos[1:]:
            lab = cv2.imread(str(out_dir / f"parse_{q['name']}.png"), cv2.IMREAD_GRAYSCALE)
            if lab is not None and lab.shape == q["bgr"].shape[:2]:
                tq_parses.append((q["bgr"], lab))
    g_blend = -0.85 if gender == "male" else (0.85 if gender == "female" else 0.0)
    shape_pc = beta[:24].tolist()

    hair_photo = photo_hair_metrics(bgr, lms, front_parse, left_path, right_path, [p for _, p in tq_parses],
                                    gender == "male" or gender != "female" and max(
                                        fh_meta.get("regions", {}).get(k, {}).get("coverage", 0.0) for k in ("moustache", "chin")) > 0.08)
    # the person's own hair (phase 14): the measured map refines the starting style; without it the style stands
    import photo_hair
    hair_measured = None
    if seen_views and photo_hair.MODE != "off" and hair_photo.get("front"):
        try:
            m = photo_hair.measure(V_neutral_5023, F, np.r_[masks["left_ear"], masks["right_ear"]],
                                   [np.asarray(masks["right_eyeball"]), np.asarray(masks["left_eyeball"])], seen_views + around, hair_photo.get("init"),
                                   log=lambda s: print(s, file=sys.stderr))
            hair_measured = m
            if m:
                init = hair_photo.setdefault("init", {}) or {}
                init.update({"class": m["report"].get("class"), "base_style": m["base_style"], "fields": {**init.get("fields", {}), **m["fields"]}})
                hair_photo["init"], hair_photo["measured"] = init, m["report"]
                if m["report"].get("hair_seen"):                 # a ring of hair around a bald crown is hair
                    hair_photo["front"]["bald"] = False
        except (np.linalg.LinAlgError, cv2.error, ValueError) as e:
            hair_photo["measured"] = {"error": f"{type(e).__name__}: {e}"[:200]}

    hair_colour_measured = False
    if skin_report["mode"] == "full":
        # the light on the hair is the light on the skin: its cast, and an underexposed photo lifted towards medium skin
        import hair_analysis
        lum = float(np.dot(skin_report["tone_linear"], (0.2126, 0.7152, 0.0722)))
        colour = hair_analysis.hair_colour([(bgr, front_parse)] + tq_parses + [(v["bgr"], v["parse"]) for v in around], np.asarray(skin_report["cast_gain"]) * np.clip(0.30 / max(lum, 1e-3), 1.0, 2.0),
                                           clipped=(hair_photo.get("init") or {}).get("class") == "short"
                                           and not (around and (hair_photo.get("measured") or {}).get("clipped_share", 1.0) < 0.3))
        if colour is not None:
            hair_eu, hair_pheo = melanin_from_colour(hair_analysis.fibre_colour(colour))
            hair_eu = hair_analysis.black_hair(hair_eu, hair_pheo, brow_eu, (hair_photo.get("front") or {}).get("hair_lum"))
            hair_colour_measured = True
            if hair_measured is not None and around:             # seen from all sides: the colour as a map over the head
                gain = np.asarray(skin_report["cast_gain"]) * np.clip(0.30 / max(lum, 1e-3), 1.0, 2.0)
                hair_photo["init"]["fields"]["photoHair"] = photo_hair.tinted(hair_measured, melanin_sigma(hair_eu, hair_pheo), gain)
            gray = hair_analysis.gray_share(colour) if not around and (hair_photo.get("init") or {}).get("class") == "short" else 0.0
            if gray > 0.05:                                      # light without any warmth: grey hair, not blond
                hair_eu, hair_pheo = max(hair_eu, 8.0), 0.2
                if hair_photo.get("init"):
                    hair_photo["init"].setdefault("fields", {})["gray"] = round(gray, 2)

    fields = (hair_photo.get("init") or {}).get("fields") or {}
    if fields.get("photoHair") and not skin_generate.bearded(fh_meta):
        fields["photoHair"] = photo_hair.without_sideburns(fields["photoHair"])

    import hair_analysis
    meta = {
        "ok": True,
        "head_obj": str(head_obj),
        "rig_json": str(rig_json),
        "skin_png": str(skin_png),
        **shaved,
        "eye_png": str(eye_png) if eye_ok else "",
        "front_photo": str(front_path.resolve()),
        "img_width": int(W_img),
        "img_height": int(H_img),
        "landmarks_68_px": [[float(x), float(y)] for x, y in obs2d],
        "gender": gender,
        "gender_blend": g_blend,
        "shape_pc": [float(x) for x in shape_pc],
        "iris_tint": [1.0, 1.0, 1.0] if eye_ok else [float(x) for x in iris_tint],
        "iris_brightness": 0.90 if eye_ok else iris_bright,
        "brow_eumelanin": hair_analysis.brow_shade(brow_eu, hair_eu),
        "hair_eumelanin": hair_eu,
        "hair_pheomelanin": hair_pheo,
        "lmk_rms_px_raw": rms_px_raw,
        "lmk_rms_px": rms_px,
        "iod_px": iod_px,
        "focal_px": f_px,
        "euler_deg": [float(x) for x in np.degrees(qx[1:4])],
        "multiview": mv_report,
        "aux_views": aux_report,
        "dense_fit": dense_report,
        "photo_points": warp_report,
        "photo_stereo": stereo["report"] if stereo else {"accepted": False, "reason": "one photo" if not aux_views else "not run"},
        "photo_skin": skin_report,
        "eyelid_opening": lids_report,
        "photo_ears": ears_report,
        "ears_smoothed": bool((ears_report or {}).get("accepted")),
        "photos_around": around_report,
        "brows_in_skin": skin_report["mode"] == "full",
        "face_outline": outline_report,
        "observations": observations,
        "identity_prior": prior_report,
        "numerics": {**numerics.report(), "solver": list(SOLVER_TRACE)},
        "camera": {"R": R_cam.tolist(), "sc": sc, "f_px": f_px, "tx": tx, "ty": ty, "model": "project_persp"},
        "expression_psi": [float(x) for x in psi],
        "jaw_pose_deg": float(np.degrees(jaw_rad)),
        "view_weights": view_weights,
        "jaw_fit": {"mode": JAW_FIT_MODE, "active": bool(JAW_FIT), "mediapipe_jawOpen": jaw_open_bs, "gate": JAW_OPEN_GATE},
        "expression_evaluation": {
            "neutral": "head.obj and Neutral preset; no photo expression displacement",
            "photo_matched": "PhotoMatchFLAME preset / face.expression name=photo_flame; expression-only rig vertex_delta",
        },
        "photo_detail": json.loads((out_dir / "photo_relief.json").read_text()) if (out_dir / "photo_relief.json").exists() else {"enabled": False},
        "facial_hair": fh_meta,
        "source_photos": {k: str(Path(v).resolve()) for k, v in (("front", front_path), ("left", left_path), ("right", right_path),
                                                                        ("back", around_photos.get("back"))) if v},
        "hair_photo": hair_photo,
    }
    hints = appearance_hints(alignment_dir, al_views, bgr, front_parse, iod_px, lms)
    if hair_colour_measured:                 # the hints' colour is a rough guess from the aligned crops, and its streaks look dyed
        hints = {k: v for k, v in hints.items() if k not in ("hair_eumelanin", "hair_pheomelanin") and not k.startswith("hair_highlight")}
    meta.update(hints)
    if not proute.is_default():            # research routing (phase 10) is recorded; the default meta is unchanged
        meta["routing"] = proute.provenance()
    if not lmk_report["default"]:
        meta["landmark_embedding"] = lmk_report
    with open(out_dir / "character_meta.json", "w") as f:
        json.dump(meta, f, indent=2)
    print(json.dumps(meta, indent=2))
    return meta


def auto_align(front: Path, left: Path | None, right: Path | None, out_dir: Path) -> Path | None:
    """Side photos without a Photo Workspace alignment folder (the bridge's photo.build, scripted builds): run the same
    observation steps the workspace runs (BiSeNet parsing + MediaPipe, then the named profile points) into
    <out>/align, so the multi-view and cranium stages see the side views. FB_PHOTO_AUTO_ALIGN=0 restores the old
    front-only fit. Any failure falls back to that, with a warning."""
    import os, subprocess
    if os.environ.get("FB_PHOTO_AUTO_ALIGN", "1") == "0":
        return None
    al = out_dir / "align"
    here = Path(__file__).resolve().parent
    views = [f"front={front.resolve()}"]
    for name, p in (("left", left), ("right", right)):
        if p is not None and p.is_file():
            views.append(f"{name}={p.resolve()}")
    env = dict(os.environ, PYTHONUTF8="1")
    try:
        al.mkdir(parents=True, exist_ok=True)
        for args in ([str(here / "prepare_photo_views.py"), str(al)] + views, [str(here / "photo_points.py"), str(al)]):
            r = subprocess.run([sys.executable] + args, env=env, capture_output=True, text=True, encoding="utf-8", errors="replace")
            if r.returncode != 0:
                raise RuntimeError(f"{Path(args[0]).name} exited {r.returncode}: {r.stderr[-400:]}")
        if not (al / "alignment.json").exists():
            raise RuntimeError("no alignment.json written")
        print(f"auto-align: side views observed -> {al}", file=sys.stderr)
        return al
    except Exception as e:
        print(f"Warning: auto-align failed, fitting the front photo only ({e})", file=sys.stderr)
        return None


def main() -> int:
    ap = argparse.ArgumentParser(description="Build neutral 3D character from headshot photo(s)")
    ap.add_argument("--front", default="", help="Front portrait image path (.jpg/.png)")
    ap.add_argument("--left", default="", help="Optional left profile photo")
    ap.add_argument("--right", default="", help="Optional right profile photo")
    ap.add_argument("--back", default="", help="Optional photo of the back of the head (hair and nape; the face is not in it)")
    ap.add_argument("--aux-view", action="append", default=[],
                    help="Optional extra photo of the same person from another angle (three-quarter, a second front), "
                         "repeatable: fitted as an extra camera on the shared identity (Stage 2d), gated, else ignored")
    ap.add_argument("--alignment-dir", default="", help="Optional Photo Workspace directory with alignment.json & *_parsing.png")
    ap.add_argument("--gender", default="auto", choices=["auto", "female", "male"])
    ap.add_argument("--landmarks-json", default="", help="Optional JSON overriding 68 2D landmarks")
    ap.add_argument("--eye-render", help="Matching frontal native PhotoMatchFLAME viewport for single-view socket fitting")
    ap.add_argument("--identity-prior", default=os.environ.get("CC_IDENTITY_PRIOR", "auto"),
                    help="Learned identity estimate for the fit: a cc_identity_prior_v1 JSON (FLAME-2020 generic shape "
                         "coefficients), 'auto' (estimate it with MICA, pipeline/identity_prior.py, when its assets "
                         "are installed; the default, CC_IDENTITY_PRIOR) or 'off'. The fit starts at the prior and is "
                         "regularised toward it instead of the mean face (CC_IDENTITY_PRIOR_WEIGHT). A missing, "
                         "failed or invalid prior is recorded and the fit uses the mean face")
    ap.add_argument("--detect-only", action="store_true", help="Fast detection-only pass writing detect_meta.json")
    ap.add_argument("--scan-detail", default="on", choices=["on", "off"],
                    help="on: wrap the scanned base head (assets/third_party/scanstore_female_head) onto the subject and bake its "
                         "skin micro-detail + normal map into the FLAME head (scan_wrap.py + scan_detail_bake.py, ~2 min)")
    ap.add_argument("--ears", default="real", choices=["real", "flame"],
                    help="real: replace FLAME's auricles with real-scan AE-SSM ears (real_ears.py, ~5 min); flame: keep FLAME's")
    ap.add_argument("--out", required=True, help="Output directory")
    args = ap.parse_args()

    al_dir = Path(args.alignment_dir) if args.alignment_dir else None
    front_p = Path(args.front) if args.front else None

    if args.detect_only:
        res = detect_photo_only(front_p, Path(args.out)) if front_p else {"ok": False, "error": "Missing --front"}
        return 0 if res.get("ok") else 1

    around_photos = {s: getattr(args, s) for s in ("left", "right", "back") if getattr(args, s)}
    given = {s: getattr(args, s) for s in ("left", "right") if getattr(args, s)}       # before the photo check
    views_rep, spare = None, []      # spare: side photos that turned out to be three-quarter views
    if VIEW_ROUTING != "off" and front_p is not None:
        views_rep, rej = check_views({"front": front_p, "left": Path(args.left) if args.left else None,
                                      "right": Path(args.right) if args.right else None,
                                      **{f"aux{k + 1}": Path(a) for k, a in enumerate(args.aux_view)}})
        if rej is not None:
            write_rejection(Path(args.out), "character_meta.json", rej, views_rep)
            return 1
        for slot in ("left", "right"):          # a side photo that is not a profile is left out, and reported
            v = views_rep["views"].get(slot)
            if v is not None and not v["route"]["accept"]:
                if IDENTITY_FUSION and v["route"]["code"] == "side_not_profile":
                    spare.append((Path(getattr(args, slot)), v))
                    use_as_extra_view(slot, v, views_rep)
                setattr(args, slot, "")

    # a half-turned photo in a side slot serves as an extra view, not as a side of the head
    around_photos = {s: p for s, p in around_photos.items()
                     if s == "back" or abs(float((((views_rep or {}).get("views") or {}).get(s) or {}).get("yaw_deg", 90.0))) > 50}
    if views_rep is not None:     # extra views that passed the photo check, with their records (observed yaw)
        aux = [(Path(a), views_rep["views"][f"aux{k + 1}"]) for k, a in enumerate(args.aux_view)
               if views_rep["views"].get(f"aux{k + 1}", {}).get("route", {}).get("accept")]
    else:
        aux = [(Path(a), None) for a in args.aux_view]
    aux += spare

    if al_dir is None and front_p is not None and (args.left or args.right):
        al_dir = auto_align(front_p, Path(args.left) if args.left else None, Path(args.right) if args.right else None, Path(args.out))

    prior_p, prior_auto = None, None
    if args.identity_prior == "auto" and front_p is not None:
        prior_p, prior_auto = make_identity_prior(front_p, Path(args.out), prior_photos(args, aux, views_rep))
    elif args.identity_prior not in ("", "off", "auto"):
        prior_p = Path(args.identity_prior)
    # strict mode (research, benchmarks): a build without the identity prior is refused, never silently fitted from
    # the mean face. The default stays the documented fallback: no prior -> fit without it, recorded in the meta.
    prior_required = os.environ.get("CC_IDENTITY_PRIOR_REQUIRED", "0") == "1"
    if prior_required and prior_p is None:
        why = (prior_auto or {}).get("skipped") or f"--identity-prior {args.identity_prior}"
        write_rejection(Path(args.out), "character_meta.json",
                        {"code": "identity_prior_missing", "message": f"identity prior required but not available ({why})"},
                        views_rep or {})
        return 3

    res = fit_photo_3d(
        front_p,
        Path(args.left) if args.left else None,
        Path(args.right) if args.right else None,
        args.gender,
        Path(args.out),
        Path(args.landmarks_json) if args.landmarks_json else None,
        al_dir,
        Path(args.eye_render) if args.eye_render else None,
        prior_p,
        aux,
        around_photos,
    )
    if prior_required and res.get("ok") and not (res.get("identity_prior") or {}).get("used"):
        ip = res.get("identity_prior") or {}
        write_rejection(Path(args.out), "character_meta.json",
                        {"code": "identity_prior_missing",
                         "message": f"identity prior required but not used ({ip.get('fallback', 'unknown reason')})"},
                        views_rep or {})
        return 3
    if (prior_auto is not None or views_rep is not None or given) and res.get("ok"):
        meta_p = Path(args.out) / "character_meta.json"
        meta = json.loads(meta_p.read_text())
        if prior_auto is not None:
            meta.setdefault("identity_prior", {})["auto"] = prior_auto
        if views_rep is not None:
            meta["photo_views"] = views_rep
        if given:
            # the editor's status line and photo.status: which side profiles shaped the head (profile_gate.py)
            import profile_gate as pg
            gate_ = (meta.get("multiview") or {}).get("profile_gate")
            meta["profile_summary"] = pg.summary(meta.get("photo_views"), gate_, list(given))
            meta["profile_status"] = pg.status(meta.get("photo_views"), gate_, list(given),
                                               {s: str(Path(given[s]).resolve()) if s in given else "" for s in ("left", "right")})
        meta_p.write_text(json.dumps(meta, indent=2))
    if res.get("ok") and args.ears == "real":
        attach_real_ears(Path(args.out), front_p)
    if res.get("ok") and args.scan_detail == "on":
        bake_scan_detail(Path(args.out))
    return 0 if res.get("ok") else 1


def use_as_extra_view(slot: str, rec: dict, views_rep: dict) -> None:
    """a three-quarter photo given as a side profile: useless for the profile outline, but the best kind of extra photo
    for the identity (docs/research/high-fidelity-identity-phase12.md), so it joins as an extra view and says so"""
    old = f"{slot}: {rec['route']['message']}"
    msg = (f"The {slot} photo is a {rec['view_class'].replace('_', '-')} view, not a side profile: it is used as an "
           f"extra view of the face, not for the profile outline.")
    rec["route"] = {"accept": False, "code": "side_used_as_extra_view", "message": msg}
    views_rep["rejected"] = [r for r in views_rep.get("rejected", []) if r != old]
    views_rep["warnings"].append(f"{slot}: {msg}")
    print(f"photo view [{slot}]: side_used_as_extra_view", file=sys.stderr)


def prior_photos(args, aux: list, views_rep: dict | None) -> list:
    """the side and extra photos the photo check kept, as [(slot, head yaw in degrees, path)] for the identity prior"""
    out = []
    for slot, nominal in (("left", -90.0), ("right", 90.0)):
        if getattr(args, slot):
            rec = ((views_rep or {}).get("views") or {}).get(slot) or {}
            out.append((slot, float(rec.get("yaw_deg", nominal)), Path(getattr(args, slot))))
    return out + [(f"aux{k + 1}", float((rec or {}).get("yaw_deg", 45.0)), p) for k, (p, rec) in enumerate(aux)]


def make_identity_prior(front: Path, out_dir: Path, extras: list | None = None) -> tuple[Path | None, dict]:
    """--identity-prior auto: MICA on the photos (pipeline/identity_prior.py), memory-capped in its own process
    (~0.9 GB peak). Returns (prior JSON or None, report); never fails the build."""
    import time
    out_dir.mkdir(parents=True, exist_ok=True)
    dst = out_dir / "identity_prior.json"
    t0 = time.time()
    tools = Path(__file__).resolve().parent
    env = dict(os.environ, FB_MEM_MAX=os.environ.get("CC_IDENTITY_PRIOR_MEM", "1000M"))
    rc = subprocess.run([sys.executable, str(tools / "safe_run.py"), sys.executable, str(tools / "identity_prior.py"),
                         str(front), str(dst)] + [str(v) for n, y, p in extras or [] for v in ("--extra", n, f"{y:.2f}", p)],
                        env=env, check=False).returncode
    why = {3: "MICA assets not installed (see assets/external/README.md)", 4: "no face found by the prior's detector",
           75: "not enough free memory", 137: "stopped at its memory cap"}
    rep = {"estimator": "mica", "exit": rc, "time_s": round(time.time() - t0, 2)}
    if rc == 0 and dst.exists():
        fusion = json.loads(dst.read_text()).get("fusion")
        if fusion is not None:
            rep["fusion"] = fusion
            for r in fusion["extras"]:
                if r.get("reason") == "different_person":
                    rep.setdefault("warnings", []).append(
                        f"The {r['name']} photo does not look like the person in the front photo; it was not used for the identity.")
        for w in rep.get("warnings", []):
            print("identity prior:", w, file=sys.stderr)
        return dst, rep
    rep["skipped"] = why.get(rc, f"identity_prior.py exited {rc}")
    print("identity prior (auto):", rep["skipped"], file=sys.stderr)
    return None, rep


def bake_scan_detail(out_dir: Path) -> None:
    """Scan detail into the editable FLAME head: wrap the registered scan base onto this subject, then bake its fine
    colour detail, normal map, roughness and specular into the FLAME head's UVs (FLAME topology kept). Skipped (and
    recorded) when the scan or its FLAME registration is missing; a failure keeps the photo-only skin."""
    import os
    import shutil
    import tempfile
    tools = Path(__file__).resolve().parent
    emb = asset("third_party/scanstore_female_head/flame_embedding.npz")
    meta_p = out_dir / "character_meta.json"
    meta = json.loads(meta_p.read_text())
    if not emb.exists():
        meta["scan_detail"] = {"skipped": "no registered scan base (run scan_wrap.py prepare)"}
        meta_p.write_text(json.dumps(meta, indent=2)); return
    if (meta.get("skin_generated") or {}).get("source", "photo") != "photo":
        # the generated skin (skin_generate.py) already has pores, lines and a normal map per area; the bake added one
        # person's scan wrinkles and misaligned lid / brow lines on top and replaced that normal map: aged, cracked faces
        meta["scan_detail"] = {"skipped": "generated skin has its own detail and normal map (skin_regions.py)"}
        meta_p.write_text(json.dumps(meta, indent=2)); return
    work = Path(tempfile.mkdtemp(prefix="scan_", dir=str(out_dir)))
    # Both steps run memory-capped (pipeline/safe_run.py: a cgroup scope on Linux, a Job Object on Windows): with the
    # editor open, an uncapped wrap / bake pushed an 8 GB machine into swap thrash and froze the desktop. Over the
    # cap only the step dies.
    cap = [sys.executable, str(tools / "safe_run.py")]
    why = {75: "not enough free memory (close other heavy apps)", 137: "stopped at its memory cap"}
    rc = subprocess.run(cap + [sys.executable, str(tools / "scan_wrap.py"), "wrap", str(out_dir), str(work / "wrap")],
                        check=False).returncode
    if rc == 0:
        rc = subprocess.run(cap + [sys.executable, str(tools / "scan_detail_bake.py"), str(out_dir), str(work / "wrap"), str(work / "baked")],
                            check=False).returncode
    ok = rc == 0
    if ok:
        for fn in ("skin.png", "skin_normal.png", "skin_rough.png", "skin_spec.png", "head.mtl", "scan_bake_report.json"):
            os.replace(work / "baked" / fn, out_dir / fn)
        meta = json.loads(meta_p.read_text())
        meta["scan_detail"] = json.loads((out_dir / "scan_bake_report.json").read_text())
    else:
        meta["scan_detail"] = {"error": f"scan wrap / bake failed ({why.get(rc, f'exit {rc}')}); photo-only skin kept"}
    meta_p.write_text(json.dumps(meta, indent=2))
    shutil.rmtree(work, ignore_errors=True)
    print("scan detail:", "ok" if ok else "failed", file=sys.stderr)


def attach_real_ears(out_dir: Path, front_path: Path | None) -> None:
    """Real-scan ears (pipeline/real_ears.py) on the built head, in place. Ear SHAPE: the AE-SSM mean ear by default, or a
    subject fitted by the ear research code (CC_EAR_FIT=<subject id>).
    A failure keeps the FLAME ears and is recorded in character_meta.json."""
    import os
    import tempfile
    fit = os.environ.get("CC_EAR_FIT", "mean")          # "mean" (AE-SSM mean ear) or a subject id fitted by the ear research code
    tmp = Path(tempfile.mkdtemp(prefix="ears_", dir=str(out_dir)))
    rc = subprocess.run([sys.executable, str(Path(__file__).resolve().parent / "real_ears.py"), str(out_dir), str(tmp), "--fit", fit],
                        check=False).returncode
    meta_p = out_dir / "character_meta.json"
    meta = json.loads(meta_p.read_text())
    if rc == 0 and (tmp / "head.obj").exists():
        for fn in ("head.obj", "rig.json", "ears_report.json"):
            os.replace(tmp / fn, out_dir / fn)
        meta["real_ears"] = json.loads((out_dir / "ears_report.json").read_text())
    else:
        meta["real_ears"] = {"error": f"real_ears.py exited {rc}; FLAME ears kept"}
    meta_p.write_text(json.dumps(meta, indent=2))
    import shutil
    shutil.rmtree(tmp, ignore_errors=True)
    print("real ears:", "ok (" + fit + ")" if rc == 0 else "failed", file=sys.stderr)


if __name__ == "__main__":
    raise SystemExit(main())
