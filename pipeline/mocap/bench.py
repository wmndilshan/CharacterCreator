"""Synthetic ground-truth benchmark: the SMPL body performs known motion (the CMU walk, the dance clip), it is rendered from
several cameras (including pitched ones), MediaPipe tracks the renders, and a solver's result is compared with the
known pose (metrics.py).

    python -m mocap.bench make  [--out artifacts/mocap_bench]     render + track every clip x camera (minutes)
    python -m mocap.bench eval  [--solver old|new] [--videos]      solve every case, print and save the metrics
"""
from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path

import cv2
import numpy as np
from scipy.spatial.transform import Rotation

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from cc_paths import OUTPUT, asset  # noqa: E402

from . import metrics, track  # noqa: E402
from .body import aa_to_mat, mean_body  # noqa: E402
from .render import Camera, VideoOut, background, draw_mesh, draw_skeleton, label  # noqa: E402

BENCH = OUTPUT / "mocap_bench"
CAMERAS = {   # azimuth (0 = in front of the walker's start), pitch (down > 0), distance
    "front": (15.0, 4.0, 4.2),
    "side": (90.0, 2.0, 4.6),
    "back34": (150.0, 6.0, 4.2),
    "high": (35.0, 32.0, 4.4),
    "phone_low": (-30.0, -6.0, 3.6),
}
SIZE, FOCAL = (720, 960), 1050.0
# Phase 3 cases: CMU subjects the lifter never sees (every 9th subject is held out), each performed by a body of its own
# shape (not the mean body the solver assumes), from three cameras; two also from a camera that pans to follow them.
CMU_BENCH = OUTPUT / "datasets" / "cmu_bench"
P3_CLIPS = {   # name: (CMU take, first frame, frames, shape seed)
    "run": ("09_01", 0, 37, 1), "turn": ("36_02", 0, 240, 2), "jumpkick": ("90_05", 0, 129, 3), "chicken": ("18_15", 0, 210, 4),
    "russian": ("90_30", 0, 210, 5), "sit": ("18_12", 0, 240, 6), "cartwheel": ("90_02", 0, 180, 7),
}
P3_CAMERAS = {"front": (15.0, 5.0, 4.6), "side": (90.0, 3.0, 4.8), "three": (40.0, 20.0, 4.8)}
P3_PAN = {"run", "turn"}
# Phase 4. TEST: held-out subjects again, motions no earlier phase used (floor work, crawling, kicks, spins, falls, a
# moonwalk whose feet slide on purpose), never used for tuning. DEV: training subjects only, for tuning and checks.
CMU_SMPL = OUTPUT / "datasets" / "cmu_smpl"
P4_TEST = {   # name: (CMU take, cameras)
    "breakdance": ("90_28", ("front", "three")), "bear": ("54_02", ("three", "low")), "roundhouse": ("135_07", ("front", "handheld")),
    "spin": ("144_15", ("back", "three")), "lunges": ("144_11", ("low", "front")), "scramble": ("18_13", ("far", "handheld")),
    "hop": ("36_37", ("front", "back")), "moonwalk": ("90_32", ("three", "front")), "handspring": ("90_11", ("front", "far")),
    "fall": ("90_16", ("three", "handheld")), "teapot": ("27_03", ("handheld", "low")),
}
P4_DEV = {
    "pirouette": ("05_06", ("front", "handheld")), "jete": ("05_17", ("three", "back")), "stool": ("13_01", ("front", "three")),
    "jacks": ("13_29", ("low", "handheld")), "runturn": ("16_43", ("three", "far")), "jump": ("16_05", ("front", "back")),
    "crawl": ("28_11", ("three", "front")), "cartwheel": ("49_06", ("front", "low")), "hop1": ("49_03", ("handheld", "three")),
    "whirl": ("55_01", ("back", "front")), "salsa": ("60_01", ("three", "handheld")), "kick": ("10_01", ("front", "far")),
}
P4_CAMERAS = {"front": (15.0, 5.0, 4.6), "three": (40.0, 20.0, 4.8), "back": (160.0, 8.0, 4.6), "low": (-35.0, -5.0, 3.8),
              "far": (60.0, 6.0, 8.5), "handheld": (25.0, 8.0, 4.0)}


