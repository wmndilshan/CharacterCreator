#!/usr/bin/env python3
"""Video -> animation take for the timeline (the Video tab of the Animation workspace).

The workflow follows RGB MoCap (toyxyz_RGBMocap): open or drop a video, trim it, track it, review the video with the
tracked bones drawn over it next to the 3D character, correct, then use the motion. Tracking is MediaPipe
PoseLandmarker on the CPU (mocap/track.py); the motion is solved for the whole take at once (mocap/solve.py): 2D image
fit through an estimated camera, gravity, anatomical joint limits, smoothing and foot contacts.

Writes into <out-dir>/<name>/:
  <name>_f32.bin        float32 [frames, 72] SMPL axis-angle (BodyMotion.hpp conventions), upright
  <name>_root_f32.bin   float32 [frames, 3] travel (x, z, from the start) and airborne height (y)
  landmarks.npz         the tracked landmarks, so a take can be solved again with other settings without re-tracking
  frames/f_00000.jpg    preview frames with the tracked skeleton
  progress.json         stage and progress while it runs
  take.json             fps, frames, trim, quality measures, foot contacts, settings, file names
Prints the take.json content on stdout. --resolve solves an existing take again from its landmarks.
"""
from __future__ import annotations

import argparse
import json
import re
import shutil
import sys
import time
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cc_paths import POSE_LANDMARKER, ROOT  # noqa: E402

# MediaPipe Pose 33 bones drawn on the preview (torso, arms, legs, feet)
BONES = [(11, 12), (11, 23), (12, 24), (23, 24), (11, 13), (13, 15), (12, 14), (14, 16),
         (23, 25), (25, 27), (24, 26), (26, 28), (27, 29), (29, 31), (27, 31), (28, 30), (30, 32), (28, 32), (0, 11), (0, 12)]
LEFT = {11, 13, 15, 23, 25, 27, 29, 31}


def safe_name(s: str) -> str:
    s = re.sub(r"[^A-Za-z0-9_-]+", "_", s).strip("_")
    return s[:48] or "take"


def draw_skeleton(img: np.ndarray, lms) -> None:
    h, w = img.shape[:2]
    pts = [(int(p.x * w), int(p.y * h), getattr(p, "visibility", 1.0)) for p in lms]
    for a, b in BONES:
        if pts[a][2] < 0.3 or pts[b][2] < 0.3:
            continue
        col = (60, 200, 255) if a in LEFT and b in LEFT else (90, 220, 120) if a not in LEFT and b not in LEFT else (235, 235, 235)
        cv2.line(img, pts[a][:2], pts[b][:2], col, 2, cv2.LINE_AA)
    for i, (x, y, v) in enumerate(pts):
        if v >= 0.3 and i not in range(1, 11):
            cv2.circle(img, (x, y), 3, (255, 255, 255), -1, cv2.LINE_AA)


def intervals(flags: np.ndarray, fps: float) -> list:
    out, s = [], None
    for i, c in enumerate(list(flags) + [False]):
        if c and s is None:
            s = i
        elif not c and s is not None:
            out.append([round(s / fps, 3), round(i / fps, 3)])
            s = None
    return out


def swap_in(new: Path, final: Path) -> None:
    """new replaces final; retried because the editor reads progress.json in final while it waits"""
    old = final.with_name(f".{final.name}.old")
    shutil.rmtree(old, ignore_errors=True)
    for attempt in range(50):
        try:
            if final.exists():
                final.rename(old)
            new.rename(final)
            break
        except PermissionError:
            if attempt == 49:
                raise
            time.sleep(0.1)
    shutil.rmtree(old, ignore_errors=True)


class Progress:
    def __init__(self, path: Path):
        self.path, self.last = path, 0.0

    def __call__(self, stage: str, frac: float, force: bool = False) -> None:
        now = time.time()
        if force or now - self.last > 0.25:
            self.last = now
            tmp = self.path.with_suffix(".tmp")
            tmp.write_text(json.dumps({"stage": stage, "progress": round(float(frac), 3)}))
            for _ in range(5 if force else 1):   # the editor may be reading it (Windows refuses the replace): skip, never fail the job
                try:
                    tmp.replace(self.path)
                    break
                except PermissionError:
                    time.sleep(0.05)


def leg_frac(b) -> float:
    """hip-knee-ankle over that plus pelvis-to-head: the leg proportion, unit-free (the editor scales travel by it)"""
    L = lambda js: sum(float(np.linalg.norm(b.offsets[j])) for j in js)  # noqa: E731
    leg = L([4, 7])
    return leg / (leg + L([3, 6, 9, 12, 15]))


