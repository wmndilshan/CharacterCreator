#!/usr/bin/env python3
"""What a photo shows, before anything is fitted to it: face count, head pose and view class, as a versioned record
(cc_photo_view_v1), and the routing decision for the slot the photo was given in.

Why: the front fit is a 68-landmark objective. MediaPipe still returns 478 landmarks on many true side profiles (the
far half of the face hallucinated), so a profile passed as --front used to be fitted as if it were a front photo.

Pose sources (docs/research/pose-aware-photo-routing.md has the measurements):
  rigid   the builder's own Stage-1 rigid fit of the mean FLAME landmarks to the MediaPipe 68 points (same f, same
          weights). The identity prior's yaw gain (photo_to_character.prior_yaw_gain) reads this exact quantity.
          Median error 0.6-6.7 deg up to 65 deg of true yaw; it underestimates large yaw (true 90 -> 66-74).
  kps     SCRFD 5-keypoint yaw, atan2(nose - eye midpoint, eye span) in image x: parameter-free, detected on every
          rendered pose to 90 deg and every real profile, sign always right; saturates on real profiles (53-64 deg).
          Used for the facing direction and when MediaPipe finds no face.

Yaw convention (both sources): + = the nose points toward image RIGHT, i.e. the subject turned to its own left and
its RIGHT side is visible. A right profile (yaw ~ +90) belongs in --right, a left profile (yaw ~ -90) in --left
(assets/ui/photo_ref/profile_l = camera on the subject's left, FLAME +x).
"""
from __future__ import annotations

import numpy as np

SCHEMA = "cc_photo_view_v1"
YAW_CONVENTION = ("degrees; + = nose toward image right (subject's right side visible, a right profile at +90); "
                  "rigid = the builder's Stage-1 yaw (character_meta view_weights.yaw_deg)")

# Thresholds, measured on 133 pose renders of 7 ground-truth scans (yaw 0..+-90, pitch +-15) and 20 real profiles
# (bench numbers in the research report). Rigid yaw reads <= 61.5 deg on every render up to 66 deg true and >= 65.8
# on every real profile; the cheek ratio reads <= 0.45 on renders up to 66 deg and >= 0.50 on real profiles.
FRONTAL_MAX_DEG = 20.0          # |rigid yaw| below: frontal (phase-2 fits at 20 deg match the front view)
THREE_QUARTER_MAX_DEG = 45.0    # below: moderate three-quarter; above: high-yaw three-quarter (fit, with a warning)
PROFILE_RIGID_DEG = 63.0        # |rigid yaw| at or above: a profile
PROFILE_CHEEK_RIGID_DEG = 58.0  # ... or at or above this with a collapsed near cheek:
PROFILE_CHEEK_RATIO = 0.48      #     min/max of the nose-tip-to-cheek-contour distances (68 pts 2 and 14)
KPS_PROFILE_DEG = 45.0          # no MediaPipe face, SCRFD |kps yaw| at or above: a profile (every such render >= 73 true)
SECOND_FACE_AREA = 0.5          # second SCRFD face at least this fraction of the largest: whose face is ambiguous
MAX_ROLL_DEG = 45.0             # in-plane rotation above: the image needs turning upright
MIN_IOD_PX = 18.0               # smaller faces cannot carry 68 landmarks

CLASSES = ("frontal", "three_quarter", "high_yaw", "profile_left", "profile_right", "uncertain", "no_face")


def kps_yaw_deg(kps) -> float:
    """SCRFD keypoints [image-left eye, image-right eye, nose, mouth left, mouth right] -> yaw (deg, convention above)"""
    k = np.asarray(kps, np.float64)
    em = (k[0] + k[1]) / 2
    return float(np.degrees(np.arctan2(k[2, 0] - em[0], k[1, 0] - k[0, 0])))


def rigid_pose(obs68: np.ndarray, mean_lmk3d: np.ndarray, W: int, H: int) -> dict:
    """The builder's Stage-1 rigid fit (photo_to_character.fit_photo_3d), on the mean-face landmarks"""
    from scipy.optimize import least_squares
    L = np.asarray(mean_lmk3d, np.float64)
    w = np.ones(68); w[:17] = 0.65; w[27:36] = 1.45; w[36:48] = 1.35; w[48:68] = 1.15
    s0 = np.linalg.norm(obs68[45] - obs68[36]) / max(np.linalg.norm(L[45] - L[36]), 1e-4)
    f0 = 2.5 * float(max(H, W))
    c2, c3 = obs68[27:48].mean(0), L[27:48].mean(0)
    p0 = np.array([np.log(max(s0, 1e-6)), 0, 0, 0, c2[0] - s0 * c3[0], c2[1] + s0 * c3[1]], np.float64)

    def res(p):
        px, _ = project_persp((rodrigues(p[1:4]) @ L.T).T, np.exp(p[0]), f0, p[4], p[5])
        return ((px - obs68) * w[:, None]).ravel()
    sol = least_squares(res, p0, method="lm", max_nfev=80)
    R = rodrigues(sol.x[1:4])
    px, _ = project_persp((R @ L.T).T, np.exp(sol.x[0]), f0, sol.x[4], sol.x[5])
    iod = float(np.linalg.norm(obs68[36:42].mean(0) - obs68[42:48].mean(0)))
    return {"yaw_deg": float(np.degrees(np.arctan2(R[0, 2], R[2, 2]))),
            "pitch_deg": float(np.degrees(np.arcsin(np.clip(-R[1, 2], -1, 1)))),
            "roll_deg": float(np.degrees(np.arctan2(R[1, 0], R[1, 1]))),
            "rms_iod": float(np.sqrt(np.mean(np.sum((px - obs68) ** 2, 1))) / max(iod, 1e-6)), "iod_px": iod}


