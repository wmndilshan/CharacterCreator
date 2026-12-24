"""Side-profile observation validator (phase 9, research, opt-in: CC_PROFILE_OBSERVATION_GATE=on).

The side-view anatomical points of alignment.json (photo_points.profile_points) are geometric heuristics on the
BiSeNet face parse: the most forward / backward pixel of the face labels inside label-derived row spans. They have no
neural keypoint and no confidence. When the parse is wrong they fail silently:
- no NOSE label (a statue, a beard): the nose span falls back to the whole face, so the "pronasale" lands on the brow
  and the "nasion" in the hair above the crop;
- skin labelled hat / hair (a beard, a cheek in shadow): the face-label contour gets deep notches, and the argmin
  searches put the nasion / stomion behind the real outline;
- the neck labelled as face: the "menton" (lowest face pixel) drops into the neck;
- a few ear pixels on the chin: the ear points land on the chin.

This module checks each point against evidence that does not come from the point itself: the label it needs, the
foreground outline (any non-background label, so mislabelled skin still counts), the vertical order and population
proportions of the profile, the nose's protrusion and the facing direction. It cannot certify a point (the checks are
necessary, not sufficient); it rejects points it can show to be inconsistent. The thresholds are population bands and
geometric tolerances frozen before scoring (docs/research/profile-observation-phase9.md); none is calibrated as a
probability, so the record says so instead of inventing a confidence.

A rejected point gets no residual term. A failure of the required nasion, pronasale or menton, of the scale, facing,
protrusion or pronasale-proportion checks rejects the whole profile: the view then takes no part in the fit, and the
profile status reports it as left out at the observation step. Nothing here reads a camera or scan ground truth.
"""
from __future__ import annotations

import os

import numpy as np

SCHEMA = "cc_profile_observations_v1"
# off (default): points used as found; reject: drop / reject invalid points; correct: first re-derive the menton from
# the head outline (rederive_menton), then validate as in reject
MODE = {"1": "reject", "on": "reject", "true": "reject", "yes": "reject"}.get(
    os.environ.get("CC_PROFILE_OBSERVATION_GATE", "off").strip().lower(),
    os.environ.get("CC_PROFILE_OBSERVATION_GATE", "off").strip().lower())
if MODE not in ("off", "reject", "correct"):
    raise ValueError(f"CC_PROFILE_OBSERVATION_GATE={MODE!r}: use off, reject or correct")
ENABLED = MODE != "off"

SKIN, LBROW, RBROW, LEYE, REYE, GLASS, LEAR, REAR, EARRING, NOSE, MOUTH, ULIP, LLIP, NECK, NECKL, CLOTH, HAIR, HAT = range(1, 19)
FACE = [SKIN, LBROW, RBROW, LEYE, REYE, NOSE, MOUTH, ULIP, LLIP]
HEAD = FACE + [LEAR, REAR, EARRING, HAIR, HAT]
FEATURES = [LBROW, RBROW, LEYE, REYE, NOSE, MOUTH, ULIP, LLIP]    # labels that only exist on the face side

# frozen thresholds (protocol bench/p9/protocol.md; h = nasion -> menton height in the image)
NOSE_MIN_AREA = 0.005       # NOSE-label area / FACE-label area (the face labels often cover a bald cranium and
LIP_MIN_AREA = 0.002        # the neck, so these only ask for a label that is present and more than a speck)
PRON_NOSE_DIST = 0.06       # pronasale to the nearest NOSE pixel, x h
SIL_BEHIND = 0.06           # a midline point may sit at most this far (x h) behind the foreground front of its row
PRON_LOCAL_MAX = 0.03       # pronasale within this (x h) of the most forward outline in +-PRON_WIN rows
PRON_WIN = 0.10
PROTRUDE_NASION = 0.05      # pronasale ahead of the nasion, x h
PROTRUDE_SUBN = 0.04        # pronasale ahead of the subnasale, x h
SCALE_BAND = (0.35, 0.95)   # (lip-label centre - eye/brow-label centre) height / (menton - nasion)
EAR_MIN_AREA = 0.01         # ear component area / FACE-label area
EAR_BEHIND = 0.25           # ear point behind the outline front of its row, x h
TRAGUS_BAND = (0.0, 0.65)   # tragus below the nasion, fraction of h
# heights below the detector's nasion (the deepest point of the outline, about 0.1 h below the bridge-top landmark)
BANDS = {"pronasale": (0.15, 0.55), "subnasale": (0.25, 0.62), "upper_lip": (0.40, 0.75),
         "stomion": (0.45, 0.80), "lower_lip": (0.50, 0.88)}