def solve_and_write(out: Path, name: str, tr: dict, take: dict, opts: dict, progress) -> dict:
    from mocap import metrics
    from mocap.body import mat_to_aa, mean_body
    from mocap.solve import solve_take
    progress("solving", 0.0, True)
    t = time.time()
    w = {}
    if opts.get("smooth", 1.0) != 1.0:
        for k in ("smooth_rot", "smooth_root"):
            w[k] = {"smooth_rot": 6000.0, "smooth_root": 3000.0}[k] * float(opts["smooth"])
    if opts.get("lock", 1.0) != 1.0:
        w["slide"] = 40.0 * float(opts["lock"])
    from mocap import edits as ed
    fps = float(tr["fps"])
    edits = ed.validate(take.get("edits"))
    n = len(tr["vis"])
    res = solve_take(ed.apply_to_track(tr, edits), weights=w, contacts=opts.get("lock", 1.0) > 0,
                     focal=opts.get("focal") or None, contact_edits=ed.contact_override(edits, fps, n),
                     upright=ed.upright_frames(edits, fps, n))
    solve_s = time.time() - t
    res["root"] = ed.apply_to_root(res["root"], edits, fps)
    pose72 = mat_to_aa(res["R"]).astype(np.float32)
    pose72.tofile(out / f"{name}_f32.bin")
    res["root"].astype(np.float32).tofile(out / f"{name}_root_f32.bin")
    # per-frame fit to the video (median px over the tracked points, -1 = not seen) for the editor's quality strip
    res["reproj_frame_px"].astype(np.float32).tofile(out / "frame_fit_px_f32.bin")
    # where the solve cannot match the video (the tracker lost the body or confused its parts): shown, not hidden
    fit = res["reproj_frame_px"]
    seen = fit >= 0
    bad = seen & (fit > max(20.0, 3.0 * float(np.median(fit[seen])) if seen.any() else 20.0))
    q = metrics.plausibility(res["R"], res["root"], fps)
    sb = res.get("body") or mean_body()           # the performer's estimated body (or the mean one)
    con = res["contacts"]
    take.update({
        "ok": True, "name": name, "fps": fps, "frames": int(len(pose72)), "duration": len(pose72) / fps,
        "bin": f"{name}_f32.bin", "root_bin": f"{name}_root_f32.bin", "landmarks": "landmarks.npz",
        "solver": "mocap v2: whole-take fit (2D image + 3D posture), gravity, joint limits, foot contacts",
        "contacts": {"left": intervals(con[:, 0] | con[:, 1], fps), "right": intervals(con[:, 2] | con[:, 3], fps)},
        "uncertain": intervals(bad, fps),
        "quality": dict(q, reproj_px=round(float(np.median(list(res["reproj_px"].values()))), 1),
                        uncertain_ratio=round(float(bad.mean()), 3), camera_tilt_deg=round(res["camera_tilt_deg"], 1), gravity_from=res["gravity_from"],
                        focal_px=round(res["focal"], 1), solve_s=round(solve_s, 1),
                        body_height_m=round(float(np.ptp(sb.v_rest[:, 1])), 3), leg_frac=round(leg_frac(sb), 4)),
        "settings": {"smooth": float(opts.get("smooth", 1.0)), "lock": float(opts.get("lock", 1.0))},
        "frame_fit": "frame_fit_px_f32.bin",
        "dir": str(out.resolve()),
    })
    take["edits"] = edits
    take.setdefault("correct", {"tilt_deg": 0.0, "roll_deg": 0.0, "in_place": False, "travel": 1.0})
    tmp = out / "take.json.tmp"           # replaced in one step: a cancelled solve never leaves half a take.json
    tmp.write_text(json.dumps(take, indent=1), encoding="utf-8")
    tmp.replace(out / "take.json")
    progress("done", 1.0, True)
    return take


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("video", nargs="?", default="")
    ap.add_argument("--name", default="")
    ap.add_argument("--out-dir", default=str(ROOT / "artifacts" / "motion" / "takes"))
    # full by default: heavy fits real videos worse (a pair dance 9 -> 18 px, feet 9 cm into the floor); it helps upside-down
    # and edge-on clips (cartwheels, breakdance), so it stays a choice: --model <path to pose_landmarker_heavy.task>
    ap.add_argument("--model", default=str(POSE_LANDMARKER))
    ap.add_argument("--start", type=float, default=0.0, help="trim: first second")
    ap.add_argument("--end", type=float, default=0.0, help="trim: last second (0 = the end)")
    ap.add_argument("--preview-fps", type=float, default=15.0)
    ap.add_argument("--preview-height", type=int, default=270)
    ap.add_argument("--max-side", type=int, default=960, help="frames are scaled down to this before tracking")
    ap.add_argument("--resolve", action="store_true", help="solve an existing take (--name) again from its landmarks")
    ap.add_argument("--smooth", type=float, default=1.0, help="smoothing scale (1 = default)")
    ap.add_argument("--lock", type=float, default=1.0, help="foot contact lock scale (0 = off)")
    ap.add_argument("--focal", type=float, default=0.0, help="focal length in tracked-frame pixels (0 = estimate)")
    args = ap.parse_args()
    opts = {"smooth": args.smooth, "lock": args.lock, "focal": args.focal}

    if args.resolve:
        from mocap import track
        name = safe_name(args.name)
        out = Path(args.out_dir) / name
        if not (out / "landmarks.npz").is_file() or not (out / "take.json").is_file():
            print(json.dumps({"ok": False, "error": f"take {name} has no landmarks to solve again (track it again)"}))
            return 2
        take = json.loads((out / "take.json").read_text(encoding="utf-8"))
        take = solve_and_write(out, name, track.load(out / "landmarks.npz"), take, opts, Progress(out / "progress.json"))
        print(json.dumps(take))
        return 0

    video = Path(args.video)
    if not video.is_file():
        print(json.dumps({"ok": False, "error": f"no video at {video}"}))
        return 2
    cap = cv2.VideoCapture(str(video))
    src_fps = float(cap.get(cv2.CAP_PROP_FPS) or 30.0)
    total = int(cap.get(cv2.CAP_PROP_FRAME_COUNT) or 0)
    cap.release()
    if src_fps <= 0 or total <= 0:
        print(json.dumps({"ok": False, "error": f"cannot read {video} (no frames)"}))
        return 2
    start_f = max(0, int(round(args.start * src_fps)))
    end_f = total if args.end <= 0 else min(total, int(round(args.end * src_fps)))
    if end_f - start_f < 4:
        print(json.dumps({"ok": False, "error": "the trimmed range is shorter than four frames"}))
        return 2

    from mocap import track
    name = safe_name(args.name or video.stem)
    final = Path(args.out_dir) / name
    final.mkdir(parents=True, exist_ok=True)
    progress = Progress(final / "progress.json")      # where the editor looks, also while an older take is there
    # the new take is made beside the old one and replaces it only when it is complete (a failed or cancelled run
    # leaves the old take as it was)
    out = Path(args.out_dir) / f".{name}.partial"
    shutil.rmtree(out, ignore_errors=True)
    (out / "frames").mkdir(parents=True, exist_ok=True)
    progress("tracking", 0.0, True)
    n_frames = end_f - start_f
    step = max(1, int(round(src_fps / max(args.preview_fps, 1.0))))
    previews = []

    def on_frame(i, bgr, lms):
        progress("tracking", (i + 1) / n_frames)
        if i % step:
            return
        h, w = bgr.shape[:2]
        ph = min(args.preview_height, h)
        img = cv2.resize(bgr, (max(1, int(round(w * ph / h))), ph), interpolation=cv2.INTER_AREA)
        if lms is not None:
            draw_skeleton(img, lms)
        f = f"f_{len(previews):05d}.jpg"
        cv2.imwrite(str(out / "frames" / f), img, [cv2.IMWRITE_JPEG_QUALITY, 82])
        previews.append(f)

    t = time.time()
    tr = track.track_frames(track.video_frames(video, start_f, n_frames, max_side=args.max_side), src_fps, Path(args.model), on_frame)
    track_s = time.time() - t
    n = len(tr["present"])
    if n < 4 or not tr["present"].any():
        progress("failed", 1.0, True)
        print(json.dumps({"ok": False, "error": "no person was tracked in the video"}))
        return 3
    track.save(out / "landmarks.npz", tr)
    take = {
        "video": str(video.resolve()), "trim": {"start": start_f / src_fps, "end": end_f / src_fps},
        "tracked_ratio": float(tr["present"].mean()),
        "preview": {"dir": "frames", "step": step, "fps": src_fps / step, "count": len(previews)},
        "tracker": f"MediaPipe PoseLandmarker {'heavy' if 'heavy' in Path(args.model).name else 'full'} (CPU)", "track_s": round(track_s, 1),
        "tracked_size": [int(v) for v in tr["size"]],
    }
    take = solve_and_write(out, name, tr, take, opts, lambda st, fr, force=False: None if st == "done" else progress(st, fr, force))
    swap_in(out, final)
    take["dir"] = str(final.resolve())
    (final / "take.json").write_text(json.dumps(take, indent=1), encoding="utf-8")
    Progress(final / "progress.json")("done", 1.0, True)
    print(json.dumps(take))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
