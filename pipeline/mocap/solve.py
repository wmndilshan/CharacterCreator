"""Tracked landmarks -> SMPL-24 motion for the editor, by optimising the whole take at once.

The body is the SMPL mean body (bone directions carry over to any character; travel is rescaled in the editor). Per
frame the unknowns are the pelvis orientation and position in the camera, the shoulders (6D rotations) and the other
joints as Euler angles in the editor's convention (R = Rx Ry Rz, BodyMotion.cpp) inside its anatomical limits: knees and
elbows are hinges, so they cannot bend backwards or twist.

Terms: 2D reprojection of joints and surface markers (heels, toes, nose, ears, fingers) to the image landmarks through a
pinhole camera; 3D bone directions from MediaPipe's world landmarks (weaker: their depth is the least reliable part);
joint limits; temporal smoothness (acceleration); a light rest prior on joints the video cannot see well. A second pass
adds foot contacts found on the first result: planted points stay put and on the floor, no point goes below it.
Gravity: the camera's tilt is estimated from the standing body (ankles to neck) and from the floor the planted feet
touch, so the character stands upright whatever the camera pitch.
"""
from __future__ import annotations

import math

import numpy as np
import torch

from .body import PARENTS, mean_body

torch.set_num_threads(max(1, min(8, torch.get_num_threads())))

# MediaPipe landmark -> SMPL joint (J) or surface vertex (V)
MARKERS = {
    0: ("V", 332), 2: ("V", 2800), 5: ("V", 6260), 7: ("V", 583), 8: ("V", 4071),
    11: ("J", 16), 12: ("J", 17), 13: ("J", 18), 14: ("J", 19), 15: ("J", 20), 16: ("J", 21),
    17: ("V", 2673), 18: ("V", 6133), 19: ("V", 2319), 20: ("V", 5782), 21: ("V", 2746), 22: ("V", 6191),
    23: ("J", 1), 24: ("J", 2), 25: ("J", 4), 26: ("J", 5), 27: ("J", 7), 28: ("J", 8),
    29: ("V", 3387), 30: ("V", 6787), 31: ("V", 3216), 32: ("V", 6617),
}
# relative weight of each landmark in the 2D term (fingers and face are small and noisy)
W2D = {0: 0.5, 2: 0.3, 5: 0.3, 7: 0.4, 8: 0.4, 17: 0.25, 18: 0.25, 19: 0.25, 20: 0.25, 21: 0.25, 22: 0.25,
       23: 0.8, 24: 0.8, 29: 0.7, 30: 0.7, 31: 0.7, 32: 0.7}
# 3D direction pairs (MediaPipe landmarks)
SEGMENTS = [(11, 13), (13, 15), (12, 14), (14, 16), (23, 25), (25, 27), (24, 26), (26, 28), (29, 31), (30, 32),
            (23, 24), (11, 12), (7, 8), (15, 19), (16, 20)]
SEG_W = {(23, 24): 0.6, (11, 12): 0.8, (7, 8): 0.5, (29, 31): 0.6, (30, 32): 0.6, (15, 19): 0.3, (16, 20): 0.3}

# joints as Euler (x, y, z) with left-side limits in degrees (BodyMotion.cpp kLeftLimits; right mirrors y, z)
EULER = {1: ((-130, -60, -30), (40, 60, 75)), 3: ((-30, -30, -25), (35, 30, 25)), 4: ((0, -2, -2), (150, 2, 2)),
         6: ((-30, -30, -25), (35, 30, 25)), 7: ((-45, -30, -25), (50, 30, 25)), 9: ((-30, -30, -25), (35, 30, 25)),
         12: ((-45, -60, -40), (45, 60, 40)), 13: ((-25, -25, -15), (25, 25, 30)), 15: ((-50, -70, -40), (50, 70, 40)),
         18: ((-3, -150, -3), (3, 0, 3)), 20: ((-90, -60, -80), (90, 60, 80))}
RIGHT_OF = {2: 1, 5: 4, 8: 7, 14: 13, 19: 18, 21: 20}
E_JOINTS = sorted(list(EULER) + list(RIGHT_OF))
R6_JOINTS = [0, 16, 17]


def _limits():
    lo = np.zeros((len(E_JOINTS), 3))
    hi = np.zeros((len(E_JOINTS), 3))
    for i, j in enumerate(E_JOINTS):
        if j in EULER:
            lo[i], hi[i] = EULER[j]
        else:
            l, h = EULER[RIGHT_OF[j]]
            lo[i] = (l[0], -h[1], -h[2])
            hi[i] = (h[0], -l[1], -l[2])
    return np.radians(lo), np.radians(hi)


def _rx(a):
    c, s, o, z = torch.cos(a), torch.sin(a), torch.ones_like(a), torch.zeros_like(a)
    return torch.stack([o, z, z, z, c, -s, z, s, c], -1).reshape(*a.shape, 3, 3)


def _ry(a):
    c, s, o, z = torch.cos(a), torch.sin(a), torch.ones_like(a), torch.zeros_like(a)
    return torch.stack([c, z, s, z, o, z, -s, z, c], -1).reshape(*a.shape, 3, 3)


def _rz(a):
    c, s, o, z = torch.cos(a), torch.sin(a), torch.ones_like(a), torch.zeros_like(a)
    return torch.stack([c, -s, z, s, c, z, z, z, o], -1).reshape(*a.shape, 3, 3)


def euler_mat(e):
    return _rx(e[..., 0]) @ _ry(e[..., 1]) @ _rz(e[..., 2])