def rodrigues(rv) -> np.ndarray:
    """= photo_to_character.rodrigues (tests/test_photo_view.py checks they agree)"""
    import cv2
    R, _ = cv2.Rodrigues(np.asarray(rv, np.float64))
    return R


def project_persp(V_rot: np.ndarray, sc: float, f_px: float, tx: float, ty: float):
    """= photo_to_character.project_persp"""
    d_cam = max(0.05, f_px / max(sc, 1e-3))
    denom = np.maximum(0.25 * d_cam, d_cam - V_rot[:, 2])
    ps = f_px / denom
    return np.stack([ps * V_rot[:, 0] + tx, -ps * V_rot[:, 1] + ty], axis=1), ps


def image_roll_deg(obs68: np.ndarray) -> float:
    """in-plane rotation from the eye-midpoint -> mouth-midpoint direction (0 = upright, +-180 = upside down); unlike
    the rigid fit (which starts upright) it has no local minima, and it is unaffected by yaw"""
    em, mm = obs68[36:48].mean(0), obs68[48:68].mean(0)
    d = mm - em
    return float(np.degrees(np.arctan2(-d[0], d[1])))


def cheek_ratio(obs68: np.ndarray) -> float:
    cl, cr = abs(obs68[30, 0] - obs68[2, 0]), abs(obs68[14, 0] - obs68[30, 0])
    return float(min(cl, cr) / max(cl, cr, 1e-6))