def heading_fix(R: np.ndarray) -> np.ndarray:
    """turn a clip so its average facing is +Z (what MotionPlayer::loadMocapWithRoot does)"""
    fw = R[:, 0] @ np.array([0.0, 0.0, 1.0])
    yaw = np.arctan2(fw[:, 0].sum(), fw[:, 2].sum())
    fix = Rotation.from_euler("y", -yaw).as_matrix()
    R = R.copy()
    R[:, 0] = fix @ R[:, 0]
    return R


def contact_root(R: np.ndarray, fps: float) -> np.ndarray:
    """root travel that keeps the lower foot planted (x, z) and the lowest point on the floor (y)"""
    b = mean_body()
    _, P = b.fk(R)
    feet = P[:, [7, 8, 10, 11]]
    root = np.zeros((len(R), 3))
    for f in range(1, len(R)):
        lo = int(np.argmin(feet[f - 1, :, 1]))      # the planted foot point drives the body
        d = feet[f, lo] - feet[f - 1, lo]
        root[f, [0, 2]] = root[f - 1, [0, 2]] - d[[0, 2]]
    return root


def gt_clips() -> dict:
    out = {}
    walk = np.fromfile(asset("body/cmu_walk_f32.bin"), "<f4").reshape(-1, 72).astype(np.float64)
    R = heading_fix(aa_to_mat(walk))
    out["walk"] = dict(R=R, root=contact_root(R, 30.0), fps=30.0)
    dance = np.fromfile(asset("body/motion_dance_mp_f32.bin"), "<f4").reshape(-1, 72).astype(np.float64)
    droot = np.fromfile(asset("body/motion_dance_mp_root_f32.bin"), "<f4").reshape(-1, 3).astype(np.float64)
    R = heading_fix(aa_to_mat(dance))
    out["dance"] = dict(R=R, root=droot * np.array([1.0, 1.0, 1.0]), fps=30.0)
    return out


def cmu_clip(f: Path, a: int | None, n: int, seed: int) -> dict:
    """a converted CMU take performed by a random body (shape from seed); a=None: the most active n frames"""
    from .body import Body
    z = np.load(f)
    pose, root = z["pose72"].astype(np.float64), z["root"].astype(np.float64)
    if a is None:
        a = 0
        if len(pose) > n:   # joint speed relative to the pelvis, summed over each window
            _, P = mean_body().fk(aa_to_mat(pose))
            sp = np.r_[0.0, np.linalg.norm(np.diff(P - P[:, :1], axis=0), axis=-1).sum(1) + np.linalg.norm(np.diff(root, axis=0), axis=1)]
            a = int(np.argmax(np.convolve(sp, np.ones(n), "valid")))
    R = aa_to_mat(pose[a:a + n])
    root = root[a:a + n].copy()
    root[:, [0, 2]] -= root[0, [0, 2]]
    betas = np.random.default_rng(seed).normal(0, 1.2, 10).clip(-2.5, 2.5)
    b = Body(betas)
    # CMU hip height -> this body's pelvis offset above its own rest pelvis height (feet on the floor at rest)
    rest_h = -b.v_rest[:, 1].min() + b.J[0, 1]
    root[:, 1] = root[:, 1] * (b.leg_length / mean_body().leg_length) - rest_h
    return dict(R=R, root=root, fps=30.0, betas=betas, take=f.stem)


def p3_clips() -> dict:
    out = {}
    for name, (take, a, n, seed) in P3_CLIPS.items():
        f = CMU_BENCH / f"{take}.npz"
        if f.is_file():
            out[name] = cmu_clip(f, a, n, seed)
    return out


def p4_clips(which: dict, seed0: int) -> dict:
    return {name: cmu_clip(CMU_SMPL / f"{take}.npz", None, 210, seed0 + i) for i, (name, (take, _)) in enumerate(which.items())}


def ground_y(V: np.ndarray) -> float:
    return float(V[:, 1].min())