def r6_mat(x):
    a, b = x[..., :3], x[..., 3:]
    c1 = a / a.norm(dim=-1, keepdim=True).clamp_min(1e-8)
    b = b - (c1 * b).sum(-1, keepdim=True) * c1
    c2 = b / b.norm(dim=-1, keepdim=True).clamp_min(1e-8)
    return torch.stack([c1, c2, torch.cross(c1, c2, dim=-1)], -1)


def mat_r6(R):
    return np.concatenate([R[..., :, 0], R[..., :, 1]], -1)


def mat_euler_np(R):
    """inverse of Rx Ry Rz (numpy)"""
    b = np.arcsin(np.clip(R[..., 0, 2], -1, 1))
    a = np.arctan2(-R[..., 1, 2], R[..., 2, 2])
    c = np.arctan2(-R[..., 0, 1], R[..., 0, 0])
    return np.stack([a, b, c], -1)


class Model:
    """the body as torch tensors: FK, markers"""

    def __init__(self, body):
        self.body = body
        self.off = torch.tensor(body.offsets, dtype=torch.float64)
        self.J = torch.tensor(body.J, dtype=torch.float64)
        vids = sorted({v for t, v in MARKERS.values() if t == "V"})
        self.vids = vids
        self.vrest = torch.tensor(body.v_rest[vids], dtype=torch.float64)
        self.vw = torch.tensor(body.weights[vids], dtype=torch.float64)
        self.lm = sorted(MARKERS)
        # SMPL shape is linear: joints and marker vertices as functions of the 10 betas (for estimating the performer)
        self._J0 = torch.tensor(body.J_reg @ body.v_template, dtype=torch.float64)
        self._Jd = torch.tensor(np.einsum("jv,vcb->jcb", body.J_reg, body.shapedirs), dtype=torch.float64)
        self._V0 = torch.tensor(body.v_template[vids], dtype=torch.float64)
        self._Vd = torch.tensor(body.shapedirs[vids], dtype=torch.float64)
        self._par = torch.tensor(np.maximum(PARENTS, 0))

    def set_betas(self, b):
        """b: torch [10] (may require grad) -> joints, bone offsets and marker vertices of that shape"""
        self.J = self._J0 + torch.einsum("jcb,b->jc", self._Jd, b)
        off = self.J - self.J[self._par]
        self.off = torch.cat([torch.zeros(1, 3, dtype=off.dtype), off[1:]], 0)
        self.vrest = self._V0 + torch.einsum("vcb,b->vc", self._Vd, b)

    def fk(self, R):
        """R [N,24,3,3] -> G [N,24,3,3], P [N,24,3] (pelvis at 0)"""
        G = [None] * 24
        P = [None] * 24
        for j in range(24):
            p = PARENTS[j]
            if p < 0:
                G[j] = R[:, j]
                P[j] = torch.zeros(R.shape[0], 3, dtype=R.dtype)
            else:
                G[j] = G[p] @ R[:, j]
                P[j] = P[p] + (G[p] @ self.off[j])
        return torch.stack(G, 1), torch.stack(P, 1)

    def markers(self, G, P):
        """[N, 33, 3] model points for the MediaPipe landmarks (unused ones are 0)"""
        T = P - torch.einsum("njab,jb->nja", G, self.J)
        A = torch.einsum("vj,njab->nvab", self.vw, G)
        t = torch.einsum("vj,nja->nva", self.vw, T)
        V = torch.einsum("nvab,vb->nva", A, self.vrest) + t
        out = torch.zeros(G.shape[0], 33, 3, dtype=G.dtype)
        for k, (typ, i) in MARKERS.items():
            out[:, k] = P[:, i] if typ == "J" else V[:, self.vids.index(i)]
        return out


def _torso_frame(X):
    """[N,3,3] columns x (right hip -> left hip), y (hips -> shoulders), z; X [N,33,3] (torch)"""
    x = X[:, 23] - X[:, 24]
    x = x / x.norm(dim=-1, keepdim=True).clamp_min(1e-8)
    y = 0.5 * (X[:, 11] + X[:, 12] - X[:, 23] - X[:, 24])
    y = y - (y * x).sum(-1, keepdim=True) * x
    y = y / y.norm(dim=-1, keepdim=True).clamp_min(1e-8)
    return torch.stack([x, y, torch.cross(x, y, dim=-1)], -1)


def spline_basis(N: int, step: float) -> np.ndarray:
    """[N, K] uniform cubic B-spline basis, a control point every `step` frames (motion faster than ~fps/(2.5 step) Hz
    cannot be represented: per-frame tracking noise is filtered by construction)"""
    step = max(1.0, float(step))
    K = int(math.ceil((N - 1) / step)) + 3
    t = (np.arange(N)[:, None] - (np.arange(K)[None, :] - 1) * step) / step
    a = np.abs(t)
    return np.where(a < 1, 2 / 3 - a ** 2 + a ** 3 / 2, np.where(a < 2, (2 - a) ** 3 / 6, 0.0))


def _gm(r2, s2):
    """Geman-McClure on squared residuals"""
    return r2 / (r2 + s2)


def _smooth_fill(x, w, iters=2):
    """fill frames without observations by linear interpolation over time (x [N, ...], w [N] bool)"""
    x = x.copy()
    idx = np.where(w)[0]
    if len(idx) == 0:
        return x
    flat = x.reshape(len(x), -1)
    for c in range(flat.shape[1]):
        flat[:, c] = np.interp(np.arange(len(x)), idx, flat[idx, c])
    return flat.reshape(x.shape)