CHIN_SEARCH = 0.35          # pogonion search: this far (x h_est) below the lower lip / stomion
CHIN_RETREAT = 0.10         # menton: first outline row below the pogonion that has retreated this far (x h_est)
LIP_FRAC = 0.68             # h_est = (lip row - nasion row) / LIP_FRAC (typical lower-lip height on nasion-menton)
ORDER = ("nasion", "pronasale", "subnasale", "upper_lip", "stomion", "lower_lip", "menton")
REQUIRED = ("nasion", "pronasale", "menton")
NOSE_POINTS = ("nasion", "pronasale", "subnasale")
LIP_POINTS = ("upper_lip", "stomion", "lower_lip")
OUTLINE_ONLY = ("glabella", "mentolabial", "pogonion")
EAR_POINTS = ("ear_top", "ear_bottom", "tragus")


def _rows_front(mask: np.ndarray, dirn: int) -> np.ndarray:
    """per row: most forward x of the mask in the facing direction (NaN for an empty row)"""
    H, W = mask.shape
    f = np.full(H, np.nan)
    any_ = mask.any(1)
    if dirn > 0:
        f[any_] = W - 1 - np.argmax(mask[any_, ::-1], axis=1)
    else:
        f[any_] = np.argmax(mask[any_], axis=1)
    return f


def facing_from_labels(lab: np.ndarray) -> int:
    """+1 when the face looks toward +x: the facial-feature labels (brows, eyes, nose, lips) sit forward of the whole
    head's label mass. 0 when unknown (no feature labels: the skin label alone covers cranium and neck too)."""
    feat = np.isin(lab, FEATURES)
    head = np.isin(lab, HEAD)
    if feat.sum() < 50 or head.sum() < 50:
        return 0
    d = np.nonzero(feat)[1].mean() - np.nonzero(head)[1].mean()
    return int(np.sign(d)) if abs(d) > 0.5 else 0


def _component_area(mask: np.ndarray, x: float, y: float) -> int:
    """area of the 8-connected component of mask holding pixel (x, y), 0 when the pixel is not in the mask"""
    H, W = mask.shape
    xi, yi = int(round(x)), int(round(y))
    if not (0 <= xi < W and 0 <= yi < H) or not mask[yi, xi]:
        return 0
    import cv2
    n, cc = cv2.connectedComponents(mask.astype(np.uint8), connectivity=8)
    return int((cc == cc[yi, xi]).sum())