def _box_iou(a, b) -> float:
    ix = max(0.0, min(a[2], b[2]) - max(a[0], b[0])); iy = max(0.0, min(a[3], b[3]) - max(a[1], b[1]))
    inter = ix * iy
    return inter / max((a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter, 1e-9)


def observe(bgr, obs68=None, mean_lmk3d=None, scrfd="auto") -> dict:
    """bgr: the image; obs68: the builder's 68 MediaPipe landmarks (px) or None when MediaPipe found no face;
    mean_lmk3d: the mean FLAME landmarks (68x3) for the rigid pose; scrfd: 'auto' (run SCRFD when its weights are
    installed), a precomputed identity_prior.scrfd_faces list, or None (skip). Never raises on detector problems."""
    import time
    rec = {"schema": SCHEMA, "yaw_convention": YAW_CONVENTION, "warnings": [], "reasons": [], "timing_s": {}}
    if bgr is None:
        rec.update(view_class="no_face", confidence="high", detectors={}, reasons=["image unreadable"])
        return rec
    H, W = bgr.shape[:2]
    rec["image_size"] = [int(W), int(H)]
    det = {"mediapipe": {"detected": obs68 is not None}}
    faces = None
    if isinstance(scrfd, list):
        faces = scrfd
    elif scrfd == "auto":
        try:
            import identity_prior as ip
            if ip.MICA_SCRFD.is_file():
                t0 = time.perf_counter()
                faces = ip.scrfd_faces(bgr)
                rec["timing_s"]["scrfd"] = round(time.perf_counter() - t0, 3)
            else:
                det["scrfd"] = {"available": False, "reason": "SCRFD weights not installed (CC_MICA_SCRFD)"}
        except Exception as e:                                    # noqa: BLE001 - a missing optional detector
            det["scrfd"] = {"available": False, "reason": f"{type(e).__name__}: {e}"}
    if faces is not None:
        det["scrfd"] = {"available": True, "faces": len(faces),
                        "scores": [round(float(s), 3) for _, s, _ in faces],
                        "boxes": [[round(float(v), 1) for v in b] for b, _, _ in faces]}
        if faces:
            det["scrfd"]["kps"] = np.asarray(faces[0][2]).round(1).tolist()
    rec["detectors"] = det
    pose = {}
    if faces:
        k = np.asarray(faces[0][2], np.float64)
        pose["kps_yaw_deg"] = kps_yaw_deg(k)
        d = (k[3] + k[4]) / 2 - (k[0] + k[1]) / 2             # eye midpoint -> mouth midpoint
        pose["kps_roll_deg"] = float(np.degrees(np.arctan2(-d[0], d[1])))
    if obs68 is not None:
        o = np.asarray(obs68, np.float64)[:, :2]
        x0, y0 = o.min(0); x1, y1 = o.max(0)
        det["mediapipe"]["box"] = [round(float(v), 1) for v in (x0, y0, x1, y1)]
        pose["cheek_ratio"] = cheek_ratio(o)
        pose["image_roll_deg"] = image_roll_deg(o)
        if mean_lmk3d is not None:
            t0 = time.perf_counter()
            rp = rigid_pose(o, mean_lmk3d, W, H)
            rec["timing_s"]["rigid_pose"] = round(time.perf_counter() - t0, 3)
            pose.update({f"rigid_{k}": v for k, v in rp.items()})
    rec["pose"] = pose

    # --- multiple faces: whose face is it? (SCRFD only: MediaPipe reports spurious second faces at high yaw)
    if faces and len(faces) > 1:
        area = [(b[2] - b[0]) * (b[3] - b[1]) for b, _, _ in faces]
        frac = float(area[1] / max(area[0], 1e-9))
        det["scrfd"]["second_face_area_frac"] = round(frac, 3)
        if frac >= SECOND_FACE_AREA:
            rec.update(view_class="uncertain", confidence="low", status="multiple_faces")
            rec["reasons"].append(f"{len(faces)} faces of similar size ({frac:.2f} area ratio): the subject is ambiguous")
            return rec
        rec["warnings"].append(f"{len(faces)} faces: the largest is the subject")
        if obs68 is not None and _box_iou(det["mediapipe"]["box"], faces[0][0]) < 0.2:
            rec.update(view_class="uncertain", confidence="low", status="subject_mismatch")
            rec["reasons"].append("MediaPipe's landmarks are on a different face than the largest detected face")
            return rec

    if obs68 is None:
        if not faces:
            rec.update(view_class="no_face", confidence="high" if faces is not None else "medium", status="no_face")
            rec["reasons"].append("no face found" + ("" if faces is not None else " (MediaPipe; SCRFD unavailable)"))
            return rec
        ky = pose["kps_yaw_deg"]
        if abs(ky) >= KPS_PROFILE_DEG:
            rec.update(view_class="profile_right" if ky > 0 else "profile_left", confidence="medium", status="ok",
                       yaw_deg=ky, yaw_source="kps")
            rec["reasons"].append(f"face found by SCRFD only, keypoint yaw {ky:+.0f} deg: a side profile "
                                  "(MediaPipe finds no face on any rendered pose beyond ~73 deg)")
        else:
            rec.update(view_class="uncertain", confidence="low", status="landmarks_unavailable", yaw_deg=ky, yaw_source="kps")
            rec["reasons"].append(f"a face is present (SCRFD, keypoint yaw {ky:+.0f} deg) but MediaPipe cannot place "
                                  "landmarks on it (occlusion, blur, extreme lighting or size)")
        return rec

    if "rigid_yaw_deg" not in pose:              # no FLAME landmarks: classify from SCRFD alone, coarsely
        if "kps_yaw_deg" not in pose:
            rec.update(view_class="uncertain", confidence="low", status="pose_unavailable")
            rec["reasons"].append("no pose estimate (FLAME landmarks and SCRFD unavailable)")
            return rec
        yaw, src = pose["kps_yaw_deg"], "kps"
    else:
        yaw, src = pose["rigid_yaw_deg"], "rigid"
    rec.update(yaw_deg=yaw, yaw_source=src, status="ok")
    # in-plane rotation: MediaPipe can lay an upright face over an upside-down one (eyes on the eyes, mouth on the
    # hair), so SCRFD's keypoints, which follow the rotation, are checked too (upright renders and photos: <= 28 deg)
    roll = max((pose.get(k, 0.0) for k in ("image_roll_deg", "kps_roll_deg")), key=abs)
    if abs(roll) > MAX_ROLL_DEG:
        rec.update(view_class="uncertain", confidence="low", status="rotated")
        rec["reasons"].append(f"the face is rotated {roll:+.0f} deg in the image plane: turn the photo upright")
        return rec
    if pose.get("rigid_iod_px", MIN_IOD_PX) < MIN_IOD_PX:
        rec.update(view_class="uncertain", confidence="low", status="face_too_small")
        rec["reasons"].append(f"the face is too small ({pose['rigid_iod_px']:.0f} px between the eyes)")
        return rec
    ay, ck = abs(yaw), pose.get("cheek_ratio", 0.0)
    ky = pose.get("kps_yaw_deg")
    if ky is not None and abs(ky) > 15 and ay > 15 and np.sign(ky) != np.sign(yaw):
        rec.update(view_class="uncertain", confidence="low", status="pose_conflict")
        rec["reasons"].append(f"the detectors disagree on the facing direction (rigid {yaw:+.0f}, keypoints {ky:+.0f} deg)")
        return rec
    if src == "rigid" and (ay >= PROFILE_RIGID_DEG or (ay >= PROFILE_CHEEK_RIGID_DEG and ck >= PROFILE_CHEEK_RATIO)):
        rec.update(view_class="profile_right" if yaw > 0 else "profile_left", confidence="medium")
        rec["reasons"].append(f"rigid yaw {yaw:+.0f} deg (cheek ratio {ck:.2f}): a side profile; MediaPipe's landmarks "
                              "on the far half of the face are hallucinated")
    elif src == "kps" and ay >= KPS_PROFILE_DEG:
        rec.update(view_class="profile_right" if yaw > 0 else "profile_left", confidence="low")
        rec["reasons"].append(f"keypoint yaw {yaw:+.0f} deg: a side profile")
    elif ay >= THREE_QUARTER_MAX_DEG:
        rec.update(view_class="high_yaw", confidence="medium")
        rec["warnings"].append(f"high-yaw three-quarter ({yaw:+.0f} deg): the far face contour is guessed; the identity "
                               "prior carries more weight")
    elif ay >= FRONTAL_MAX_DEG:
        rec.update(view_class="three_quarter", confidence="high")
    else:
        rec.update(view_class="frontal", confidence="high")
    return rec


def route(rec: dict, slot: str) -> dict:
    """Decision for a photo given in `slot` ('front', 'left', 'right' or 'aux'): {'accept': bool, 'code', 'message'}.
    A rejected front photo stops the build; a rejected side photo is left out of the fit, and both are reported."""
    vc, status = rec.get("view_class"), rec.get("status", "")
    yaw = rec.get("yaw_deg")
    ystr = f" (estimated yaw {yaw:+.0f} deg)" if yaw is not None else ""
    if slot == "front":
        if vc in ("frontal", "three_quarter", "high_yaw"):
            return {"accept": True, "code": "ok" if vc != "high_yaw" else "ok_high_yaw", "message": ""}
        if vc in ("profile_left", "profile_right"):
            side = "right" if vc == "profile_right" else "left"
            return {"accept": False, "code": "front_is_profile",
                    "message": f"The front photo is a {side} side profile{ystr}. A profile cannot be fitted as a front "
                               f"photo: give a frontal or three-quarter photo as the front photo, and this one as the "
                               f"{side} profile (--{side})."}
        if vc == "no_face":
            return {"accept": False, "code": "no_face",
                    "message": "No human face was found in the front photo (" + "; ".join(rec.get("reasons", [])) + ")."}
        return {"accept": False, "code": status or "uncertain",
                "message": "The front photo cannot be used: " + "; ".join(rec.get("reasons", [])) + "."}
    if slot == "aux":       # an extra camera view of the same person (Stage 2d): any non-profile face view
        if vc in ("frontal", "three_quarter", "high_yaw"):
            return {"accept": True, "code": "ok", "message": ""}
        if vc in ("profile_left", "profile_right"):
            side = "right" if vc == "profile_right" else "left"
            return {"accept": False, "code": "aux_is_profile",
                    "message": f"The extra photo is a {side} side profile{ystr}: give it as the {side} profile (--{side})."}
        return {"accept": False, "code": status or vc or "uncertain",
                "message": "The extra photo cannot be used: " + "; ".join(rec.get("reasons", [])) + "."}
    want = "profile_left" if slot == "left" else "profile_right"
    other = "right" if slot == "left" else "left"
    if vc == want:
        return {"accept": True, "code": "ok", "message": ""}
    if vc in ("profile_left", "profile_right"):
        return {"accept": True, "code": "slot_mismatch",
                "message": f"The {slot} profile photo shows the subject's {other} side{ystr}; it is fitted as a {other} "
                           f"profile (the side fit reads the facing from the image)."}
    if vc == "no_face" and not rec.get("detectors", {}).get("scrfd", {}).get("available", False):
        # MediaPipe misses most true profiles; without SCRFD nothing can be checked: the side fit runs as before
        return {"accept": True, "code": "unverified",
                "message": f"The {slot} profile photo could not be checked (no face detector for profiles installed)."}
    if vc in ("frontal", "three_quarter", "high_yaw"):
        return {"accept": False, "code": "side_not_profile",
                "message": f"The {slot} profile photo is not a side profile but a {vc.replace('_', '-')} view{ystr}; the side "
                           f"fit assumes a ~90 deg view, so it is left out."}
    return {"accept": False, "code": status or vc or "uncertain",
            "message": f"The {slot} profile photo cannot be used: " + "; ".join(rec.get("reasons", [])) + "."}