def init_root_rotation(world):
    """pelvis orientation in the camera-aligned frame from hips and shoulders (as the analytic retarget did)"""
    L, Rr = world[:, 23], world[:, 24]
    hip_c = 0.5 * (L + Rr)
    sh_c = 0.5 * (world[:, 11] + world[:, 12])
    x = L - Rr
    x /= np.linalg.norm(x, axis=1, keepdims=True) + 1e-9
    y = sh_c - hip_c
    y = y - (y * x).sum(1, keepdims=True) * x
    y /= np.linalg.norm(y, axis=1, keepdims=True) + 1e-9
    z = np.cross(x, y)
    return np.stack([x, y, z], -1)


def estimate_gravity(P_cam, knee_ok, contacts_pts=None, max_deg=20.0):
    """up vector in the camera-aligned frame: the mean ankles->neck axis of frames with straight legs (falls back to
    pelvis->neck), refined by the plane of planted foot points when they spread over the floor"""
    ank = 0.5 * (P_cam[:, 7] + P_cam[:, 8])
    v = P_cam[:, 12] - ank
    if knee_ok.sum() >= 5:
        v = v[knee_ok]
    else:
        v = (P_cam[:, 12] - P_cam[:, 0])
    v = v / np.linalg.norm(v, axis=1, keepdims=True)
    g = v.mean(0)
    g /= np.linalg.norm(g)
    how = "standing axis"
    if contacts_pts is not None and len(contacts_pts) >= 30:
        Q = contacts_pts - contacts_pts.mean(0)
        U, S, Vt = np.linalg.svd(Q, full_matrices=False)
        n = Vt[2] * np.sign(Vt[2] @ g)
        spread = S[1] / max(S[0], 1e-9)
        if S[1] / math.sqrt(len(Q)) > 0.12 and spread > 0.25 and S[2] < 0.35 * S[1] and math.degrees(math.acos(min(1.0, n @ g))) < max_deg:
            g = n
            how = "floor plane"
    return g, how


def unit_mean(u, max_deg=15.0):
    """robust mean direction of unit vectors [N, 3] (drops those further than max_deg from it) -> (g, mean spread deg)"""
    u = u / (np.linalg.norm(u, axis=1, keepdims=True) + 1e-9)
    g = u.mean(0)
    g /= np.linalg.norm(g) + 1e-9
    for _ in range(3):
        ok = u @ g > math.cos(math.radians(max_deg))
        if ok.sum() >= 5:
            g = u[ok].mean(0)
            g /= np.linalg.norm(g) + 1e-9
    return g, float(np.degrees(np.arccos(np.clip(u @ g, -1, 1))).mean())


def com_gravity(com, pts, con, min_frames=15):
    """gravity from balance: averaged over a take the ground pushes from the planted feet through the centre of mass
    (its mean acceleration is ~0), so the mean direction from the planted points to the mass centre is up.
    com [N, 3], pts [N, 4, 3] contact points, con [N, 4] -> (g or None, frames used)"""
    t = np.where(con.any(1))[0]
    if len(t) < min_frames:
        return None, len(t)
    c = np.stack([pts[i][con[i]].mean(0) for i in t])
    return unit_mean(com[t] - c, 25.0)[0], len(t)


def rot_to_up(g):
    """rotation that takes g to +Y (and keeps the camera's forward as close as possible)"""
    y = g / np.linalg.norm(g)
    z = np.array([0.0, 0.0, 1.0]) - y[2] * y
    z /= np.linalg.norm(z)
    x = np.cross(y, z)
    return np.stack([x, y, z])          # rows: world axes in camera-aligned coordinates


def detect_contacts(Pw, fps, h_tol=0.045, v_tol=0.35, min_len=3):
    """[N, 4] planted flags for L heel, L toe, R heel, R toe points (world, +Y up)"""
    y = Pw[..., 1]
    floor = np.percentile(y.min(1), 10)
    v = np.zeros_like(y)
    v[1:-1] = np.linalg.norm(Pw[2:] - Pw[:-2], axis=-1) * fps * 0.5
    v[0], v[-1] = v[1], v[-2]
    c = (y - floor < h_tol) & (v < v_tol)
    # drop blips, close short gaps
    for k in range(c.shape[1]):
        s = c[:, k].copy()
        i = 0
        while i < len(s):
            j = i
            while j < len(s) and s[j] == s[i]:
                j += 1
            if s[i] and j - i < min_len:
                s[i:j] = False
            elif not s[i] and j - i <= 2 and i > 0 and j < len(s):
                s[i:j] = True
            i = j
        c[:, k] = s
    return c, floor


def long_air(planted, fps, max_s=1.0):
    """[N] frames inside a no-contact stretch longer than max_s: longer than any jump, so the depth or the legs are wrong
    there (a wide stance seen front-on came out 40 cm off the floor for 7 s). Pulling the feet down inside the fit broke
    the match to the video (80 px), so only the root height is let down.
    shortcut: a jump inside such a stretch is flattened too; per-jump detection if that shows up"""
    out = np.zeros(len(planted), bool)
    i = 0
    while i < len(planted):
        j = i
        while j < len(planted) and planted[j] == planted[i]:
            j += 1
        if not planted[i] and j - i > max_s * fps:
            out[i:j] = True
        i = j
    return out


