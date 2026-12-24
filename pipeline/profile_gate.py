"""Phase 5: acceptance gate for side-profile geometry (Stage 2b profile fit, Stage 2c cranium), from observable data only.

The profile path of photo_to_character.fit_photo_3d can improve the 3D face (the profile shows nose projection, chin and
forehead depth that a front photo cannot) but also damage it. Measured on scan ground truth
(docs/research/profile-gate.md):

- the cranium stage (2c) reshaped the visible forehead to match a silhouette that was not the skull (a life mask's cast
  edge; hair plays that role in photos): every accepted instance on the development subjects was harmful;
- the front-outline stage (2a), switched on by the profile alignment's front parse, was harmful on 12 of 12 profile
  builds (as phase 1 found for front-only builds);
- the profile fit itself (2b) helped on 11 of 12; the exception used a view whose automatic profile points were wrong,
  so no camera could explain it.

Two separate checks, so a decision can be explained:
  observation quality: can a camera explain this profile at all? After the rigid camera fit (identity fixed at the
      front fit), the view's profile residual relative to its own face height must stay below OBS_MAX_RESID;
  candidate quality: did fitting the accepted views give a trustworthy head? Front landmark RMS may not degrade, each
      view's residual must still be explained after the joint fit, and the face may move at most FACE_MAX_DISP_MM;
      the cranium stage may not move FLAME's forehead (visible skin) by more than CRANIUM_MAX_FOREHEAD_MM RMS.
Thresholds were frozen on the development subjects before any held-out evaluation. No ground truth is used."""
from __future__ import annotations

import os

import numpy as np

SCHEMA = "cc_profile_gate_v1"
ENABLED = os.environ.get("CC_PROFILE_GATE", "on").lower() != "off"
# Frozen on the development subjects (scanstore, lps, lincoln_volk, lincoln_mills; 12 builds, p5M measure-only pass):
#   observation resid/face_h: explained views 0.024-0.147, the unexplained mills left view 0.917 / 1.173 -> 0.30
#   (2x the worst explained view); face max displacement 0.78-2.69 mm -> 4 mm sanity bound; front RMS rose 2-6 %;
#   cranium forehead RMS 2.5-9.7 mm, all 6 fits its own gate accepted were harmful, none beneficial -> 1 mm.
OBS_MAX_RESID = float(os.environ.get("CC_PROFILE_OBS_MAX_RESID", "0.30"))       # view residual RMS / face height
FRONT_MAX_RISE = 0.10                                                          # relative + FRONT_MAX_RISE_PX
FRONT_MAX_RISE_PX = 0.5
FACE_MAX_DISP_MM = float(os.environ.get("CC_PROFILE_FACE_MAX_MM", "4.0"))       # max vertex move inside the face mask
CRANIUM_MAX_FOREHEAD_MM = float(os.environ.get("CC_CRANIUM_MAX_FOREHEAD_MM", "1.0"))
# research (phase 6 ablations): keep the front-outline stage in gated profile builds (default: skipped)
OUTLINE_IN_PROFILE = os.environ.get("CC_PROFILE_OUTLINE", "skip").lower() in ("1", "on", "keep")
# research candidate (phase 6): the front outline AFTER the profile fit, camera frozen, regions it cannot observe anchored
OUTLINE_ANCHORED = os.environ.get("CC_PROFILE_OUTLINE", "skip").lower() == "anchored"
OUTLINE_OBS_MAX = float(os.environ.get("CC_OUTLINE_OBS_MAX", "0.10"))      # edge residual RMS / face height before the fit
OUTLINE_ANCHOR_W = float(os.environ.get("CC_OUTLINE_ANCHOR_W", "2.0"))     # per anchored vertex coordinate, px per px
# research (phase 7, docs/research/numerical-reproducibility-phase7.md): taper of the profile-silhouette row window,
# as a fraction of the profile's face height; 0 = the hard window (default)
# research (phase 7): trust-region variable scaling of the profile solves (side cameras, Stage 2b): "1" = scipy's
# default unit scaling (the accepted behaviour), "jac" = scaled by the Jacobian column norms
PROFILE_X_SCALE = "jac" if os.environ.get("CC_PROFILE_X_SCALE", "1").lower() == "jac" else 1.0
SILHOUETTE_TAPER = float(os.environ.get("CC_PROFILE_SILHOUETTE_TAPER", "0"))
# research (phase 8, docs/research/profile-silhouette-phase8.md, profile_silhouette.py): the Stage 2b silhouette
# term. "row" = the accepted legacy term (default); smooth / smooth_anat / normal / normal_anat = the phase-8 reformulations
SILHOUETTE_MODE = os.environ.get("CC_PROFILE_SILHOUETTE", "row").strip().lower() or "row"
if SILHOUETTE_MODE not in ("row", "smooth", "smooth_anat", "normal", "normal_anat"):
    raise ValueError(f"CC_PROFILE_SILHOUETTE={SILHOUETTE_MODE!r}: expected row, smooth, smooth_anat, normal or normal_anat")
