"""Take corrections (take.json "edits"): reversible, per time range, applied when the take is solved again.

Each edit is {"type": ..., "start": s, "end": s, ...} in seconds of the take:
  ignore  region = head | left_arm | right_arm | arms | left_leg | right_leg | legs | body: the video's evidence for
          those landmarks is dropped in the range (occluded or mistracked); the solver fills them from smoothness,
          posture and the frames around
  plant   side = left | right: that foot is on the ground in the range
  free    side = left | right: that foot is off the ground in the range
  hold    the body stays where it is (no travel) in the range; the path after it follows on
  upright the performer stands straight in the range: "up" for the whole take (the camera's tilt) is taken from the
          body there, instead of being estimated from every frame (a lean or crouch elsewhere no longer tips the take)
Deleting an edit and solving again undoes it: the landmarks themselves are never changed.
"""
from __future__ import annotations

import numpy as np

# MediaPipe landmark indices (the performer's own left / right)
REGIONS = {
    "head": list(range(0, 11)),
    "left_arm": [11, 13, 15, 17, 19, 21], "right_arm": [12, 14, 16, 18, 20, 22],
    "left_leg": [23, 25, 27, 29, 31], "right_leg": [24, 26, 28, 30, 32],
}
REGIONS["arms"] = REGIONS["left_arm"] + REGIONS["right_arm"]
REGIONS["legs"] = REGIONS["left_leg"] + REGIONS["right_leg"]
REGIONS["body"] = list(range(33))
FOOT = {"left": [0, 1], "right": [2, 3]}        # solve_take contact columns: L heel, L toe, R heel, R toe
TYPES = {"ignore", "plant", "free", "hold", "upright"}


def frames(e: dict, fps: float, n: int) -> slice:
    a = int(np.clip(round(float(e.get("start", 0.0)) * fps), 0, n))
    b = int(np.clip(round(float(e.get("end", 0.0)) * fps) + 1, a, n))
    return slice(a, b)


def validate(edits) -> list:
    """the edits that can be applied (unknown types, regions or sides are dropped, never guessed)"""
    out = []
    for e in edits or []:
        if not isinstance(e, dict) or e.get("type") not in TYPES:
            continue
        if e["type"] == "ignore" and e.get("region") not in REGIONS:
            continue
        if e["type"] in ("plant", "free") and e.get("side") not in FOOT:
            continue
        out.append(e)
    return out


def apply_to_track(tr: dict, edits: list) -> dict:
    """copy of the track with ignored landmarks invisible"""
    vis = np.array(tr["vis"], np.float64, copy=True)
    n, fps = len(vis), float(tr["fps"])
    for e in edits:
        if e["type"] == "ignore":
            vis[frames(e, fps, n), REGIONS[e["region"]]] = 0.0
    return dict(tr, vis=vis)


def contact_override(edits: list, fps: float, n: int) -> np.ndarray | None:
    """[N, 4] int8: +1 planted, -1 free, 0 detected (solve_take contact_edits)"""
    o = np.zeros((n, 4), np.int8)
    for e in edits:
        if e["type"] in ("plant", "free"):
            o[frames(e, fps, n), FOOT[e["side"]]] = 1 if e["type"] == "plant" else -1
    return o if o.any() else None


def upright_frames(edits: list, fps: float, n: int) -> np.ndarray | None:
    """[N] bool: frames the user marked as standing straight (solve_take upright)"""
    u = np.zeros(n, bool)
    for e in edits:
        if e["type"] == "upright":
            u[frames(e, fps, n)] = True
    return u if u.any() else None


def apply_to_root(root: np.ndarray, edits: list, fps: float) -> np.ndarray:
    """hold: no travel inside the range; what comes after keeps its own motion from where the body stayed"""
    root = root.copy()
    for e in edits:
        if e["type"] != "hold":
            continue
        s = frames(e, fps, len(root))
        if s.stop - s.start < 2:
            continue
        drift = root[s.stop - 1, [0, 2]] - root[s.start, [0, 2]]
        root[s, 0], root[s, 2] = root[s.start, 0], root[s.start, 2]
        root[s.stop:, 0] -= drift[0]
        root[s.stop:, 2] -= drift[1]
    return root


if __name__ == "__main__":
    tr = {"vis": np.ones((30, 33)), "fps": 10.0}
    ed = validate([{"type": "ignore", "region": "arms", "start": 0.5, "end": 1.0}, {"type": "bogus"},
                   {"type": "plant", "side": "left", "start": 0, "end": 0.2}, {"type": "hold", "start": 1.0, "end": 2.0}])
    assert len(ed) == 3
    v = apply_to_track(tr, ed)["vis"]
    assert v[5:11, 11].sum() == 0 and v[4, 11] == 1 and v[11, 11] == 1 and v[7, 0] == 1 and tr["vis"].all()
    o = contact_override(ed, 10.0, 30)
    assert (o[0:3, :2] == 1).all() and (o[3:, :] == 0).all() and (o[:, 2:] == 0).all()
    r = np.stack([np.arange(30.0), np.zeros(30), np.zeros(30)], 1)
    h = apply_to_root(r, ed, 10.0)
    assert (h[10:21, 0] == 10).all() and h[21, 0] == 11 and h[29, 0] == 19
    u = upright_frames(validate([{"type": "upright", "start": 0.0, "end": 0.4}]), 10.0, 30)
    assert u[:5].all() and not u[5:].any() and upright_frames(ed, 10.0, 30) is None
    print("edits ok")