def slow_in_image(img, vis, scale_px, fps, Rc=None, f=None, size=None, thr=0.008):
    """[N, 4] heel / toe landmarks (29, 31, 30, 32) that barely move in the image: with a static camera a planted foot
    stays put in the video, and the 2D landmarks are accurate to a few pixels. A turning camera's own image motion is
    removed first (pure rotation: H = K R K^-1)."""
    ids = [29, 31, 30, 32]
    uv = img[:, ids].copy()
    N = len(uv)
    if Rc is not None and f is not None:
        W, H = size
        K = np.array([[f, 0, W / 2], [0, f, H / 2], [0, 0, 1.0]])
        Ki = np.linalg.inv(K)
        for t in range(N - 1, 0, -1):     # bring frame t's points back into frame t-1's view
            Hm = K @ (Rc[t - 1] @ Rc[t].T) @ Ki
            q = np.concatenate([uv[t], np.ones((4, 1))], 1) @ Hm.T
            uv[t] = q[:, :2] / q[:, 2:3]
        sp = np.zeros((N, 4))
        sp[1:] = np.linalg.norm(uv[1:] - img[:-1, ids], axis=-1)
        sp[0] = sp[1]
    else:
        sp = np.zeros((N, 4))
        sp[1:-1] = np.linalg.norm(uv[2:] - uv[:-2], axis=-1) / 2
        sp[0], sp[-1] = sp[1], sp[-2] if N > 2 else sp[1]
    sp = sp / max(scale_px, 1.0) * (30.0 / fps)
    return (sp < thr) & (vis[:, ids] > 0.5)


WEIGHTS = dict(dir3d=1.0, reproj=0.05, limits=50.0, spine=0.2, rest=0.02, smooth=60.0, smooth_rot=6000.0, smooth_root=3000.0, slide=40.0,
               floor=20.0, penetration=40.0, fast_a0=0.03,
               use_lifter=0.75,     # 3D from the trained lifter (lifter.py), blended with MediaPipe's (1: lifter only), when the model is there
               lifter_abs=0.0,      # 1: compare the lifter's directions in the camera too (limbs ~1 deg better, but whole bodies tip over: sitting 27 deg)
               shape=0.0,           # > 0: estimate the performer's body shape (betas, prior weight); 0: the mean body
               contact_2d=1.0,      # feet that are still in the image (and near the floor) count as planted too
               lock_travel=1.0,     # root travel rebuilt from the planted feet (retarget.locked_travel)
               lock_travel_s=1.0,   # ... and pulled to the fitted path over this many seconds (0: feet only)
               lifter_fast=3.0,     # the lifter yields to MediaPipe where 2D limb acceleration passes this many fast_a0
               floor_max_deg=10.0,  # the planted feet's plane replaces the standing axis as "up" only this close to it (its
                                    # depth tilt from one camera is unreliable: 20 deg let whole takes lean 15 deg)
               lifter_v2=1.0,       # 1: the 81-frame lifter with the gravity head (lifter.MODEL_V2)
               grav_lift=1.0,       # weight of the lifter's gravity against the standing axis (1: lifter only)
               grav_com=0.0,        # weight of the balance estimate (centre of mass over the planted feet)
               lifter_torso=0.5,    # the torso's whole orientation from the lifter, in the camera (per-frame tilt)
               travel_smooth=2.0,   # Gaussian sigma (frames) over the locked travel (its steps jitter)
               air_soft=1.0)        # 1: smooth dead zone for the height under the feet (0: the hard 3 cm cut of Phase 3)


