#!/usr/bin/env python3
"""Video -> animation take for the timeline (the Video tab of the Animation workspace).

The workflow follows RGB MoCap (toyxyz_RGBMocap): open or drop a video, trim it, track it, review the video with the
tracked bones drawn over it next to the 3D character, then use the motion. Tracking here is MediaPipe PoseLandmarker on
the CPU (the GPU reconstruction models RGB MoCap offers need CUDA), retargeted to SMPL-24 by video_to_motion_graph.py.

Writes into <out-dir>/<name>/:
  <name>_f32.bin        float32 [frames, 72] SMPL axis-angle (BodyMotion.hpp conventions)
  <name>_root_f32.bin   float32 [frames, 3] grounded root offset
  frames/f_00000.jpg    preview frames with the tracked skeleton, every `preview_step` frames
  take.json             fps, frames, duration, trim, tracked ratio, preview frames, file names
Prints the take.json content on stdout.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cc_paths import ROOT  # noqa: E402
from video_to_motion_graph import DEFAULT_MODEL, extract_mediapipe_pose, retarget_mp33_to_smpl24  # noqa: E402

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


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("video")
    ap.add_argument("--name", default="")
    ap.add_argument("--out-dir", default=str(ROOT / "artifacts" / "motion" / "takes"))
    ap.add_argument("--model", default=str(DEFAULT_MODEL))
    ap.add_argument("--start", type=float, default=0.0, help="trim: first second")
    ap.add_argument("--end", type=float, default=0.0, help="trim: last second (0 = the end)")
    ap.add_argument("--preview-fps", type=float, default=15.0)
    ap.add_argument("--preview-height", type=int, default=270)
    args = ap.parse_args()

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

    name = safe_name(args.name or video.stem)
    out = Path(args.out_dir) / name
    (out / "frames").mkdir(parents=True, exist_ok=True)
    for old in (out / "frames").glob("f_*.jpg"):
        old.unlink()
    step = max(1, int(round(src_fps / max(args.preview_fps, 1.0))))
    previews, tracked = [], [0]

    def on_frame(i, bgr, lms):
        if lms is not None:
            tracked[0] += 1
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

    world, vis, fps = extract_mediapipe_pose(video, Path(args.model), end_f - start_f, start_f, on_frame)
    n = int(world.shape[0])
    if n < 4 or tracked[0] == 0:
        print(json.dumps({"ok": False, "error": "no person was tracked in the video"}))
        return 3
    pose72, root_off, _ = retarget_mp33_to_smpl24(world, vis, fps)
    pose72.astype(np.float32).tofile(out / f"{name}_f32.bin")
    root_off.astype(np.float32).tofile(out / f"{name}_root_f32.bin")
    take = {
        "ok": True, "name": name, "video": str(video.resolve()), "fps": fps, "frames": n, "duration": n / fps,
        "trim": {"start": start_f / src_fps, "end": end_f / src_fps}, "tracked_ratio": tracked[0] / n,
        "bin": f"{name}_f32.bin", "root_bin": f"{name}_root_f32.bin",
        "preview": {"dir": "frames", "step": step, "fps": fps / step, "count": len(previews)},
        "tracker": "MediaPipe PoseLandmarker (CPU), SMPL-24 retarget",
        "dir": str(out.resolve()),
    }
    (out / "take.json").write_text(json.dumps(take, indent=1), encoding="utf-8")
    print(json.dumps(take))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