def validate(lab: np.ndarray | None, pts: dict) -> dict:
    """check the side-view points pts {name: (x, y)} against the parse lab (H x W labels).
    Returns {"schema", "accept" (profile usable), "reason", "facing", "h_px", "points": {name: {status, source,
    confidence, checks, reason}}, "kept": [names]}; status is accepted / rejected / unvalidated."""
    rec = {"schema": SCHEMA, "accept": False, "reason": "", "facing": "", "h_px": None, "points": {}, "kept": []}
    P = {k: np.asarray(v, dtype=np.float64) for k, v in pts.items()}
    for k in P:
        rec["points"][k] = {"status": "unvalidated", "source": "parse_heuristic (photo_points.profile_points)",
                            "confidence": "unavailable (uncalibrated)", "checks": {}, "reason": ""}

    def fail(name, check, why):
        r = rec["points"][name]
        r["checks"][check] = False
        if r["status"] != "rejected":
            r["status"], r["reason"] = "rejected", why

    def ok(name, check):
        rec["points"][name]["checks"].setdefault(check, True)

    def finish(profile_reason=""):
        if profile_reason:
            rec["accept"], rec["reason"] = False, profile_reason
            for r in rec["points"].values():
                if r["status"] != "rejected":
                    r["status"], r["reason"] = "rejected", "profile rejected: " + profile_reason
        else:
            rec["accept"] = True
        rec["kept"] = [k for k, r in rec["points"].items() if r["status"] != "rejected"] if rec["accept"] else []
        return rec

    if lab is None:
        return finish("no face parse for this view")
    missing = [n for n in REQUIRED if n not in P]
    if missing:
        return finish("required profile point(s) not found: " + ", ".join(missing))
    face = np.isin(lab, FACE)
    a_face = float(face.sum())
    if a_face < 500:
        return finish("too little face in the parse")
    fg = (lab != 0) & (lab != CLOTH) & (lab != NECKL)

    # facing: from the labels, and from the pronasale against the head's label mass; they must agree
    d_lab = facing_from_labels(lab)
    head_x = float(np.nonzero(np.isin(lab, HEAD))[1].mean())
    d_pts = int(np.sign(P["pronasale"][0] - head_x)) or 0
    rec["facing"] = "right" if d_lab > 0 else "left" if d_lab < 0 else ""
    for n in REQUIRED:
        ok(n, "present")
    if d_lab == 0:
        return finish("no facial-feature labels (brows, eyes, nose, lips): facing direction unknown")
    if d_pts != d_lab:
        fail("pronasale", "facing", "pronasale not on the face side of the head")
        return finish("facing direction of the labels and the pronasale disagree")
    dirn = d_lab

    h = float(P["menton"][1] - P["nasion"][1])
    rec["h_px"] = h
    if h <= 0:
        fail("menton", "order", "menton not below the nasion")
        return finish("menton not below the nasion")
    # scale: the eye/brow-to-lip label height against nasion -> menton (unavailable without both label groups)
    eyes = np.isin(lab, [LBROW, RBROW, LEYE, REYE])
    lips = np.isin(lab, [MOUTH, ULIP, LLIP])
    if eyes.sum() >= 20 and lips.sum() >= 20:
        sc = (np.nonzero(lips)[0].mean() - np.nonzero(eyes)[0].mean()) / h
        rec["scale_check"] = round(float(sc), 4)
        if not (SCALE_BAND[0] <= sc <= SCALE_BAND[1]):
            return finish(f"eye-to-lip label height is {sc:.2f} of nasion-menton (band {SCALE_BAND[0]}-{SCALE_BAND[1]})")
    else:
        rec["scale_check"] = "unavailable (no eye/brow or lip labels)"

    front = _rows_front(fg, dirn)

    def sil_check(n):
        x, y = P[n]
        yi = int(round(np.clip(y, 0, lab.shape[0] - 1)))
        if not np.isfinite(front[yi]):
            fail(n, "outline", "no foreground in the point's row")
            return
        behind = dirn * (front[yi] - x) / h
        rec["points"][n]["checks"]["behind_outline_h"] = round(float(behind), 4)
        if behind > SIL_BEHIND:
            fail(n, "outline", f"{behind:.2f} h behind the head outline (limit {SIL_BEHIND})")
        else:
            ok(n, "outline")

    # label evidence
    a_nose = float((lab == NOSE).sum())
    a_lip = float(np.isin(lab, [ULIP, LLIP, MOUTH]).sum())
    for n in NOSE_POINTS:
        if n in P:
            if a_nose < NOSE_MIN_AREA * a_face:
                fail(n, "nose_label", f"nose label {a_nose / a_face:.3f} of the face (needs {NOSE_MIN_AREA})")
            else:
                ok(n, "nose_label")
    if a_nose >= NOSE_MIN_AREA * a_face:
        ny, nx = np.nonzero(lab == NOSE)
        dmin = float(np.sqrt(np.min((nx - P["pronasale"][0]) ** 2 + (ny - P["pronasale"][1]) ** 2))) / h
        if dmin > PRON_NOSE_DIST:
            fail("pronasale", "near_nose_label", f"{dmin:.2f} h from the nose label")
        else:
            ok("pronasale", "near_nose_label")
    for n in LIP_POINTS:
        if n in P:
            if a_lip < LIP_MIN_AREA * a_face:
                fail(n, "lip_label", f"lip labels {a_lip / a_face:.4f} of the face (needs {LIP_MIN_AREA})")
            else:
                ok(n, "lip_label")

    # outline agreement (foreground, so mislabelled skin still counts as the head)
    for n in ORDER + OUTLINE_ONLY:
        if n in P:
            sil_check(n)

    # vertical order and population proportions
    for n, (lo, hi) in BANDS.items():
        if n in P:
            t = (P[n][1] - P["nasion"][1]) / h
            rec["points"][n]["checks"]["height_frac"] = round(float(t), 4)
            if not (lo <= t <= hi):
                fail(n, "proportion", f"at {t:.2f} of nasion-menton (band {lo}-{hi})")
            else:
                ok(n, "proportion")
    seq = [n for n in ORDER if n in P and rec["points"][n]["status"] != "rejected"]
    for a, b in zip(seq, seq[1:]):
        strict = (a, b) in (("nasion", "pronasale"), ("pronasale", "subnasale"))
        if P[b][1] < P[a][1] or (strict and P[b][1] == P[a][1]):
            fail(b if b not in REQUIRED else a, "order", f"{b} above {a}")

    # nose protrusion: the pronasale is ahead of the nasion and the subnasale, and is the outline's local front
    fwd = lambda n: dirn * P[n][0]
    if fwd("pronasale") - fwd("nasion") < PROTRUDE_NASION * h:
        fail("pronasale", "protrusion", f"only {(fwd('pronasale') - fwd('nasion')) / h:.2f} h ahead of the nasion")
    else:
        ok("pronasale", "protrusion")
    if "subnasale" in P and fwd("pronasale") - fwd("subnasale") < PROTRUDE_SUBN * h:
        fail("subnasale", "protrusion", f"pronasale only {(fwd('pronasale') - fwd('subnasale')) / h:.2f} h ahead")
    y0 = int(max(0, P["pronasale"][1] - PRON_WIN * h))
    y1 = int(min(lab.shape[0] - 1, P["pronasale"][1] + PRON_WIN * h))
    seg = front[y0:y1 + 1]
    if np.isfinite(seg).any():
        lead = (np.nanmax(dirn * seg) - fwd("pronasale")) / h
        rec["points"]["pronasale"]["checks"]["outline_lead_h"] = round(float(lead), 4)
        if lead > PRON_LOCAL_MAX:
            fail("pronasale", "local_front", f"outline {lead:.2f} h ahead within +-{PRON_WIN} h")
        else:
            ok("pronasale", "local_front")

    # ears: a real auricle component, behind the face, at a plausible height
    ear = np.isin(lab, [LEAR, REAR])
    for n in EAR_POINTS:
        if n not in P:
            continue
        x, y = P[n]
        if _component_area(ear, x, y) < EAR_MIN_AREA * a_face:
            # the extreme points sit on the component's border: test the 3x3 neighbourhood
            best = max(_component_area(ear, x + dx, y + dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1))
            if best < EAR_MIN_AREA * a_face:
                fail(n, "ear_label", "not on an ear-sized ear-label component")
                continue
        ok(n, "ear_label")
        yi = int(round(np.clip(y, 0, lab.shape[0] - 1)))
        if np.isfinite(front[yi]):
            behind = dirn * (front[yi] - x) / h
            if behind < EAR_BEHIND:
                fail(n, "behind_face", f"only {behind:.2f} h behind the outline front")
            else:
                ok(n, "behind_face")
    if "tragus" in P and rec["points"]["tragus"]["status"] != "rejected":
        t = (P["tragus"][1] - P["nasion"][1]) / h
        if not (TRAGUS_BAND[0] <= t <= TRAGUS_BAND[1]):
            fail("tragus", "height", f"at {t:.2f} of nasion-menton (band {TRAGUS_BAND})")
    for n in EAR_POINTS:      # an ear point fails with its ear
        if n in P and rec["points"][n]["status"] == "rejected":
            for m in EAR_POINTS:
                if m in P and rec["points"][m]["status"] != "rejected":
                    fail(m, "ear_consistency", f"{n} rejected")

    # every checked point that failed nothing is accepted
    for r in rec["points"].values():
        if r["status"] == "unvalidated" and r["checks"]:
            r["status"] = "accepted"
    bad_req = [n for n in REQUIRED if rec["points"][n]["status"] == "rejected"]
    if bad_req:
        why = "; ".join(f"{n}: {rec['points'][n]['reason']}" for n in bad_req)
        return finish("required point rejected - " + why)
    return finish()