OUTLINE_RIDGE = float(os.environ.get("CC_OUTLINE_RIDGE", "2.0"))           # px per unit of beta change


def outline_observation(edge_rms_px: float, face_h_px: float) -> dict:
    """can FLAME's contour explain the parsed face edge at all (before any shape change)? A cast edge, a beard or a
    collar gives an edge no face contour reaches; such an outline is left out like an unexplained profile"""
    if not np.isfinite(edge_rms_px) or not np.isfinite(face_h_px) or face_h_px <= 1.0:
        return {"accept": False, "resid_over_face_h": None, "limit": OUTLINE_OBS_MAX, "reason": "no usable face height"}
    r = float(edge_rms_px / face_h_px)
    ok = r <= OUTLINE_OBS_MAX
    return {"accept": bool(ok), "resid_over_face_h": r, "limit": OUTLINE_OBS_MAX,
            "reason": "" if ok else f"face outline not explained by the head (edge residual {r:.3f} x face height > {OUTLINE_OBS_MAX})"}


def view_observation(rms_px: float, face_h_px: float) -> dict:
    """observation-quality decision for one profile after its rigid camera fit"""
    if not np.isfinite(rms_px) or not np.isfinite(face_h_px) or face_h_px <= 1.0:
        return {"accept": False, "resid_over_face_h": None, "reason": "no usable profile scale (nasion-menton)"}
    r = float(rms_px / face_h_px)
    ok = r <= OBS_MAX_RESID
    return {"accept": bool(ok), "resid_over_face_h": r, "limit": OBS_MAX_RESID,
            "reason": "" if ok else f"profile not explained by any camera (residual {r:.3f} x face height > {OBS_MAX_RESID})"}


def displacement_mm(V_new: np.ndarray, V_old: np.ndarray, ids) -> dict:
    d = np.linalg.norm(np.asarray(V_new, np.float64)[ids] - np.asarray(V_old, np.float64)[ids], axis=1) * 1000.0
    return {"rms_mm": float(np.sqrt(np.mean(d ** 2))) if d.size else 0.0, "max_mm": float(d.max()) if d.size else 0.0}


def profile_candidate(front_rms_before: float, front_rms_after: float, views_after: list[dict], face_disp: dict) -> dict:
    """candidate-quality decision for the Stage 2b result. views_after: [{"name", "rms_px", "face_h_px"}]"""
    reasons = []
    if not (np.isfinite(front_rms_after) and front_rms_after <= (1 + FRONT_MAX_RISE) * front_rms_before + FRONT_MAX_RISE_PX):
        reasons.append(f"front landmark RMS {front_rms_before:.2f} -> {front_rms_after:.2f} px")
    for v in views_after:
        o = view_observation(v["rms_px"], v["face_h_px"])
        if not o["accept"]:
            r = o["resid_over_face_h"]
            reasons.append(f"{v['name']}: residual {'?' if r is None else f'{r:.3f}'} x face height after the fit")
    if not np.isfinite(face_disp.get("max_mm", np.nan)) or face_disp["max_mm"] > FACE_MAX_DISP_MM:
        reasons.append(f"face moved {face_disp.get('max_mm', float('nan')):.2f} mm (> {FACE_MAX_DISP_MM})")
    return {"accept": not reasons, "reasons": reasons}


