"""Small software renderer for the SMPL body: perspective cameras, shaded mesh (painter's algorithm), floor grid and
skeleton overlays. Used for the synthetic ground-truth benchmark and for the comparison videos."""
from __future__ import annotations

import math
from dataclasses import dataclass

import cv2
import numpy as np

from .body import PARENTS


@dataclass
class Camera:
    """Pinhole camera: R (world->camera rows: right, down, forward), position C, focal f (px), image w x h."""
    R: np.ndarray
    C: np.ndarray
    f: float
    w: int
    h: int

    @staticmethod
    def look_at(eye, target, f: float, w: int, h: int, up=(0.0, 1.0, 0.0)) -> "Camera":
        eye, target, up = (np.asarray(a, np.float64) for a in (eye, target, up))
        fwd = target - eye
        fwd /= np.linalg.norm(fwd)
        right = np.cross(fwd, up)
        right /= np.linalg.norm(right)
        down = np.cross(fwd, right)
        return Camera(np.stack([right, down, fwd]), eye, f, w, h)

    @staticmethod
    def orbit(azimuth_deg: float, pitch_deg: float, dist: float, target, f: float, w: int, h: int) -> "Camera":
        """azimuth 0: in front of a body facing +Z; 90: on its left; pitch > 0 looks down"""
        a, p = math.radians(azimuth_deg), math.radians(pitch_deg)
        t = np.asarray(target, np.float64)
        eye = t + dist * np.array([math.sin(a) * math.cos(p), math.sin(p), math.cos(a) * math.cos(p)])
        return Camera.look_at(eye, t, f, w, h)

    def to_cam(self, X: np.ndarray) -> np.ndarray:
        return (X - self.C) @ self.R.T

    def project(self, X: np.ndarray) -> np.ndarray:
        c = self.to_cam(X)
        z = np.maximum(c[..., 2:3], 1e-6)
        return np.concatenate([self.f * c[..., :2] / z + np.array([self.w / 2, self.h / 2]), c[..., 2:3]], -1)


def background(cam: Camera, floor_y: float = 0.0, colour=(58, 60, 64)) -> np.ndarray:
    """plain backdrop with a floor grid (gives the tracker and the viewer a horizon)"""
    img = np.zeros((cam.h, cam.w, 3), np.uint8)
    img[:] = colour
    lines = []
    for k in np.arange(-6, 6.01, 0.5):
        lines.append(((k, floor_y, -6), (k, floor_y, 6)))
        lines.append(((-6, floor_y, k), (6, floor_y, k)))
    for a, b in lines:
        P = np.linspace(a, b, 40)
        q = cam.project(P)
        ok = q[:, 2] > 0.2
        for i in range(len(P) - 1):
            if ok[i] and ok[i + 1]:
                cv2.line(img, tuple(int(v) for v in q[i, :2]), tuple(int(v) for v in q[i + 1, :2]), (78, 80, 86), 1, cv2.LINE_AA)
    return img


def draw_mesh(img: np.ndarray, cam: Camera, V: np.ndarray, faces: np.ndarray, colour=(150, 170, 205),
              light=(0.35, 0.8, 0.5)) -> np.ndarray:
    """shaded mesh over img (BGR colour)"""
    q = cam.project(V)
    tri = V[faces]
    n = np.cross(tri[:, 1] - tri[:, 0], tri[:, 2] - tri[:, 0])
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-12)
    view = cam.C - tri.mean(1)
    front = np.einsum("ij,ij->i", n, view) > 0
    L = np.asarray(light, np.float64)
    L /= np.linalg.norm(L)
    # light follows the camera a little so every view reads
    Lc = 0.6 * L + 0.4 * (cam.R[2] * -1.0)
    Lc /= np.linalg.norm(Lc)
    shade = np.clip(0.28 + 0.72 * np.einsum("ij,j->i", n, Lc), 0.15, 1.0)
    depth = q[faces, 2].mean(1)
    keep = np.where(front & (q[faces, 2].min(1) > 0.05))[0]
    order = keep[np.argsort(-depth[keep])]
    pts = np.round(q[faces[order], :2] * 16).astype(np.int32)
    col = np.asarray(colour, np.float64)
    for k, fi in enumerate(order):
        c = col * shade[fi]
        cv2.fillConvexPoly(img, pts[k], (int(c[0]), int(c[1]), int(c[2])), cv2.LINE_8, 4)
    return img


LEFT = {1, 4, 7, 10, 13, 16, 18, 20, 22}


def draw_skeleton(img: np.ndarray, cam: Camera, P: np.ndarray, thick: int = 2) -> np.ndarray:
    q = cam.project(P)
    for j in range(1, 24):
        p = PARENTS[j]
        if q[j, 2] <= 0 or q[p, 2] <= 0:
            continue
        col = (60, 170, 255) if j in LEFT else (100, 220, 120) if j in {2, 5, 8, 11, 14, 17, 19, 21, 23} else (235, 235, 235)
        cv2.line(img, tuple(int(v) for v in q[p, :2]), tuple(int(v) for v in q[j, :2]), col, thick, cv2.LINE_AA)
    return img


def label(img: np.ndarray, text: str, y: int = 24, scale: float = 0.6) -> np.ndarray:
    cv2.putText(img, text, (10, y), cv2.FONT_HERSHEY_SIMPLEX, scale, (0, 0, 0), 3, cv2.LINE_AA)
    cv2.putText(img, text, (10, y), cv2.FONT_HERSHEY_SIMPLEX, scale, (240, 240, 240), 1, cv2.LINE_AA)
    return img


class VideoOut:
    """mp4 writer (mp4v), frames of any size are fitted to the first frame's size"""

    def __init__(self, path, fps: float):
        self.path, self.fps, self.w = str(path), fps, None

    def write(self, img: np.ndarray) -> None:
        if self.w is None:
            self.h, self.w = img.shape[:2]
            self.vw = cv2.VideoWriter(self.path, cv2.VideoWriter_fourcc(*"mp4v"), self.fps, (self.w, self.h))
        if img.shape[:2] != (self.h, self.w):
            img = cv2.resize(img, (self.w, self.h))
        self.vw.write(img)

    def close(self) -> None:
        if self.w is not None:
            self.vw.release()