def rederive_menton(lab: np.ndarray | None, pts: dict) -> tuple[dict, dict]:
    """correction path: the parser's menton is the lowest face-label pixel of the front third, which lands under the
    jaw or in the neck whenever the jaw / neck carry the skin label. Re-derive it from the head outline (any
    non-background label): the pogonion is the most forward outline point within CHIN_SEARCH h_est below the lower lip
    (else the stomion), the menton the first outline point below it that has retreated CHIN_RETREAT h_est (where the
    chin turns into its underside). h_est comes from the nasion-to-lip height, not from the menton itself.
    Returns (points, record); points unchanged when the outline gives no chin (record says why)."""
    rec = {"rule": "outline_chin_v1", "applied": False, "reason": ""}
    if lab is None or "nasion" not in pts or "menton" not in pts:
        rec["reason"] = "no parse or no nasion / menton"
        return dict(pts), rec
    ref = next((n for n in ("lower_lip", "stomion") if n in pts), None)
    dirn = facing_from_labels(lab)
    if ref is None or dirn == 0:
        rec["reason"] = "no lip point" if ref is None else "facing unknown"
        return dict(pts), rec
    y0 = int(round(pts[ref][1]))
    h_est = (y0 - float(pts["nasion"][1])) / LIP_FRAC
    if h_est <= 0:
        rec["reason"] = "lip above the nasion"
        return dict(pts), rec
    fg = (lab != 0) & (lab != CLOTH) & (lab != NECKL)
    S = _rows_front(fg, dirn)
    rows = np.arange(max(y0, 0), lab.shape[0])
    f = dirn * S[rows]
    keep = np.isfinite(f)
    rows, f = rows[keep], f[keep]
    win = rows <= y0 + CHIN_SEARCH * h_est
    if not win.any():
        rec["reason"] = "no outline below the lip"
        return dict(pts), rec
    ip = int(np.argmax(f[win]))
    yp, fp = rows[win][ip], f[win][ip]
    below = (rows > yp) & (f < fp - CHIN_RETREAT * h_est)
    if not below.any():
        rec["reason"] = "the outline below the chin never retreats (neck / cloth hidden or cropped)"
        return dict(pts), rec
    ym = int(rows[below][0])
    out = dict(pts)
    out["menton"] = (float(S[ym]), float(ym))
    rec.update(applied=True, original=[float(v) for v in pts["menton"]], corrected=list(out["menton"]),
               pogonion_row=int(yp), h_est_px=round(float(h_est), 2))
    return out, rec


