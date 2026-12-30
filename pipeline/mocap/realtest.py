"""Real-video comparisons (no ground truth): RGB MoCap's sample screen recordings, cropped to the source video they show.
Each case is tracked once per model (landmarks.npz, landmarks_heavy.npz), then solved as each phase shipped (PHASES);
plausibility measures go to results_p4.json and a side-by-side video to compare_p4.mp4:
  source | Phase 4 drawn over it through the solved camera | Phase 3 (front, side) | Phase 4 (front, side)

    python -m mocap.realtest make [--model heavy]   track every case (needs the samples at D:/toyxyz_RGBMocap, never committed)
    python -m mocap.realtest eval [--videos]
"""
from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from cc_paths import OUTPUT  # noqa: E402

from . import metrics, track  # noqa: E402
from .bench import solve  # noqa: E402
from .body import mean_body  # noqa: E402
from .render import Camera, VideoOut, background, draw_mesh, label  # noqa: E402

SAMPLES = Path("D:/toyxyz_RGBMocap/docs/samples")
REAL = OUTPUT / "mocap_real"
CASES = {   # file, crop (x0, y0, x1, y1), first frame, frames (0 = to the end)
    "walk_pad": ("walking-pad-locomotion.mp4", (0, 0, 790, 1412), 0, 0),
    "sprint": ("treadmill-sprint-locomotion.mp4", (0, 0, 790, 1412), 0, 0),
    "dance_turns": ("motion-capture.mp4", (220, 62, 636, 795), 0, 600),
    "dance_pair": ("character-retargeting.mp4", (202, 55, 620, 798), 0, 450),
    # Phase 4: seven dancers and a moving camera; the tracker follows one body (crowding, others crossing in front)
    "group_dance": ("prompthmr-fastcam.mp4", (0, 0, 1420, 826), 0, 450),
}


# (label, bench solver, landmarks file): each phase as it shipped, Phase 4 with the heavy tracking model it uses
PHASES = [("Phase 2", "p2", "landmarks.npz"), ("Phase 3", "p3", "landmarks.npz"), ("Phase 4", "new", "landmarks.npz")]


def make(names, model: str = "full") -> None:
    for name in names:
        file, crop, start, count = CASES[name]
        d = REAL / name
        d.mkdir(parents=True, exist_ok=True)
        cap = cv2.VideoCapture(str(SAMPLES / file))
        fps = float(cap.get(cv2.CAP_PROP_FPS) or 30.0)
        cap.release()
        frames = list(track.video_frames(SAMPLES / file, start, count, crop))
        vo = VideoOut(d / "source.mp4", fps)
        for f in frames:
            vo.write(f)
        vo.close()
        t = time.time()
        from .bench import MODELS
        tr = track.track_frames(frames, fps, MODELS[model])
        track.save(d / ("landmarks.npz" if model == "full" else f"landmarks_{model}.npz"), tr)
        print(name, len(frames), "frames", f"{fps:.0f} fps", f"tracked {tr['present'].mean():.2f}", f"{time.time() - t:.0f}s", flush=True)


def overlay(src: np.ndarray, res: dict, f: int, body) -> np.ndarray:
    """the new character drawn over the source frame through the solver's camera"""
    R = res["R"][f:f + 1].copy()
    R[:, 0] = res["Rup"].T @ R[:, 0]                         # back to the camera-aligned frame
    V = body.skin(R)[0] + res["T"][f] * np.array([1.0, -1.0, -1.0])
    h, w = src.shape[:2]
    cam = Camera(np.diag([1.0, -1.0, -1.0]), np.zeros(3), res["focal"], w, h)   # aligned axes -> camera
    layer = draw_mesh(src.copy(), cam, V, body.faces, colour=(120, 200, 255))
    return cv2.addWeighted(src, 0.45, layer, 0.55, 0)


def views(R, root, f, body, W, H, colour):
    centre = np.array([root[f, 0], 0.0, root[f, 2]])
    V = body.skin(R[f:f + 1], root[f:f + 1] - centre)[0]
    V[:, 1] += -0.9 - V[:, 1].min() + max(0.0, float(root[f, 1]))      # ground lock as in the editor, jumps lift
    out = []
    for az in (0, 90):
        cam = Camera.orbit(az, 8, 4.0, (0, 0.0, 0), 520, W, H)
        out.append(draw_mesh(background(cam, -0.9), cam, V, body.faces, colour=colour))
    return out


def evaluate(names, videos: bool) -> None:
    body = mean_body()
    rows = []
    for name in names:
        d = REAL / name
        out = {}
        for lab, sol, lmf in PHASES:
            if not (d / lmf).is_file():
                continue
            tr = track.load(d / lmf)
            fps = float(tr["fps"])
            t = time.time()
            R, root, _, res = solve(sol, tr, full=True) if sol != "old" else (*solve(sol, tr), None)
            m = metrics.plausibility(R, root, fps)
            m.update(case=name, solver=lab, solve_s=round(time.time() - t, 1), frames=len(R), tracked=round(float(tr["present"].mean()), 3),
                     reproj_px_median=round(float(np.median(list(res["reproj_px"].values()))), 1),
                     camera_tilt_deg=round(res["camera_tilt_deg"], 1), gravity_from=res["gravity_from"],
                     contact_frames=round(float(res["contacts"].any(1).mean()), 2))
            out[lab] = (R, root, res)
            rows.append(m)
            print(json.dumps(m), flush=True)
        if videos and "Phase 4" in out and "Phase 3" in out:
            cap = cv2.VideoCapture(str(d / "source.mp4"))
            vo = VideoOut(d / "compare_p4.mp4", fps)
            W, H = 300, 420
            R4, root4, res4 = out["Phase 4"]
            R3, root3, _ = out["Phase 3"]
            for f in range(min(len(R4), len(R3))):
                ok, src = cap.read()
                if not ok:
                    break
                s = H / src.shape[0]
                ov = overlay(src, res4, f, body)
                row = [label(cv2.resize(src, (int(src.shape[1] * s), H)), name), label(cv2.resize(ov, (int(src.shape[1] * s), H)), "Phase 4, over the video")]
                o1, o2 = views(R3, root3, f, body, W, H, (175, 175, 175))
                n1, n2 = views(R4, root4, f, body, W, H, (150, 170, 205))
                row += [label(o1, "Phase 3: front"), label(o2, "Phase 3: side"), label(n1, "Phase 4: front"), label(n2, "Phase 4: side")]
                vo.write(cv2.hconcat(row))
            vo.close()
    (REAL / "results_p4.json").write_text(json.dumps(rows, indent=1))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["make", "eval"])
    ap.add_argument("--cases", default=",".join(CASES))
    ap.add_argument("--videos", action="store_true")
    ap.add_argument("--model", default="full", choices=["full", "heavy"])
    a = ap.parse_args()
    names = [c for c in a.cases.split(",") if c]
    if a.cmd == "make":
        make(names, a.model)
    else:
        evaluate(names, a.videos)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