def cranium_candidate(forehead_disp: dict) -> dict:
    ok = np.isfinite(forehead_disp.get("rms_mm", np.nan)) and forehead_disp["rms_mm"] <= CRANIUM_MAX_FOREHEAD_MM
    return {"accept": bool(ok), "forehead_rms_mm": forehead_disp.get("rms_mm"),
            "reason": "" if ok else f"cranium fit reshapes the visible forehead ({forehead_disp.get('rms_mm', float('nan')):.2f} mm RMS"
                                    f" > {CRANIUM_MAX_FOREHEAD_MM}): the silhouette above the brows is not the skull"}


STATUS_SCHEMA = "cc_profile_status_v1"


def status(photo_views: dict | None, gate: dict | None, sides=("left", "right"), paths: dict | None = None) -> dict:
    """structured per-profile result for the editor (character_meta profile_status, photo.status): for each supplied
    side whether it shaped the head, at which step it was left out, why, and the measured value against its limit;
    plus where the final geometry came from. photo_views: pose routing; gate: multiview.profile_gate."""
    pv = (photo_views or {}).get("views") or {}
    gv = (gate or {}).get("views") or {}
    cand = (gate or {}).get("candidate") or {}
    enabled = bool((gate or {}).get("enabled", True))
    views = []
    for side in sides:
        if side not in pv and side not in gv:
            continue
        route = (pv.get(side) or {}).get("route") or {}
        v = {"side": side, "path": (paths or {}).get(side) or (pv.get(side) or {}).get("source") or "",
             "status": "used", "step": "", "reason": "", "value": None, "limit": None}
        if route.get("code") == "side_used_as_extra_view":
            v.update(status="extra_view", step="pose_check", reason=route.get("message") or "")
        elif route and not route.get("accept", True):
            v.update(status="left_out", step="pose_check", reason=route.get("message") or route.get("code") or "")
        elif side in gv and gv[side].get("points") and not gv[side]["points"].get("accept", True):
            v.update(status="left_out", step="observation_check", reason=gv[side]["points"].get("reason") or "")
        elif side not in gv or "observation" not in gv[side]:
            v.update(status="left_out", step="profile_outline", reason="no profile outline found")
        elif not enabled:
            v.update(status="used", step="gate_off", reason="quality gate off")
        elif not gv[side].get("observation", {}).get("accept", False):
            o = gv[side].get("observation", {})
            v.update(status="left_out", step="camera_check", reason=o.get("reason") or "",
                     value=o.get("resid_over_face_h"), limit=o.get("limit", OBS_MAX_RESID))
        elif cand and not cand.get("accept", True):
            v.update(status="not_used", step="fit_check", reason="; ".join(cand.get("reasons") or ["fit rejected"]))
        views.append(v)
    used = [v["side"] for v in views if v["status"] == "used"]
    return {"schema": STATUS_SCHEMA, "supplied": [v["side"] for v in views], "used": used, "views": views,
            "geometry": "front_and_profiles" if used else "front_only"}


def summary(photo_views: dict | None, gate: dict | None, sides=("left", "right")) -> str:
    """one line for the editor's status and photo.status: which side profiles shaped the head and why any did not.
    photo_views: character_meta photo_views (pose routing); gate: multiview.profile_gate. '' when no profile was given."""
    parts = []
    for v in status(photo_views, gate, sides)["views"]:
        if v["status"] == "used":
            parts.append(f"{v['side']}: used" + (" (quality gate off)" if v["step"] == "gate_off" else ""))
        elif v["status"] == "extra_view":
            parts.append(f"{v['side']}: not a side profile, used as an extra view of the face")
        else:
            word = "left out" if v["status"] == "left_out" else "not used"
            parts.append(f"{v['side']}: {word} ({v['reason']})")
    return ("Side profiles - " + "; ".join(p.replace(".)", ")") for p in parts)) if parts else ""