def render_case(clip: dict, cam_name: str, out_dir: Path, cams: dict | None = None, pan: bool = False, shake: float = 0.0) -> dict:
    """renders the clip from one camera to video.mp4, tracks it, saves gt.npz + landmarks.npz. pan: the camera stays
    where it is but turns to follow the body (a tripod pan); shake: and wobbles like a hand-held phone (degrees)"""
    from .body import Body
    b = Body(clip["betas"]) if "betas" in clip else mean_body()
    R, root, fps = clip["R"], clip["root"], clip["fps"]
    az, pitch, dist = (cams or CAMERAS)[cam_name]
    out_dir.mkdir(parents=True, exist_ok=True)
    V0 = b.skin(R[:1], root[:1])[0]
    floor = ground_y(V0)
    # the camera frames the middle of the path, looking at chest height
    _, P = b.fk(R, root)
    mid = P[:, 0].mean(0)
    cam = Camera.orbit(az, pitch, dist, (mid[0], mid[1] + 0.05, mid[2]), FOCAL, *SIZE)
    if pan:   # closer, and aimed at the body's smoothed path each frame
        cam = Camera.orbit(az, pitch, dist * 0.8, (P[0, 0, 0], mid[1] + 0.05, P[0, 0, 2]), FOCAL, *SIZE)
        k = np.ones(9) / 9
        path = np.stack([np.convolve(np.pad(P[:, 0, i], 4, mode="edge"), k, "valid") for i in range(3)], 1)
        C0 = cam.C.copy()
        if shake > 0:   # smooth hand wobble: aim (m at the target) and a few cm of camera bob, sums of slow sines
            rs = np.random.default_rng(len(R))
            t = np.arange(len(R)) / fps
            wob = lambda amp: sum(amp * rs.uniform(0.3, 1) * np.sin(2 * np.pi * rs.uniform(0.2, 1.5) * t + rs.uniform(0, 6.3)) for _ in range(3))  # noqa: E731
            aim = np.stack([wob(np.radians(shake) * dist), wob(np.radians(shake) * dist), wob(np.radians(shake) * dist)], 1)
            bob = np.stack([wob(0.015), wob(0.02), wob(0.015)], 1)
    cam_Rs = []
    frames, roots = [], []
    for f in range(len(R)):
        if pan:
            tgt = np.array([path[f, 0], mid[1] + 0.05, path[f, 2]])
            cam = Camera.look_at(C0 + (bob[f] if shake > 0 else 0.0), tgt + (aim[f] if shake > 0 else 0.0), FOCAL, *SIZE)
        bg = background(cam, floor)
        cam_Rs.append(cam.R)
        V = b.skin(R[f:f + 1], root[f:f + 1])[0]
        lift = floor - ground_y(V)          # ground lock: the lowest point stays on the floor (jumps keep root y)
        rt = root[f] + np.array([0.0, max(lift, 0.0) if clip.get("lock", True) else 0.0, 0.0])
        V[:, 1] += rt[1] - root[f, 1]
        roots.append(rt)
        frames.append(draw_mesh(bg.copy(), cam, V, b.faces))
    vo = VideoOut(out_dir / "video.mp4", fps)
    for im in frames:
        vo.write(im)
    vo.close()
    tr = track.track_frames(frames, fps)
    track.save(out_dir / "landmarks.npz", tr)
    np.savez_compressed(out_dir / "gt.npz", R=R, root=np.asarray(roots), fps=fps, cam_R=cam.R, cam_C=cam.C, f=cam.f,
                        size=np.asarray(SIZE), cam_Rs=np.asarray(cam_Rs), betas=clip.get("betas", np.zeros(10)))
    return dict(case=out_dir.name, frames=len(R), tracked=float(tr["present"].mean()))


MODELS = {"full": None, "heavy": OUTPUT / "models" / "pose_landmarker_heavy.task"}


def load_case(d: Path, model: str = "full"):
    gt = dict(np.load(d / "gt.npz"))
    return gt, track.load(d / ("landmarks.npz" if model == "full" else f"landmarks_{model}.npz"))


P3W = {"lifter_v2": 0.0, "grav_lift": 0.0, "grav_com": 0.0, "lifter_torso": 0.0, "travel_smooth": 0.0,
       "air_soft": 0.0, "use_lifter": 0.5, "floor_max_deg": 10.0}   # the Phase 3 values of everything Phase 4 changed
