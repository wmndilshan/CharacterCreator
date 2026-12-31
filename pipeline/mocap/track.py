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


def camera_motion(grays: list, boxes: list, f: float, min_deg: float = 0.5):
    """Rotation of a panning / handheld camera, from the background: features outside the person's box are tracked
    frame to frame (Lucas-Kanade), a homography is fitted (RANSAC) and read as a pure rotation H = K R K^-1.
    grays: small grey frames; boxes: person box (x0, y0, x1, y1) in those pixels or None; f: focal in those pixels.
    Returns [N, 3, 3] (camera 0 -> camera t), or None when the camera barely turns (a static camera stays exact).
    shortcut: rotation only; a camera that also travels (walking with the performer) adds its travel to the performer's."""
    N = len(grays)
    if N < 2:
        return None
    h, w = grays[0].shape
    K = np.array([[f, 0, w / 2], [0, f, h / 2], [0, 0, 1.0]])
    Ki = np.linalg.inv(K)
    Rs = [np.eye(3)]
    for t in range(1, N):
        a, b = grays[t - 1], grays[t]
        mask = np.full((h, w), 255, np.uint8)
        for bx in (boxes[t - 1], boxes[t]):
            if bx is not None:
                x0, y0, x1, y1 = bx
                mask[max(0, int(y0)):int(y1), max(0, int(x0)):int(x1)] = 0
        p0 = cv2.goodFeaturesToTrack(a, 300, 0.01, 8, mask=mask)
        R = np.eye(3)
        if p0 is not None and len(p0) >= 12:
            p1, st, _ = cv2.calcOpticalFlowPyrLK(a, b, p0, None, winSize=(21, 21), maxLevel=3)
            ok = st[:, 0] == 1
            if ok.sum() >= 12:
                H, inl = cv2.findHomography(p0[ok], p1[ok], cv2.RANSAC, 2.0)
                if H is not None and inl is not None and inl.sum() >= 10:
                    U, _, Vt = np.linalg.svd(Ki @ H @ K)
                    R = U @ Vt
                    if np.linalg.det(R) < 0:
                        R = np.eye(3)
        Rs.append(R @ Rs[-1])
    Rs = np.asarray(Rs)
    ang = np.degrees(np.arccos(np.clip((np.trace(Rs, axis1=1, axis2=2) - 1) / 2, -1, 1)))
    return Rs if ang.max() >= min_deg else None


def track_frames(frames, fps: float, model: Path | None = None, on_frame=None, camera: bool = True) -> dict:
    """frames: iterable of BGR images. on_frame(i, bgr, image_landmarks or None) sees each one (previews).
    world [N,33,3] is converted to body axes (+X image right = the person's left when facing the camera, +Y up,
    +Z towards the camera); img [N,33,2] pixels; vis [N,33]; present [N] bool; cam_rot [N,3,3] when the camera turns."""
    import mediapipe as mp
    world, img, vis, present = [], [], [], []
    grays, boxes = [], []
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
            if camera:   # small grey copy and the person's box, for the camera's own motion
                sc = 480.0 / max(h, w)
                grays.append(cv2.cvtColor(cv2.resize(bgr, (int(w * sc), int(h * sc)), interpolation=cv2.INTER_AREA), cv2.COLOR_BGR2GRAY))
                if lms is not None:
                    xs = np.array([p.x for p in lms]) * w * sc
                    ys = np.array([p.y for p in lms]) * h * sc
                    pw, ph = xs.max() - xs.min(), ys.max() - ys.min()
                    boxes.append((xs.min() - 0.25 * pw, ys.min() - 0.15 * ph, xs.max() + 0.25 * pw, ys.max() + 0.1 * ph))
                else:
                    boxes.append(boxes[-1] if boxes else None)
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
    out = dict(world=np.asarray(world, np.float64), img=np.asarray(img, np.float64), vis=np.asarray(vis, np.float64),
               present=np.asarray(present, bool), fps=float(fps), size=np.asarray(size, np.int64))
    if camera and grays:
        Rc = camera_motion(grays, boxes, 480.0)   # focal guess: the larger image side (the solver assumes the same)
        if Rc is not None:
            out["cam_rot"] = Rc
    return out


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
