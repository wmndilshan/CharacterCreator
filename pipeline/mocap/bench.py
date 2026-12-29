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


def ground_y(V: np.ndarray) -> float:
    return float(V[:, 1].min())


def render_case(clip: dict, cam_name: str, out_dir: Path) -> dict:
    """renders the clip from one camera to video.mp4, tracks it, saves gt.npz + landmarks.npz"""
    b = mean_body()
    R, root, fps = clip["R"], clip["root"], clip["fps"]
    az, pitch, dist = CAMERAS[cam_name]
    out_dir.mkdir(parents=True, exist_ok=True)
    V0 = b.skin(R[:1], root[:1])[0]
    floor = ground_y(V0)
    # the camera frames the middle of the path, looking at chest height
    _, P = b.fk(R, root)
    mid = P[:, 0].mean(0)
    cam = Camera.orbit(az, pitch, dist, (mid[0], mid[1] + 0.05, mid[2]), FOCAL, *SIZE)
    bg = background(cam, floor)
    frames, roots = [], []
    for f in range(len(R)):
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
                        size=np.asarray(SIZE))
    return dict(case=out_dir.name, frames=len(R), tracked=float(tr["present"].mean()))


MODELS = {"full": None, "heavy": OUTPUT / "models" / "pose_landmarker_heavy.task"}


def load_case(d: Path, model: str = "full"):
    gt = dict(np.load(d / "gt.npz"))
    return gt, track.load(d / ("landmarks.npz" if model == "full" else f"landmarks_{model}.npz"))


def solve(name: str, tr: dict, body=None):
    """-> (R [N,24,3,3], root [N,3]) in the solver's world (gravity up, heading free)"""
    if name == "old":
        from video_to_motion_graph import retarget_mp33_to_smpl24
        pose72, root, _ = retarget_mp33_to_smpl24(tr["world"], tr["vis"], float(tr["fps"]))
        return aa_to_mat(pose72.astype(np.float64)), root.astype(np.float64)
    from .solve import solve_take
    res = solve_take(tr, body=body)
    return res["R"], res["root"]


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


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["make", "eval", "retrack"])
    ap.add_argument("--model", default="full", choices=list(MODELS))
    ap.add_argument("--out", default=str(BENCH))
    ap.add_argument("--solver", default="new")
    ap.add_argument("--cases", default="", help="comma list of case names (default all)")
    ap.add_argument("--videos", action="store_true")
    a = ap.parse_args()
    out = Path(a.out)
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
    for d in sorted(p for p in out.iterdir() if (p / "gt.npz").exists()):
        if want and d.name not in want:
            continue
        gt, tr = load_case(d, a.model)
        t = time.time()
        R, root = solve(a.solver, tr)
        dt = time.time() - t
        m = metrics.against_truth(gt["R"], gt["root"], R, root, float(gt["fps"]))
        m.update(case=d.name, solver=a.solver, solve_s=round(dt, 2), tracked=round(float(tr["present"].mean()), 3))
        rows.append(m)
        print(json.dumps(m), flush=True)
        if a.videos:
            comparison_video(d / f"compare_{a.solver}.mp4", d, gt, {"truth": (gt["R"], gt["root"]), a.solver: (R, root)}, float(gt["fps"]))
    (out / f"results_{a.solver}_{a.model}.json").write_text(json.dumps(rows, indent=1))
    keys = [k for k in rows[0] if isinstance(rows[0][k], float)] if rows else []
    print("mean", json.dumps({k: round(float(np.mean([r[k] for r in rows])), 3) for k in keys}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