SOLVERS = {   # name: solve_take keyword arguments
    "p2": dict(weights={**P3W, "use_lifter": 0.0, "shape": 0.0, "contact_2d": 0.0, "lock_travel": 0.0, "camera_motion": 0.0,
                        "floor_max_deg": 20.0}),
    "p3": dict(weights=P3W),   # Phase 3 as committed, whatever the defaults become
    "new": dict(),
    "nolift": dict(weights={"use_lifter": 0.0}),             # Phase 3 without the learned 3D
    "lift1": dict(weights={"use_lifter": 1.0}),              # the learned 3D only
    "lift5": dict(weights={"use_lifter": 0.5}),              # learned and MediaPipe 3D blended
    "lift5t": dict(weights={"use_lifter": 0.5, "lifter_abs": 0.0}),
    "shape": dict(weights={"shape": 0.05}),                   # also estimate the performer's build
}


def solve(name: str, tr: dict, body=None, extra: dict | None = None, full: bool = False):
    """-> (R [N,24,3,3], root [N,3], body it was solved on or None for the mean) in the solver's world; extra: more
    solver weights on top of the named solver's; full: also the solver's whole result dict"""
    if name == "old":
        from video_to_motion_graph import retarget_mp33_to_smpl24
        pose72, root, _ = retarget_mp33_to_smpl24(tr["world"], tr["vis"], float(tr["fps"]))
        return aa_to_mat(pose72.astype(np.float64)), root.astype(np.float64), None
    from .solve import solve_take
    kw = dict(SOLVERS.get(name, {}))
    if extra:
        kw["weights"] = dict(kw.get("weights", {}), **extra)
    res = solve_take(tr, body=body, **kw)
    out = (res["R"], res["root"], res.get("body"))
    return out + (res,) if full else out


GROUPS = {"dev": lambda n: n.startswith("p4dev_"), "test": lambda n: n.startswith("p4test_"),
          "bench": lambda n: not n.startswith("p4")}


def true_up(gt: dict) -> np.ndarray:
    """world up in the solver's camera-aligned frame of the first frame (x right, y up, z towards the camera)"""
    Rc = gt["cam_Rs"][0] if "cam_Rs" in gt and len(gt["cam_Rs"]) else gt["cam_R"]
    return (Rc @ np.array([0.0, 1.0, 0.0])) * np.array([1.0, -1.0, -1.0])


def tilt_term(R_gt, R, body_gt) -> float:
    """MPJPE (mm) left after the best single rotation of the whole take: what a perfect "up" would remove is
    mpjpe - this"""
    b = mean_body()
    n = min(len(R_gt), len(R))
    _, Pg = body_gt.fk(R_gt[:n])
    _, Pr = b.fk(R[:n])
    A, B = Pg.reshape(-1, 3), Pr.reshape(-1, 3)
    U, _, Vt = np.linalg.svd(B.T @ A)
    Q = U @ np.diag([1, 1, np.sign(np.linalg.det(U @ Vt))]) @ Vt
    return float(np.linalg.norm(Pr @ Q - Pg, axis=-1).mean() * 1000)


def comparison_video(path: Path, d: Path, gt: dict, sols: dict, fps: float) -> None:
    """source render | each solver's character, from the source camera and from the side"""
    b = mean_body()
    cap = cv2.VideoCapture(str(d / "video.mp4"))
    vo = VideoOut(path, fps)
    W, H = 360, 480
    cams = [Camera.orbit(0, 8, 4.0, (0, 0.0, 0), 560, W, H), Camera.orbit(90, 8, 4.0, (0, 0.0, 0), 560, W, H)]
    for f in range(len(gt["R"])):
        ok, src = cap.read()
        if not ok:
            break
        row = [label(cv2.resize(src, (W, H)), "video (ground truth)")]
        for name, (R, root) in sols.items():
            centre = np.array([root[f, 0], 0.0, root[f, 2]])
            V = b.skin(R[f:f + 1], root[f:f + 1] - centre)[0]
            V[:, 1] -= V[:, 1].min() + 0.9
            for k, cam in enumerate(cams):
                img = draw_mesh(background(cam, -0.9), cam, V, b.faces, colour=(150, 170, 205) if name == "truth" else (190, 165, 140))
                row.append(label(img, f"{name} ({'front' if k == 0 else 'side'})"))
        vo.write(cv2.hconcat(row))
    vo.close()