def observe(lab: np.ndarray | None, pts: dict, mode: str | None = None) -> tuple[dict, dict]:
    """the pipeline entry: (points the fit may use, record). mode off -> points unchanged and an 'off' record."""
    mode = MODE if mode is None else mode
    if mode == "off":
        return dict(pts), {"schema": SCHEMA, "mode": "off", "accept": True}
    corr = None
    if mode == "correct":
        pts, corr = rederive_menton(lab, pts)
    rec = validate(lab, pts)
    rec["mode"] = mode
    if corr is not None:
        rec["correction"] = corr
        if corr["applied"] and "menton" in rec["points"]:
            rec["points"]["menton"]["source"] = "head outline (profile_observations.rederive_menton, outline_chin_v1)"
    return filter_points(pts, rec), rec


def filter_points(pts: dict, rec: dict) -> dict:
    """the points the fit may use: none when the profile is rejected, else every point not rejected"""
    if not rec.get("accept"):
        return {}
    return {k: v for k, v in pts.items() if rec["points"].get(k, {}).get("status") != "rejected"}


def summary(rec: dict) -> dict:
    """compact record for reports: accept, reason, and the rejected points with their reasons"""
    rej = {k: r["reason"] for k, r in rec.get("points", {}).items() if r["status"] == "rejected"}
    return {"schema": rec.get("schema", SCHEMA), "mode": rec.get("mode", ""), "accept": bool(rec.get("accept")),
            "reason": rec.get("reason", ""), "menton_corrected": bool((rec.get("correction") or {}).get("applied")),
            "facing": rec.get("facing", ""), "rejected": rej,
            "accepted": [k for k, r in rec.get("points", {}).items() if r["status"] == "accepted"],
            "unvalidated": [k for k, r in rec.get("points", {}).items() if r["status"] == "unvalidated"],
            "confidence": "unavailable (uncalibrated)"}