def solve_take(tr: dict, body=None, focal: float | None = None, iters=(100, 200, 120), contacts=True, weights=None,
               polish_iters: int = 0, knot_s: float = 0.06, verbose=False, contact_edits=None, upright=None) -> dict:
    """tr: track.track_frames output. Returns R [N,24,3,3] (gravity up), root [N,3] (x,z travel from the start,
    y = height of the lowest foot point above the floor), contacts [N,4], camera and diagnostics.
    contact_edits: [N,4] int8 user corrections, +1 planted / -1 free / 0 detected (mocap.edits).
    upright: [N] bool frames the user marked as standing straight: up comes from the body there, and nothing else."""
    body = body or mean_body()
    Wt = dict(WEIGHTS, **(weights or {}))
    M = Model(body)
    world = np.asarray(tr["world"], np.float64)
    img = np.asarray(tr["img"], np.float64)
    vis = np.asarray(tr["vis"], np.float64) * np.asarray(tr["present"], np.float64)[:, None]
    fps = float(tr["fps"])
    W, H = (int(v) for v in tr["size"])
    N = len(world)
    f = float(focal or max(W, H))
    pres = vis.max(1) > 0
    world = _smooth_fill(world, pres)
    img = _smooth_fill(img, pres)
    wv = np.clip((vis - 0.2) / 0.6, 0.0, 1.0)            # visibility -> weight
    from . import lifter
    lp = lifter.MODEL_V2 if Wt["lifter_v2"] > 0 and lifter.MODEL_V2.is_file() else lifter.MODEL_V1
    lifted = Wt["use_lifter"] > 0 and lifter.available(lp)
    up_lift = L3 = None
    if lifted:   # camera coordinates (x right, y down, z away) -> the camera-aligned body axes MediaPipe's world uses
        L3, up_c = lifter.lift_full(img, vis * pres[:, None], lp)
        L3 = L3 * np.array([1.0, -1.0, -1.0])
        up_lift = None if up_c is None else up_c * np.array([1.0, -1.0, -1.0])
        u = np.full(N, min(float(Wt["use_lifter"]), 1.0))   # they err on different frames: the blend gets depth right more often
        if Wt["fast_a0"] > 0 and N >= 3:   # ... but the lifter's 0.9 s window smooths fast swings (a sprint): per frame there, MediaPipe
            lj = [13, 14, 15, 16, 25, 26, 27, 28]
            sp = max(float(np.median(np.linalg.norm(img[pres][:, 27] - img[pres][:, 11], axis=1))) if pres.any() else 300.0, 40.0)
            a2 = np.zeros(N)
            a2[1:-1] = np.linalg.norm(img[2:, lj] - 2 * img[1:-1, lj] + img[:-2, lj], axis=-1).max(1) / sp * (30.0 / fps) ** 2
            a2 = np.convolve(np.pad(a2, 4, mode="edge"), np.ones(9) / 9, mode="valid")
            u = u / (1.0 + (a2 / (Wt["fast_a0"] * Wt["lifter_fast"])) ** 2)
        world[:, lifter.LM] = u[:, None, None] * L3[:, lifter.LM] + (1.0 - u[:, None, None]) * world[:, lifter.LM]
    # a panning camera: per-frame rotation from the first frame's camera (track.camera_motion); everything is solved in
    # the first frame's camera, so the performer's own turning and travel are kept apart from the camera's
    Rc = np.asarray(tr["cam_rot"], np.float64) if "cam_rot" in tr and Wt.get("camera_motion", 1.0) > 0 else None
    if Rc is not None:
        Fl = np.diag([1.0, -1.0, -1.0])
        Rc_al = Fl @ Rc @ Fl
        world = np.einsum("nkj,nji->nki", world, Rc_al)   # camera-t aligned -> camera-0 aligned (row vectors)
        if L3 is not None:
            L3 = np.einsum("nkj,nji->nki", L3, Rc_al)
        if up_lift is not None:
            up_lift = np.einsum("nj,nji->ni", up_lift, Rc_al)

    # ---- initial values
    R0 = init_root_rotation(world)
    # camera-aligned frame -> camera: (x, -y, -z); pelvis depth from the torso's pixel size
    hip_px = 0.5 * (img[:, 23] + img[:, 24])
    sh_px = 0.5 * (img[:, 11] + img[:, 12])
    tors_px = np.linalg.norm(sh_px - hip_px, axis=1)
    tors_m = np.linalg.norm(0.5 * (world[:, 11] + world[:, 12]) - 0.5 * (world[:, 23] + world[:, 24]), axis=1)
    model_tors = float(np.linalg.norm(body.J[16] + body.J[17] - body.J[1] - body.J[2]) / 2)
    z0 = f * model_tors / np.maximum(np.median(tors_px[pres]) if pres.any() else 100.0, 1.0)
    z0 = np.full(N, z0)
    z_frame = f * model_tors / np.maximum(tors_px, 1.0)
    z0 = np.where(pres, 0.5 * z0 + 0.5 * z_frame, z0)
    from scipy.ndimage import uniform_filter1d
    z0 = uniform_filter1d(z0, size=min(N, 15))
    t0 = np.stack([(hip_px[:, 0] - W / 2) * z0 / f, (hip_px[:, 1] - H / 2) * z0 / f, z0], 1)   # camera coords
    if Rc is not None:
        t0 = np.einsum("nji,nj->ni", Rc, t0)               # camera t -> camera 0

    dt = torch.float64
    lo, hi = (torch.tensor(a, dtype=dt) for a in _limits())
    E0 = np.zeros((N, len(E_JOINTS), 3))
    E0[:, E_JOINTS.index(4), 0] = 0.1
    E0[:, E_JOINTS.index(5), 0] = 0.1
    E0[:, E_JOINTS.index(18), 1] = -0.2
    E0[:, E_JOINTS.index(19), 1] = 0.2
    rest_sh = np.zeros((N, 2, 3, 3))
    for k, s in enumerate((1.0, -1.0)):   # arms down-ish start
        a = math.radians(-70.0 * s)
        rest_sh[:, k] = np.array([[math.cos(a), -math.sin(a), 0], [math.sin(a), math.cos(a), 0], [0, 0, 1]])
    R60 = np.concatenate([mat_r6(R0)[:, None], mat_r6(rest_sh)], 1)
    # every trajectory is a cubic B-spline over time (controls every knot_s seconds)
    Bn = spline_basis(N, knot_s * fps)
    Bp = np.linalg.pinv(Bn)
    B = torch.tensor(Bn, dtype=dt)
    ctl = lambda x: torch.tensor(np.einsum("kn,n...->k...", Bp, x), dtype=dt).requires_grad_(True)  # noqa: E731
    cE, cR6, cT = ctl(E0), ctl(R60), ctl(t0)

    def cur():
        return (torch.einsum("nk,k...->n...", B, cE), torch.einsum("nk,k...->n...", B, cR6),
                torch.einsum("nk,k...->n...", B, cT))

    img_t = torch.tensor(img, dtype=dt)
    w2 = torch.tensor(wv, dtype=dt)
    lmw = torch.tensor([W2D.get(k, 1.0) if k in MARKERS else 0.0 for k in range(33)], dtype=dt)
    world_t = torch.tensor(world, dtype=dt)
    Fo = _torso_frame(world_t)
    torso_on = L3 is not None and Wt["lifter_torso"] > 0
    Fl = _torso_frame(torch.tensor(L3, dtype=dt)) if torso_on else None
    # ... yielding on fast frames, more steeply than the joints (a sprint's torso pulled to the lifter took the ankles 56 px off)
    wtor = torch.tensor(np.minimum(wv[:, [11, 12, 23, 24]].min(1), 1.0) * (u / u.max()) ** 4, dtype=dt) if torso_on else None
    logf = torch.zeros(1, dtype=dt, requires_grad=True)     # focal refinement (log scale)
    scale_px = float(np.median(np.linalg.norm(img[pres][:, 27] - img[pres][:, 11], axis=1))) if pres.any() else 300.0
    scale_px = max(scale_px, 40.0)
    # fast motion (a sprint's leg swing): the 2D landmarks, accurate to a few pixels, show where limbs really accelerate,
    # and there the smoothing yields; slow takes (acceleration well under fast_a0) are smoothed as before
    fw = np.ones(max(N - 2, 1))
    if Wt["fast_a0"] > 0 and N >= 3:
        lj = [13, 14, 15, 16, 25, 26, 27, 28]
        a2d = np.linalg.norm(img[2:, lj] - 2 * img[1:-1, lj] + img[:-2, lj], axis=-1).max(1) / scale_px * (30.0 / fps) ** 2
        a2d = np.convolve(np.pad(a2d, 2, mode="edge"), np.ones(5) / 5, mode="valid")
        fw = 1.0 / (1.0 + (a2d / Wt["fast_a0"]) ** 2)
    fw_t = torch.tensor(fw, dtype=dt)
    flip = torch.tensor([1.0, -1.0, -1.0], dtype=dt)
    e_idx = torch.tensor(E_JOINTS)
    r6_idx = torch.tensor(R6_JOINTS)
    eye = torch.eye(3, dtype=dt).expand(N, 24, 3, 3)

    def build(E, R6):
        R = eye.clone()
        R[:, e_idx] = euler_mat(E)
        R[:, r6_idx] = r6_mat(R6)
        return R

    Rc_t = torch.tensor(Rc, dtype=dt) if Rc is not None else None
    beta = torch.zeros(10, dtype=dt, requires_grad=True)
    shape_on = Wt["shape"] > 0

    def project(Xc):
        if Rc_t is not None:
            Xc = torch.einsum("nij,nkj->nki", Rc_t, Xc)   # camera 0 -> camera t
        z = Xc[..., 2].clamp_min(0.2)
        ff = f * torch.exp(logf)
        return torch.stack([ff * Xc[..., 0] / z + W / 2, ff * Xc[..., 1] / z + H / 2], -1)

    con_t = None
    floor_y = None
    Rup_t = None
    state = {}

    def loss_fn(stage):
        E, R6, T = cur()
        R = build(E, R6)
        if shape_on:
            M.set_betas(beta)
        G, P = M.fk(R)
        X = M.markers(G, P)                               # body frame (camera-aligned axes), pelvis at 0
        Xc = X * flip + T[:, None]                        # camera coordinates
        L = {}
        # 3D directions (scale-free). MediaPipe's world frame is neither camera- nor gravity-aligned, so after the first
        # stage they are compared in each body's own hip/shoulder frame: only the posture comes from them
        Fm = _torso_frame(X) if stage >= 1 and not (lifted and Wt["lifter_abs"] > 0) else None
        d3 = []
        for a, b in SEGMENTS:
            dm = X[:, b] - X[:, a]
            do = world_t[:, b] - world_t[:, a]
            dm = dm / dm.norm(dim=-1, keepdim=True).clamp_min(1e-6)
            do = do / do.norm(dim=-1, keepdim=True).clamp_min(1e-6)
            if Fm is not None:
                dm = torch.einsum("nji,nj->ni", Fm, dm)
                do = torch.einsum("nji,nj->ni", Fo, do)
            ww = w2[:, a] * w2[:, b] * SEG_W.get((a, b), 1.0)
            d3.append((ww * ((dm - do) ** 2).sum(-1)).mean())
        L["dir3d"] = (1.0 if stage == 0 else Wt["dir3d"]) * sum(d3)
        if stage >= 1 and torso_on:   # the torso's tilt and turn in the camera from the lifter (posture alone leaves it free)
            Ft = Fm if Fm is not None else _torso_frame(X)
            L["torso"] = Wt["lifter_torso"] * (wtor * ((Ft - Fl) ** 2).sum((-1, -2))).mean()
        if stage >= 1:
            uv = project(Xc)
            r2 = (((uv - img_t) / scale_px) ** 2).sum(-1)
            L["reproj"] = Wt["reproj"] * (w2 * lmw * _gm(r2, 0.03 ** 2)).sum(-1).mean()
            L["focal"] = 0.05 * (logf ** 2).sum()
            if shape_on:
                L["shape"] = Wt["shape"] * (beta ** 2).sum()
        # limits (Euler box), rest prior on weakly observed joints, smoothness
        L["limits"] = Wt["limits"] * ((torch.relu(lo - E) ** 2) + (torch.relu(E - hi) ** 2)).sum(-1).mean()
        spine = [E_JOINTS.index(j) for j in (3, 6, 9)]
        L["spine"] = Wt["spine"] * ((E[:, spine[0]] - E[:, spine[1]]) ** 2 + (E[:, spine[1]] - E[:, spine[2]]) ** 2).sum(-1).mean()
        weak = [E_JOINTS.index(j) for j in (13, 14, 20, 21, 7, 8)]
        L["rest"] = Wt["rest"] * (E[:, weak] ** 2).sum(-1).mean()
        if N >= 3:
            acc = Xc[2:] - 2 * Xc[1:-1] + Xc[:-2]
            k4 = (fps / 30.0) ** 4                         # accelerations per frame^2 at 30 fps
            L["smooth"] = Wt["smooth"] * k4 * ((acc ** 2).sum(-1) * fw_t[:, None]).mean()
            ta = T[2:] - 2 * T[1:-1] + T[:-2]          # pelvis path; depth (z) is the noisiest
            L["smooth_root"] = Wt["smooth_root"] * k4 * ((ta[:, 0] ** 2 + ta[:, 1] ** 2 + 4.0 * ta[:, 2] ** 2) * fw_t).mean()
            ea = E[2:] - 2 * E[1:-1] + E[:-2]
            ra = R6[2:] - 2 * R6[1:-1] + R6[:-2]
            L["smooth_rot"] = Wt["smooth_rot"] * k4 * (((ea ** 2).sum(-1) * fw_t[:, None]).mean() + ((ra ** 2).sum(-1) * fw_t[:, None]).mean())
        if stage >= 2 and con_t is not None:
            Xw = (Xc @ Rup_t.T)                           # camera -> gravity world (rows map)
            fp = Xw[:, [29, 31, 30, 32]]
            v = fp[1:] - fp[:-1]
            cm = con_t[1:] & con_t[:-1]
            L["contact_slide"] = Wt["slide"] * ((v ** 2).sum(-1) * cm).sum() / max(1.0, float(cm.sum()))
            h = fp[..., 1] - floor_y
            L["contact_floor"] = Wt["floor"] * ((h ** 2) * con_t).sum() / max(1.0, float(con_t.sum()))
            allf = Xw[:, [27, 28, 29, 30, 31, 32]][..., 1] - floor_y
            L["penetration"] = Wt["penetration"] * (torch.relu(-allf) ** 2).mean()
        return sum(L.values()), L, R, P, Xc

    def polish(stage, n):
        """L-BFGS finish: Adam leaves per-frame parameter noise, which shows as jitter"""
        if n <= 0:
            return
        params = [cE, cR6, cT] + ([logf] if focal is None else []) + ([beta] if shape_on else [])
        opt = torch.optim.LBFGS(params, lr=0.5, max_iter=n, history_size=20, line_search_fn="strong_wolfe")

        def closure():
            opt.zero_grad()
            tot, *_ = loss_fn(stage)
            tot.backward()
            return tot
        opt.step(closure)

    def run(stage, n, lr):
        opt = torch.optim.Adam([cE, cR6, cT] + ([logf] if stage >= 1 and focal is None else []) + ([beta] if stage >= 1 and shape_on else []), lr=lr)
        sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, n, eta_min=lr * 0.1)
        for it in range(n):
            opt.zero_grad()
            tot, L, *_ = loss_fn(stage)
            tot.backward()
            cT.grad[:, 2] *= 0.3 if stage == 0 else 1.0
            opt.step()
            sched.step()
            if verbose and (it % 50 == 0 or it == n - 1):
                print(stage, it, {k: round(float(v.detach()), 5) for k, v in L.items()}, 'f', round(f * float(torch.exp(logf.detach())), 1))
        return L

    run(0, iters[0], 0.04)
    run(1, iters[1], 0.02)
    polish(1, polish_iters)
    with torch.no_grad():
        _, L, R, P, Xc = loss_fn(1)
    Xc_np = Xc.detach().numpy()
    Xcal = Xc_np * np.array([1.0, -1.0, -1.0])            # camera-aligned axes again (y up, z to camera)
    with torch.no_grad():
        Ecur, _, Tcur = (x.numpy() for x in cur())
    knees = np.abs(Ecur[:, [E_JOINTS.index(4), E_JOINTS.index(5)], 0]).max(1)
    P_al = P.detach().numpy() * 1.0
    # joint positions in camera-aligned axes with translation, for gravity
    T_al = Tcur * np.array([1.0, -1.0, -1.0])
    Pj = P_al + T_al[:, None]
    g, how = estimate_gravity(Pj, knees < math.radians(18))
    cand = {"standing": g.copy()}
    if up_lift is not None:
        gl, spread = unit_mean(up_lift[pres] if pres.any() else up_lift)
        cand["lifter"], cand["lifter_spread"] = gl, spread
        if Wt["grav_lift"] > 0:
            g = Wt["grav_lift"] * gl + (1.0 - min(Wt["grav_lift"], 1.0)) * g
            g /= np.linalg.norm(g)
            how = "lifter" if Wt["grav_lift"] >= 1 else "standing axis + lifter"
    user_up = upright is not None and np.asarray(upright).any()
    if user_up:   # the user's word beats every estimate: ankles -> neck over the marked frames
        ur = np.asarray(upright, bool)[:N]
        g = unit_mean(Pj[ur, 12] - 0.5 * (Pj[ur, 7] + Pj[ur, 8]), 30.0)[0]
        how = "marked upright"
        cand["upright"] = g.copy()
    Rup = rot_to_up(g)
    Xw = Xcal @ Rup.T
    slow2d = slow_in_image(img, vis, scale_px, fps, Rc, f * float(torch.exp(logf.detach())), (W, H)) if Wt["contact_2d"] > 0 else None

    def contacts_of(Xw_):
        c, fl = detect_contacts(Xw_[:, [29, 31, 30, 32]], fps)
        if slow2d is not None:
            c = c | (slow2d & (Xw_[:, [29, 31, 30, 32], 1] - fl < 0.15))
        if contact_edits is not None:
            c = (c | (contact_edits > 0)) & ~(contact_edits < 0)
        return c, fl
    con, floor = contacts_of(Xw)
    if con.any() and not user_up:   # balance: the mass centre over the planted feet, in the camera-aligned frame
        com = body.centre_of_mass(R.detach().numpy(), T_al)
        gc, ncf = com_gravity(com, Xcal[:, [29, 31, 30, 32]], con)
        if gc is not None:
            gc = gc if gc @ g > 0 else -gc
            cand["com"], cand["com_frames"] = gc, ncf
            # sitting or kneeling rests weight elsewhere: only trusted while the mass centre stays well above the feet
            hc = float(np.median(((com - Xcal[:, [29, 31, 30, 32]].mean(1)) @ g)[con.any(1)]))
            cand["com_height"] = hc
            wc = Wt["grav_com"] * min(1.0, ncf / 60.0) * float(np.clip((hc - 0.6) / 0.2, 0.0, 1.0))
            if wc > 0:
                g = g + wc * gc
                g /= np.linalg.norm(g)
                how += " + balance"
                Rup = rot_to_up(g)
                Xw = Xcal @ Rup.T
                con, floor = contacts_of(Xw)
    if contacts and con.any():
        # refine gravity with the floor the planted points touch, then re-detect
        g2, how2 = estimate_gravity(Pj, knees < math.radians(18), (Xcal[:, [29, 31, 30, 32]][con]), Wt["floor_max_deg"])
        if how2 == "floor plane":
            cand["floor"] = g2.copy()
        # the lifter's gravity beats the plane of the feet (dev+bench: 5.5 against 7.5 deg), so it only stands in for the standing axis
        if how2 == "floor plane" and not user_up and not how.startswith("lifter"):
            g, how = g2, how2
            Rup = rot_to_up(g)
            Xw = Xcal @ Rup.T
            con, floor = contacts_of(Xw)
        # camera -> world: camera = aligned * flip, world = aligned @ Rup.T  =>  world = cam * flip @ Rup.T
        Rup_t = torch.tensor(np.diag([1.0, -1.0, -1.0]) @ Rup.T, dtype=dt).T
        con_t = torch.tensor(con, dtype=torch.bool)
        floor_y = float(floor)
        run(2, iters[2], 0.01)
        polish(2, polish_iters)
        with torch.no_grad():
            _, L, R, P, Xc = loss_fn(2)
        Xcal = Xc.detach().numpy() * np.array([1.0, -1.0, -1.0])
        Xw = Xcal @ Rup.T
        con, floor = contacts_of(Xw)

    with torch.no_grad():
        uv = project(Xc).numpy()
    res_px = np.linalg.norm(uv - img, axis=-1)
    reproj_px = {int(k): round(float(np.median(res_px[pres, k])), 1) for k in MARKERS}
    R = R.detach().numpy().copy()
    # pelvis orientation into the gravity frame; travel = pelvis path (x, z), y = lowest foot point above the floor
    R[:, 0] = np.einsum("ij,njk->nik", Rup, R[:, 0])
    with torch.no_grad():
        Tcur = cur()[2].numpy()
    T_al = Tcur * np.array([1.0, -1.0, -1.0])
    pel = T_al @ Rup.T
    lowest = Xw[:, [27, 28, 29, 30, 31, 32], 1].min(1)
    # where tracking flips the whole body, the depth of one camera can run away (metres a frame): faster than any
    # sprint, the travel and the height there are filled in from the frames around them
    from scipy.ndimage import binary_dilation, gaussian_filter1d
    fast = np.r_[0.0, np.linalg.norm(np.diff(pel, axis=0), axis=1)] * fps > 12.0
    lost = binary_dilation(fast, iterations=max(1, int(fps / 2))) if fast.any() else fast
    if lost.any() and not lost.all():
        ok = np.flatnonzero(~lost)
        pel = np.stack([np.interp(np.arange(N), ok, pel[ok, k]) for k in range(3)], 1)
        lowest = np.interp(np.arange(N), ok, lowest[ok])
    air = np.clip(lowest - floor, 0.0, None)
    if Wt["air_soft"] > 0:   # dead zone for contact noise, C1-smooth: a hard cut made the body pop 3 cm at every take-off;
        t = np.clip((air - 0.03) / 0.06, 0.0, 1.0)   # exact again from 9 cm up, so jumps keep their height
        air = air * t * t * (3.0 - 2.0 * t)
    else:
        air[air < 0.03] = 0.0
    if contacts and con.any():   # ramped over half a second so the body settles instead of dropping
        air = air * (1.0 - np.clip(gaussian_filter1d(long_air(con.any(1), fps).astype(float), fps / 6.0) * 1.5, 0.0, 1.0))
    root = np.stack([pel[:, 0] - pel[0, 0], air, pel[:, 2] - pel[0, 2]], 1)
    if Wt["lock_travel"] > 0 and con.any():
        from .retarget import locked_travel, planted_lr
        from .body import Body
        bsolve = Body(beta.detach().numpy().copy()) if shape_on else body
        from scipy.ndimage import gaussian_filter1d
        lk = locked_travel(R, bsolve, planted_lr(con), root[:, [0, 2]], blend=3)
        # the planted feet set the step-to-step motion; the path fitted to the video sets where the body is over about
        # a second (stride length from the solved legs alone drifts where their depth is uncertain)
        sig = Wt["lock_travel_s"] * fps
        root[:, [0, 2]] = lk + gaussian_filter1d(root[:, [0, 2]] - lk, sig, axis=0, mode="nearest") if sig > 0 else lk
        if Wt["travel_smooth"] > 0:   # the step-to-step re-planting leaves small speed jumps
            root[:, [0, 2]] = gaussian_filter1d(root[:, [0, 2]], Wt["travel_smooth"], axis=0, mode="nearest")
    tilt = math.degrees(math.acos(float(np.clip(g @ np.array([0.0, 1.0, 0.0]), -1, 1))))
    from .body import Body
    body_out = Body(beta.detach().numpy().copy()) if shape_on else None
    return dict(R=R, root=root, contacts=con, gravity=g, gravity_from=how, gravity_candidates=cand, Rup=Rup, floor=float(floor), camera_tilt_deg=tilt, focal=f * float(torch.exp(logf.detach())),
                reproj_px=reproj_px, reproj_frame_px=np.nan_to_num(np.nanmedian(np.where(wv > 0.3, res_px, np.nan)[:, sorted(MARKERS)], axis=1), nan=-1.0),
                T=Tcur.copy(), losses={k: float(v) for k, v in L.items()}, body=body_out, lifted=lifted,
                cam_rot=Rc)