def compare3(d: Path, solvers=("p2", "new"), names=("Phase 2", "Phase 3")) -> Path:
    """original video | a grid of truth and each solver (columns) from the front, side and three-quarter (rows), each on
    its own body (the truth on the performer's, Phase 3 on the one it estimated). Solves are cached in solved_<s>.npz."""
    from .body import Body
    gt, tr = load_case(d)
    fps = float(gt["fps"])
    bgt = Body(gt["betas"]) if "betas" in gt and np.any(gt["betas"]) else mean_body()
    cols = [("truth", gt["R"], gt["root"], bgt)]
    for s, nm in zip(solvers, names):
        f = d / f"solved_{s}.npz"
        if f.is_file():
            z = np.load(f)
            R, root, b = z["R"], z["root"], (Body(z["betas"]) if np.any(z["betas"]) else mean_body())
        else:
            R, root, b = solve(s, tr)
            b = b or mean_body()
            np.savez_compressed(f, R=R, root=root, betas=b.betas)
        # one camera sees no absolute heading: turn the solve to face the truth's mean heading, as the metrics do
        hd = lambda Rr: np.arctan2(*Rr[:, 0][:, [0, 2], 2].mean(0))   # noqa: E731
        Y = Rotation.from_euler("y", hd(gt["R"]) - hd(R)).as_matrix()
        R = R.copy()
        R[:, 0] = np.einsum("ij,njk->nik", Y, R[:, 0])
        root = root @ Y.T
        cols.append((nm, R, root, b))
    W, H = 240, 320
    views = [("front", 0), ("side", 90), ("3/4", 45)]
    cams = [Camera.orbit(az, 8, 4.0, (0, 0.0, 0), 380, W, H) for _, az in views]
    out = d / f"compare_{names[-1].replace(' ', '').lower()}.mp4"   # compare_phase3.mp4, compare_phase4.mp4
    cap = cv2.VideoCapture(str(d / "video.mp4"))
    vo = VideoOut(out, fps)
    n = min(len(c[1]) for c in cols)
    for fr in range(n):
        ok, src = cap.read()
        if not ok:
            break
        grid = []
        for k, (vn, _) in enumerate(views):
            row = []
            for ci, (nm, R, root, b) in enumerate(cols):
                centre = np.array([root[fr, 0], 0.0, root[fr, 2]])   # follow the body; travel shows against the floor
                V = b.skin(R[fr:fr + 1], root[fr:fr + 1] - centre)[0]
                V[:, 1] -= V[:, 1].min() + 0.9
                bg = background(cams[k], -0.9)
                img = draw_mesh(bg, cams[k], V, b.faces, colour=(150, 170, 205) if ci == 0 else (190, 165, 140))
                row.append(label(img, f"{nm} ({vn})"))
            grid.append(cv2.hconcat(row))
        g = cv2.vconcat(grid)
        sh = g.shape[0]
        vid = cv2.resize(src, (int(src.shape[1] * sh / src.shape[0]), sh))
        vo.write(cv2.hconcat([label(vid, "original video"), g]))
    vo.close()
    return out


