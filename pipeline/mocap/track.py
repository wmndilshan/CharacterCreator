"""MediaPipe PoseLandmarker over a video, keeping everything the solver uses: 3D world landmarks (metres, hip-centred,
camera-aligned), 2D image landmarks (pixels), visibility and presence, per frame. Saved as landmarks.npz in a take."""
from __future__ import annotations

import sys
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from cc_paths import POSE_LANDMARKER  # noqa: E402


def landmarker(model: Path | None = None, cpu: bool = True):
    import mediapipe as mp  # noqa: F401
    from mediapipe.tasks import python as mpp
    from mediapipe.tasks.python import vision
    base = mpp.BaseOptions(model_asset_path=str(model or POSE_LANDMARKER))
    if cpu and hasattr(mpp.BaseOptions, "Delegate"):
        base = mpp.BaseOptions(model_asset_path=str(model or POSE_LANDMARKER), delegate=mpp.BaseOptions.Delegate.CPU)
    opts = vision.PoseLandmarkerOptions(base_options=base, running_mode=vision.RunningMode.VIDEO, num_poses=1,
                                        min_pose_detection_confidence=0.35, min_pose_presence_confidence=0.35,
                                        min_tracking_confidence=0.35)
    return vision.PoseLandmarker.create_from_options(opts)


def track_frames(frames, fps: float, model: Path | None = None, on_frame=None) -> dict:
    """frames: iterable of BGR images. on_frame(i, bgr, image_landmarks or None) sees each one (previews).
    world [N,33,3] is converted to body axes (+X image right = the person's left when facing the camera, +Y up,
    +Z towards the camera); img [N,33,2] pixels; vis [N,33]; present [N] bool."""
    import mediapipe as mp
    world, img, vis, present = [], [], [], []
    size = (0, 0)
    with landmarker(model) as det:
        for i, bgr in enumerate(frames):
            h, w = bgr.shape[:2]
            size = (w, h)
            rgb = np.ascontiguousarray(cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB))
            res = det.detect_for_video(mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb), int(round(i * 1000.0 / max(fps, 1.0))))
            ok = bool(res.pose_world_landmarks)
            lms = res.pose_landmarks[0] if res.pose_landmarks else None
            if on_frame is not None:
                on_frame(i, bgr, lms)
            if ok:
                wl = res.pose_world_landmarks[0]
                world.append([[p.x, -p.y, -p.z] for p in wl])
                img.append([[p.x * w, p.y * h] for p in lms])
                vis.append([min(getattr(p, "visibility", 1.0), getattr(p, "presence", 1.0)) for p in lms])
            else:
                world.append(np.zeros((33, 3)))
                img.append(np.zeros((33, 2)))
                vis.append(np.zeros(33))
            present.append(ok)
    return dict(world=np.asarray(world, np.float64), img=np.asarray(img, np.float64), vis=np.asarray(vis, np.float64),
                present=np.asarray(present, bool), fps=float(fps), size=np.asarray(size, np.int64))


def video_frames(path, start_frame: int = 0, count: int = 0, crop=None, max_side: int = 0):
    """BGR frames of a video file. crop = (x0, y0, x1, y1) in source pixels; max_side scales large frames down."""
    cap = cv2.VideoCapture(str(path))
    if not cap.isOpened():
        raise RuntimeError(f"cannot open {path}")
    if start_frame > 0:
        cap.set(cv2.CAP_PROP_POS_FRAMES, start_frame)
    n = 0
    try:
        while count <= 0 or n < count:
            ok, f = cap.read()
            if not ok:
                break
            if crop is not None:
                x0, y0, x1, y1 = crop
                f = f[y0:y1, x0:x1]
            if max_side and max(f.shape[:2]) > max_side:
                s = max_side / max(f.shape[:2])
                f = cv2.resize(f, (int(round(f.shape[1] * s)), int(round(f.shape[0] * s))), interpolation=cv2.INTER_AREA)
            yield f
            n += 1
    finally:
        cap.release()


def save(path, tr: dict, **extra) -> None:
    np.savez_compressed(path, **tr, **extra)


def load(path) -> dict:
    z = np.load(path)
    return {k: z[k] for k in z.files}