def proportions_video(d: Path, solver: str = "new") -> Path:
    """the solved take on three differently built characters (travel re-locked to each one's feet)"""
    from .body import Body
    from .retarget import retarget_root
    gt, tr = load_case(d)
    fps = float(gt["fps"])
    z = np.load(d / f"solved_{solver}.npz")
    R, root = z["R"], z["root"]
    src = Body(z["betas"]) if np.any(z["betas"]) else mean_body()
    from .metrics import foot_contacts
    con = foot_contacts(src.fk(R, root)[1], fps)[:, [0, 2, 1, 3]]
    bodies = [src, Body(np.r_[2.0, -2.0, 2.0, 0, 0, 0, 0, 0, 0, 0]), Body(np.r_[-2.5, 2.5, -1.0, 0, 0, 0, 0, 0, 0, 0])]
    bodies = [(f"{'as solved: ' if i == 0 else ''}{np.ptp(b.v_rest[:, 1]):.2f} m, legs {b.leg_length:.2f} m", b) for i, b in enumerate(bodies)]
    roots = [retarget_root(R, root, con, src, b) for _, b in bodies]
    W, H = 360, 480
    cam = Camera.orbit(35, 8, 5.5, (0, 0.0, 0), 460, W, H)
    out = d / "proportions.mp4"
    vo = VideoOut(out, fps)
    c0 = np.array([roots[0][:, 0].mean(), 0.0, roots[0][:, 2].mean()])
    floors = [b.skin(R[:1], rt[:1])[0][:, 1].min() for (_, b), rt in zip(bodies, roots)]   # each stands on the floor at the start
    for fr in range(len(R)):
        row = []
        for (nm, b), rt, fl in zip(bodies, roots, floors):
            V = b.skin(R[fr:fr + 1], rt[fr:fr + 1] - c0)[0]
            V[:, 1] -= fl + 0.9
            row.append(label(draw_mesh(background(cam, -0.9), cam, V, b.faces), nm))
        vo.write(cv2.hconcat(row))
    vo.close()
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["make", "make3", "make4", "eval", "retrack", "videos", "rescore"])
    ap.add_argument("--model", default="full", choices=list(MODELS))
    ap.add_argument("--out", default=str(BENCH))
    ap.add_argument("--solver", default="new")
    ap.add_argument("--cases", default="", help="comma list of case names (default all)")
    ap.add_argument("--videos", action="store_true")
    ap.add_argument("--weights", default="", help="JSON solver weights on top of --solver's")
    ap.add_argument("--group", default="", help="dev | bench | test (comma list); default every case")
    ap.add_argument("--tag", default="", help="name for the results file (default the solver's)")
    ap.add_argument("--save", action="store_true", help="keep each solve as solved_<tag>.npz")
    a = ap.parse_args()
    out = Path(a.out)
    if a.cmd == "make3":
        for cname, clip in p3_clips().items():
            for cam in list(P3_CAMERAS) + (["pan"] if cname in P3_PAN else []):
                t = time.time()
                r = render_case(clip, "side" if cam == "pan" else cam, out / f"p3_{cname}_{cam}", P3_CAMERAS, pan=cam == "pan")
                print(json.dumps(r), f"{time.time() - t:.0f}s", flush=True)
        return 0
    if a.cmd == "make4":   # p4test_* and p4dev_* cases
        want = set(filter(None, a.cases.split(",")))
        for prefix, which, seed0 in (("p4test", P4_TEST, 100), ("p4dev", P4_DEV, 200)):
            for cname, clip in p4_clips(which, seed0).items():
                for cam in which[cname][1]:
                    d = out / f"{prefix}_{cname}_{cam}"
                    if (want and d.name not in want) or (d / "gt.npz").exists():
                        continue
                    t = time.time()
                    r = render_case(clip, cam, d, P4_CAMERAS, pan=cam == "handheld", shake=1.5 if cam == "handheld" else 0.0)
                    print(json.dumps(r), f"{time.time() - t:.0f}s", flush=True)
        return 0
    if a.cmd == "rescore":   # metrics again from saved solves (solved_<tag>.npz), e.g. after a metric was added
        from .body import Body
        tag = a.tag or a.solver
        old = {r["case"]: r for r in json.loads((out / f"results_{tag}_{a.model}.json").read_text())}
        rows = []
        for d in sorted(p for p in out.iterdir() if (p / f"solved_{tag}.npz").exists() and p.name in old):
            gt = dict(np.load(d / "gt.npz"))
            z = np.load(d / f"solved_{tag}.npz")
            bgt = Body(gt["betas"]) if "betas" in gt and np.any(gt["betas"]) else None
            body = Body(z["betas"]) if np.any(z["betas"]) else None
            m = metrics.against_truth(gt["R"], gt["root"], z["R"], z["root"], float(gt["fps"]), bgt, body)
            rows.append(dict(old[d.name], **m))
        (out / f"results_{tag}_{a.model}.json").write_text(json.dumps(rows, indent=1))
        print(len(rows), "rescored")
        return 0
    if a.cmd == "videos":   # original | Phase 3 | Phase 4 from three sides (solves cached by eval --save), other proportions
        for c in filter(None, a.cases.split(",")):
            print(compare3(out / c, ("p3", a.solver), ("Phase 3", "Phase 4")), proportions_video(out / c, a.solver), flush=True)
        return 0
    if a.cmd == "make":
        for cname, clip in gt_clips().items():
            for cam in CAMERAS:
                t = time.time()
                r = render_case(clip, cam, out / f"{cname}_{cam}")
                print(json.dumps(r), f"{time.time() - t:.0f}s", flush=True)
        return 0
    want = set(filter(None, a.cases.split(",")))
    if a.cmd == "retrack":
        for d in sorted(p for p in out.iterdir() if (p / "gt.npz").exists()):
            if want and d.name not in want:
                continue
            t = time.time()
            tr = track.track_frames(track.video_frames(d / "video.mp4"), float(np.load(d / "gt.npz")["fps"]), MODELS[a.model])
            track.save(d / f"landmarks_{a.model}.npz", tr)
            print(d.name, a.model, f"{time.time() - t:.0f}s", flush=True)
        return 0
    rows = []
    extra = json.loads(a.weights) if a.weights else None
    groups = [g for g in a.group.split(",") if g]
    tag = a.tag or a.solver
    for d in sorted(p for p in out.iterdir() if (p / "gt.npz").exists()):
        if want and d.name not in want:
            continue
        if groups and not any(GROUPS[g](d.name) for g in groups):
            continue
        gt, tr = load_case(d, a.model)
        t = time.time()
        R, root, body, res = solve(a.solver, tr, extra=extra, full=True)
        dt = time.time() - t
        from .body import Body
        bgt = Body(gt["betas"]) if "betas" in gt and np.any(gt["betas"]) else None
        m = metrics.against_truth(gt["R"], gt["root"], R, root, float(gt["fps"]), bgt, body)
        m["tilt_free_mm"] = round(tilt_term(gt["R"], R, bgt or mean_body()), 1)
        up = true_up(gt)
        ang = lambda v: round(float(np.degrees(np.arccos(np.clip(np.dot(v, up) / np.linalg.norm(v), -1, 1)))), 2)  # noqa: E731
        m["up_err_deg"] = ang(res["gravity"])
        for k, v in res.get("gravity_candidates", {}).items():
            m[f"up_{k}"] = ang(v) if np.ndim(v) == 1 else round(float(v), 2)
        # the vectors themselves (camera-aligned axes), to try other blends offline
        m["vecs"] = {"true": up.tolist(), "final": np.asarray(res["gravity"]).tolist(),
                     **{k: np.asarray(v).tolist() for k, v in res.get("gravity_candidates", {}).items() if np.ndim(v) == 1}}
        m.update(case=d.name, group=next((g for g in GROUPS if GROUPS[g](d.name)), ""), solver=tag, gravity_from=res["gravity_from"],
                 solve_s=round(dt, 2), tracked=round(float(tr["present"].mean()), 3))
        rows.append(m)
        print(json.dumps(m), flush=True)
        if a.save:
            np.savez_compressed(d / f"solved_{tag}.npz", R=R, root=root, betas=(body.betas if body is not None else np.zeros(10)),
                                contacts=res["contacts"])
        if a.videos:
            comparison_video(d / f"compare_{a.solver}.mp4", d, gt, {"truth": (gt["R"], gt["root"]), a.solver: (R, root)}, float(gt["fps"]))
            np.savez_compressed(d / f"solved_{a.solver}.npz", R=R, root=root, betas=(body.betas if body is not None else np.zeros(10)))
    (out / f"results_{tag}_{a.model}.json").write_text(json.dumps(rows, indent=1))
    keys = sorted({k for r in rows for k in r if isinstance(r[k], float)})
    for g in [None] + sorted({r["group"] for r in rows}):
        sel = [r for r in rows if g is None or r["group"] == g]
        print("mean" if g is None else f"mean[{g}]", len(sel), json.dumps({k: round(float(np.mean([r[k] for r in sel if k in r])), 3) for k in keys if any(k in r for r in sel)}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
