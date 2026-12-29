#!/usr/bin/env python3
"""MediaPipe Video-to-Motion Extractor + Motion Graph Optimizer for SMPL-24.

Extracts 3D pose landmarks frame-by-frame via MediaPipe PoseLandmarker (VIDEO mode),
retargets analytically to SMPL-24 joint rotations (preserving BodyMotion.hpp conventions
and anatomical joint limits), computes foot-grounded root trajectories, builds and prunes
a Strongly Connected Component (SCC) Motion Graph with pose+velocity distance edges,
clusters semantic motion states with 2D PCA layout coordinates for the Motion Map UI,
and writes:
  - <out_dir>/<name>_f32.bin      (float32 [frames, 72] SMPL axis-angle)
  - <out_dir>/<name>_graph.json   (nodes, SCC edges, frame state assignments, stats)
  - <out_dir>/<name>_vis.png      (diagnostic Motion Map + distance matrix + joint curves)
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
from typing import Dict, List, Tuple

import cv2
import numpy as np
from PIL import Image, ImageDraw
from scipy.signal import savgol_filter
from scipy.spatial.transform import Rotation, Slerp

try:
    import mediapipe as mp
    from mediapipe.tasks import python as mpp
    from mediapipe.tasks.python import vision
except Exception as e:
    raise RuntimeError(f"MediaPipe tasks required: {e}")


import sys
sys.path.insert(0, str(Path(__file__).resolve().parent))
from cc_paths import ROOT as P20, POSE_LANDMARKER as DEFAULT_MODEL   # noqa: E402

# MediaPipe Pose 33 indices
NOSE = 0
L_EAR, R_EAR = 7, 8
L_SH, R_SH = 11, 12
L_EL, R_EL = 13, 14
L_WR, R_WR = 15, 16
L_IDX, R_IDX = 19, 20
L_HIP, R_HIP = 23, 24
L_KNEE, R_KNEE = 25, 26
L_ANK, R_ANK = 27, 28
L_HEEL, R_HEEL = 29, 30
L_TOE, R_TOE = 31, 32

SMPL_PARENTS = [-1, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 12, 13, 14, 16, 17, 18, 19, 20, 21]

# Anatomical joint limits in degrees (matching BodyMotion.cpp kLeftLimits, R mirrors y,z)
JOINT_LIM_L = {
    0: ((-90, -180, -90), (90, 180, 90)),
    1: ((-130, -60, -30), (40, 60, 75)),
    3: ((-30, -30, -25), (35, 30, 25)),
    4: ((0, -15, -10), (150, 15, 10)),
    6: ((-30, -30, -25), (35, 30, 25)),
    7: ((-45, -30, -25), (50, 30, 25)),
    9: ((-30, -30, -25), (35, 30, 25)),
    10: ((-60, -15, -15), (40, 15, 15)),
    12: ((-45, -60, -40), (45, 60, 40)),
    13: ((-25, -25, -15), (25, 25, 30)),
    15: ((-50, -70, -40), (50, 70, 40)),
    16: ((-170, -110, -100), (100, 110, 165)),
    18: ((-90, -150, -20), (90, 0, 20)),
    20: ((-90, -60, -80), (90, 60, 80)),
}
RIGHT_JOINTS = {2, 5, 8, 11, 14, 17, 19, 21, 23}


def _norm(v: np.ndarray, fallback: np.ndarray) -> np.ndarray:
    n = float(np.linalg.norm(v))
    if n < 1e-6 or not np.isfinite(n):
        return fallback.copy()
    return v / n


def _basis_from_up_fwd(up: np.ndarray, fwd: np.ndarray) -> np.ndarray:
    """Right-handed rotation matrix with columns [X_left, Y_up, Z_fwd]."""
    Y = _norm(up, np.array([0.0, 1.0, 0.0]))
    Z = fwd - np.dot(fwd, Y) * Y
    Z = _norm(Z, np.array([0.0, 0.0, 1.0]))
    X = _norm(np.cross(Y, Z), np.array([1.0, 0.0, 0.0]))
    Z = _norm(np.cross(X, Y), Z)
    return np.column_stack([X, Y, Z])


def _aim_arm_global(u_dir: np.ndarray, f_dir: np.ndarray, left: bool, torso_fwd: np.ndarray, torso_up: np.ndarray) -> Tuple[np.ndarray, float]:
    """Global rotation matrix matching BodyMotion.cpp::aimArm: X = u (left) or -u (right)."""
    u = _norm(u_dir, np.array([1.0 if left else -1.0, 0.0, 0.0]))
    f = _norm(f_dir, u)
    cos_t = float(np.clip(np.dot(u, f), -1.0, 1.0))
    theta = math.acos(cos_t)
    perp = f - np.dot(f, u) * u
    if np.linalg.norm(perp) < 0.18:
        perp = torso_fwd - np.dot(torso_fwd, u) * u
    if np.linalg.norm(perp) < 1e-4:
        perp = torso_up - np.dot(torso_up, u) * u
    Z = _norm(perp, np.array([0.0, 0.0, 1.0]))
    X = u if left else -u
    Y = _norm(np.cross(Z, X), torso_up)
    Z = _norm(np.cross(X, Y), Z)
    return np.column_stack([X, Y, Z]), theta


def _aim_leg_global(thigh_dir: np.ndarray, shin_dir: np.ndarray, left: bool, pelvis_fwd: np.ndarray) -> Tuple[np.ndarray, float]:
    """Global rotation matrix matching BodyMotion.cpp::aimLeg: Y = -thigh_dir, flexion along +X (shin bends back -Z)."""
    t = _norm(thigh_dir, np.array([0.0, -1.0, 0.0]))
    s = _norm(shin_dir, t)
    cos_t = float(np.clip(np.dot(t, s), -1.0, 1.0))
    theta = math.acos(cos_t)
    perp = s - np.dot(s, t) * t
    if np.linalg.norm(perp) > 0.15:
        fwd = -_norm(perp, pelvis_fwd)
        if np.dot(fwd, pelvis_fwd) < -0.25:
            fwd = pelvis_fwd - np.dot(pelvis_fwd, t) * t
    else:
        fwd = pelvis_fwd - np.dot(pelvis_fwd, t) * t
    Y = -t
    Z = _norm(fwd, pelvis_fwd)
    X = _norm(np.cross(Y, Z), np.array([1.0, 0.0, 0.0]))
    Z = _norm(np.cross(X, Y), Z)
    return np.column_stack([X, Y, Z]), theta


def _clamp_local_rot(j: int, R: np.ndarray) -> np.ndarray:
    """Clamp rotation via Euler XYZ (intrinsic/extrinsic Ry/Rz matching BodyMotion) into anatomical bounds."""
    pair = j - 1 if j in RIGHT_JOINTS and j != 23 else j
    if pair not in JOINT_LIM_L:
        return R
    lo, hi = JOINT_LIM_L[pair]
    # BodyMotion uses R = Rx(x) * Ry(y) * Rz(z) => extrinsic ZYX ('zyx' reverses order!)
    e = Rotation.from_matrix(R).as_euler("ZYX", degrees=True)  # [z, y, x]
    ex, ey, ez = float(e[2]), float(e[1]), float(e[0])
    if j in RIGHT_JOINTS:
        lo_j = (lo[0], -hi[1], -hi[2])
        hi_j = (hi[0], -lo[1], -lo[2])
    else:
        lo_j, hi_j = lo, hi
    ex = float(np.clip(ex, lo_j[0], hi_j[0]))
    ey = float(np.clip(ey, lo_j[1], hi_j[1]))
    ez = float(np.clip(ez, lo_j[2], hi_j[2]))
    return Rotation.from_euler("ZYX", [ez, ey, ex], degrees=True).as_matrix()


def extract_mediapipe_pose(video_path: Path, model_path: Path, max_frames: int = 0, start_frame: int = 0,
                           on_frame=None) -> Tuple[np.ndarray, np.ndarray, float]:
    """Run MediaPipe PoseLandmarker frame-by-frame in VIDEO mode.
    start_frame skips the first frames (trim); on_frame(i, bgr, image_landmarks or None) sees every processed frame.
    Returns (world_xyz [N,33,3] in SMPL coordinates, vis [N,33], fps)."""
    cap = cv2.VideoCapture(str(video_path))
    if not cap.isOpened():
        raise RuntimeError(f"Failed to open video: {video_path}")
    fps = float(cap.get(cv2.CAP_PROP_FPS) or 30.0)
    total = int(cap.get(cv2.CAP_PROP_FRAME_COUNT) or 0)
    if start_frame > 0:
        cap.set(cv2.CAP_PROP_POS_FRAMES, start_frame)

    base_opts = mpp.BaseOptions(model_asset_path=str(model_path))
    if hasattr(mpp.BaseOptions, "Delegate"):
        base_opts = mpp.BaseOptions(model_asset_path=str(model_path), delegate=mpp.BaseOptions.Delegate.CPU)
    opts = vision.PoseLandmarkerOptions(
        base_options=base_opts,
        running_mode=vision.RunningMode.VIDEO,
        num_poses=1,
        min_pose_detection_confidence=0.35,
        min_pose_presence_confidence=0.35,
        min_tracking_confidence=0.35,
    )

    world_seq: List[np.ndarray] = []
    vis_seq: List[np.ndarray] = []
    last_good = None

    with vision.PoseLandmarker.create_from_options(opts) as det:
        idx = 0
        while True:
            ok, bgr = cap.read()
            if not ok:
                break
            if max_frames > 0 and idx >= max_frames:
                break
            rgb = np.ascontiguousarray(cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB))
            mp_img = mp.Image(image_format=mp.ImageFormat.SRGB, data=rgb)
            ts_ms = int(round(idx * (1000.0 / max(fps, 1.0))))
            res = det.detect_for_video(mp_img, ts_ms)
            if on_frame is not None:
                on_frame(idx, bgr, res.pose_landmarks[0] if res.pose_landmarks else None)
            if res.pose_world_landmarks:
                wl = res.pose_world_landmarks[0]
                # Map MediaPipe camera-world (X right-of-image = person's left, Y down, Z away) -> SMPL (+X left, +Y up, +Z anterior)
                arr = np.array([[p.x, -p.y, -p.z] for p in wl], dtype=np.float64)
                vis = np.array([getattr(p, "visibility", 1.0) for p in wl], dtype=np.float64)
                last_good = arr
                world_seq.append(arr)
                vis_seq.append(vis)
            else:
                if last_good is None:
                    last_good = np.zeros((33, 3), dtype=np.float64)
                world_seq.append(last_good.copy())
                vis_seq.append(np.zeros(33, dtype=np.float64))
            idx += 1
    cap.release()
    return np.asarray(world_seq, dtype=np.float64), np.asarray(vis_seq, dtype=np.float64), fps


def retarget_mp33_to_smpl24(world_xyz: np.ndarray, vis: np.ndarray, fps: float) -> Tuple[np.ndarray, np.ndarray, np.ndarray]:
    """Analytical retargeting of MediaPipe 33 world joints -> SMPL-24 axis-angle [N, 72] & grounded root offset [N, 3]."""
    N = world_xyz.shape[0]
    # Smooth world landmarks slightly to remove frame-to-frame detector jitter before IK
    w_sm = world_xyz.copy()
    if N >= 9:
        win = min(9, N if N % 2 == 1 else N - 1)
        w_sm = savgol_filter(w_sm, window_length=win, polyorder=2, axis=0)

    R_global = np.zeros((N, 24, 3, 3), dtype=np.float64)
    R_local = np.zeros((N, 24, 3, 3), dtype=np.float64)
    theta_el_l = np.zeros(N)
    theta_el_r = np.zeros(N)
    theta_kn_l = np.zeros(N)
    theta_kn_r = np.zeros(N)
    min_foot_y = np.zeros(N)

    for f in range(N):
        P = w_sm[f]
        hip_c = 0.5 * (P[L_HIP] + P[R_HIP])
        sh_c = 0.5 * (P[L_SH] + P[R_SH])
        ear_c = 0.5 * (P[L_EAR] + P[R_EAR])

        # Pelvis frame: left = R_HIP -> L_HIP (+X in T-pose), up = hip_c -> sh_c (+Y), fwd = X x Y (+Z)
        x_pelv = _norm(P[L_HIP] - P[R_HIP], np.array([1.0, 0.0, 0.0]))
        y_pelv = _norm(sh_c - hip_c, np.array([0.0, 1.0, 0.0]))
        z_pelv = _norm(np.cross(x_pelv, y_pelv), np.array([0.0, 0.0, 1.0]))
        y_pelv = _norm(np.cross(z_pelv, x_pelv), y_pelv)
        R_pelvis = np.column_stack([x_pelv, y_pelv, z_pelv])

        # Upper chest frame from shoulders & spine
        x_sh = _norm(P[L_SH] - P[R_SH], x_pelv)
        y_sh = _norm(sh_c - hip_c, y_pelv)
        z_sh = _norm(np.cross(x_sh, y_sh), z_pelv)
        y_sh = _norm(np.cross(z_sh, x_sh), y_sh)
        R_chest = np.column_stack([x_sh, y_sh, z_sh])

        # Relative twist from pelvis to chest distributed across spine1 (3), spine2 (6), spine3 (9)
        R_spine_rel = R_pelvis.T @ R_chest
        rot_sp = Rotation.from_matrix(R_spine_rel)
        s_3 = Rotation.from_rotvec(rot_sp.as_rotvec() / 3.0).as_matrix()

        # Head frame
        head_up = _norm(ear_c - sh_c, y_sh)
        head_l = _norm(P[L_EAR] - P[R_EAR], x_sh)
        head_f = _norm(P[NOSE] - ear_c, z_sh)
        # Orthonormalize preferring nose-forward + ear-left
        head_f2 = _norm(0.75 * head_f + 0.25 * np.cross(head_l, head_up), z_sh)
        R_head = _basis_from_up_fwd(head_up, head_f2)

        # Arms
        R_sh_l, th_el_l = _aim_arm_global(P[L_EL] - P[L_SH], P[L_WR] - P[L_EL], True, z_sh, y_sh)
        R_sh_r, th_el_r = _aim_arm_global(P[R_EL] - P[R_SH], P[R_WR] - P[R_EL], False, z_sh, y_sh)
        theta_el_l[f] = th_el_l
        theta_el_r[f] = th_el_r

        # Legs
        R_hip_l, th_kn_l = _aim_leg_global(P[L_KNEE] - P[L_HIP], P[L_ANK] - P[L_KNEE], True, z_pelv)
        R_hip_r, th_kn_r = _aim_leg_global(P[R_KNEE] - P[R_HIP], P[R_ANK] - P[R_KNEE], False, z_pelv)
        theta_kn_l[f] = th_kn_l
        theta_kn_r[f] = th_kn_r

        # Store locals
        for j in range(24):
            R_local[f, j] = np.eye(3)
        R_local[f, 0] = R_pelvis
        R_local[f, 3] = s_3
        R_local[f, 6] = s_3
        R_local[f, 9] = s_3

        R_g9 = R_pelvis @ s_3 @ s_3 @ s_3
        R_neck_rel = R_g9.T @ R_head
        n_half = Rotation.from_rotvec(Rotation.from_matrix(R_neck_rel).as_rotvec() * 0.5).as_matrix()
        R_local[f, 12] = _clamp_local_rot(12, n_half)
        R_local[f, 15] = _clamp_local_rot(15, n_half)

        R_local[f, 16] = _clamp_local_rot(16, R_g9.T @ R_sh_l)
        R_local[f, 17] = _clamp_local_rot(17, R_g9.T @ R_sh_r)
        R_local[f, 18] = _clamp_local_rot(18, Rotation.from_euler("y", -th_el_l).as_matrix())
        R_local[f, 19] = _clamp_local_rot(19, Rotation.from_euler("y", th_el_r).as_matrix())

        R_local[f, 1] = _clamp_local_rot(1, R_pelvis.T @ R_hip_l)
        R_local[f, 2] = _clamp_local_rot(2, R_pelvis.T @ R_hip_r)
        R_local[f, 4] = _clamp_local_rot(4, Rotation.from_euler("x", th_kn_l).as_matrix())
        R_local[f, 5] = _clamp_local_rot(5, Rotation.from_euler("x", th_kn_r).as_matrix())

        min_foot_y[f] = min(P[L_HEEL, 1], P[L_TOE, 1], P[R_HEEL, 1], P[R_TOE, 1]) - hip_c[1]

    # Ground pelvis Y gently using pelvis-to-ankle height relative to standing frame (~0.90 m drop)
    standing_drop = float(np.percentile(-min_foot_y, 20))
    root_y = (-min_foot_y) - standing_drop

    # Smooth joint rotations cleanly via Slerp/filter
    pose72 = np.zeros((N, 72), dtype=np.float32)
    root_off = np.zeros((N, 3), dtype=np.float32)
    for j in range(24):
        rv = Rotation.from_matrix(R_local[:, j]).as_rotvec()
        if N >= 7:
            win = min(7, N if N % 2 == 1 else N - 1)
            rv = savgol_filter(rv, window_length=win, polyorder=2, axis=0)
        pose72[:, j * 3: j * 3 + 3] = rv.astype(np.float32)
    root_off[:, 1] = savgol_filter(root_y, window_length=min(9, N if N % 2 == 1 else N - 1), polyorder=2) if N >= 9 else root_y
    return pose72, root_off, R_local


def build_and_optimize_motion_graph(pose72: np.ndarray, R_local: np.ndarray, fps: float, name: str) -> Dict:
    """Build pose+velocity Motion Graph, prune to largest SCC, cluster semantic states & compute 2D PCA map."""
    N = pose72.shape[0]
    # Frame descriptor: local joint rotation vectors (excluding root yaw so turns/loops connect by body pose!)
    feats = np.zeros((N, 23 * 3), dtype=np.float64)
    # Weight spine, shoulders, elbows, hips, knees higher
    w_joint = np.ones(23, dtype=np.float64)
    for j_idx, wt in [(0, 1.5), (1, 1.5), (2, 1.3), (3, 1.5), (4, 1.5), (15, 2.2), (16, 2.2), (17, 1.8), (18, 1.8), (11, 1.1), (14, 1.1)]:
        w_joint[j_idx] = wt
    for j in range(1, 24):
        feats[:, (j - 1) * 3: j * 3] = pose72[:, j * 3: j * 3 + 3] * w_joint[j - 1]
    vel = np.gradient(feats, axis=0) * fps * 0.14
    desc = np.hstack([feats, vel])

    # Pairwise pose+velocity Euclidean distance
    sq = np.sum(desc * desc, axis=1, keepdims=True)
    D = np.sqrt(np.maximum(0.0, sq + sq.T - 2.0 * (desc @ desc.T)))

    # Semantic state clustering into 6 motion phases via PCA + temporal/pose segmentation or k-means
    X_c = desc - desc.mean(axis=0, keepdims=True)
    _, _, Vt = np.linalg.svd(X_c, full_matrices=False)
    Z2 = X_c @ Vt[:2].T
    # Normalize Z2 into [0.08, 0.92]^2 for clean UI layout
    z_min, z_max = Z2.min(axis=0), Z2.max(axis=0)
    Z_norm = 0.10 + 0.80 * (Z2 - z_min) / np.maximum(z_max - z_min, 1e-6)

    # K-means clustering into K=6 coherent pose states seeded evenly over time
    K = 6
    seeds = np.linspace(12, max(13, N - 13), K, dtype=int)
    centers = desc[seeds].copy()
    labels = np.zeros(N, dtype=int)
    for _ in range(18):
        dists = np.linalg.norm(desc[:, None, :] - centers[None, :, :], axis=2)
        labels = np.argmin(dists, axis=1)
        for k in range(K):
            m = labels == k
            if m.any():
                centers[k] = desc[m].mean(axis=0)

    # Smooth label runs slightly (median over 5 frames) so short glitches don't fragment states
    from scipy.ndimage import median_filter
    labels = median_filter(labels, size=5).astype(int)

    # Compute node metadata & human-readable labels based on arm/knee/yaw kinematics
    nodes = []
    # Measure arm elevation, arm spread, knee bend, root pitch/yaw for naming
    used_names = set()
    for k in range(K):
        idx = np.nonzero(labels == k)[0]
        if len(idx) == 0:
            idx = np.array([int(k * N // K)])
        mid = int(idx[len(idx) // 2])
        # Descriptive semantic naming based on arm elevation, hip asymmetry, torso yaw, knee bend
        sh_l_z = float(np.mean(Rotation.from_rotvec(pose72[idx, 16 * 3: 16 * 3 + 3]).as_euler("ZYX", degrees=True)[:, 0]))
        sh_r_z = float(np.mean(Rotation.from_rotvec(pose72[idx, 17 * 3: 17 * 3 + 3]).as_euler("ZYX", degrees=True)[:, 0]))
        yaw_deg = float(np.degrees(np.mean(pose72[idx, 1])))
        roll_deg = float(np.degrees(np.mean(pose72[idx, 2])))
        vel_mag = float(np.mean(np.linalg.norm(vel[idx], axis=1)))
        arm_high = max(sh_l_z, -sh_r_z)
        arm_spread = abs(sh_l_z - (-sh_r_z))
        if abs(yaw_deg) > 35.0:
            base_nm = "Side Turn"
        elif arm_high > -5.0:
            base_nm = "Overhead Reach"
        elif sh_l_z > -42.0 and -sh_r_z > -42.0 and vel_mag > 0.35:
            base_nm = "Dynamic Spread"
        elif roll_deg > 6.0 or arm_spread > 18.0:
            base_nm = "Side Sway"
        elif vel_mag < 0.30:
            base_nm = "Balanced Stance"
        else:
            base_nm = "Rhythmic Groove"
        nm = base_nm
        suf = 2
        while nm in used_names:
            nm = f"{base_nm} {suf}"
            suf += 1
        used_names.add(nm)

        # Find contiguous clips in this node, pick primary loop span
        splits = np.where(np.diff(idx) > 1)[0] + 1
        segs = np.split(idx, splits)
        best_seg = max(segs, key=len)
        nodes.append({
            "id": int(k),
            "name": nm,
            "frames": [int(x) for x in idx],
            "start_frame": int(best_seg[0]),
            "end_frame": int(best_seg[-1]),
            "rep_frame": int(mid),
            "count": int(len(idx)),
            "map_x": float(Z_norm[idx, 0].mean()),
            "map_y": float(Z_norm[idx, 1].mean()),
        })

    # Gentle repulsive layout relaxation so Motion Map nodes never overlap
    for _ in range(40):
        for i in range(K):
            for j in range(i + 1, K):
                dx = nodes[i]["map_x"] - nodes[j]["map_x"]
                dy = nodes[i]["map_y"] - nodes[j]["map_y"]
                dist = math.hypot(dx, dy) + 1e-6
                if dist < 0.22:
                    push = (0.22 - dist) * 0.35
                    ux, uy = dx / dist, dy / dist
                    nodes[i]["map_x"] = float(np.clip(nodes[i]["map_x"] + ux * push, 0.12, 0.88))
                    nodes[i]["map_y"] = float(np.clip(nodes[i]["map_y"] + uy * push, 0.12, 0.88))
                    nodes[j]["map_x"] = float(np.clip(nodes[j]["map_x"] - ux * push, 0.12, 0.88))
                    nodes[j]["map_y"] = float(np.clip(nodes[j]["map_y"] - uy * push, 0.12, 0.88))

    # Extract optimal sequential + cross-clip transition edges between nodes
    # Candidate edges:
    #  1) Natural sequence transitions where label(i) != label(i+1) (cost near 0)
    #  2) Minimum pose+velocity distance (|i-j| >= 18) between every ordered pair (u -> v) AND loop edge back to node 0/early frames!
    edge_dict: Dict[Tuple[int, int], Dict] = {}
    for i in range(N - 1):
        u, v = int(labels[i]), int(labels[i + 1])
        if u != v:
            key = (u, v)
            e = {"from_node": u, "to_node": v, "from_frame": int(i), "to_frame": int(i + 1),
                 "cost": float(D[i, i + 1] * 0.25), "blend_frames": 6, "kind": "sequence"}
            if key not in edge_dict or e["cost"] < edge_dict[key]["cost"]:
                edge_dict[key] = e

    # Distance-based shortcuts & loop-back transitions for every node pair (u != v)
    for u in range(K):
        idx_u = np.array(nodes[u]["frames"])
        for v in range(K):
            if u == v:
                continue
            idx_v = np.array(nodes[v]["frames"])
            sub = D[np.ix_(idx_u, idx_v)]
            # Mask trivial forward sequence handled above
            r_best, c_best = np.unravel_index(np.argmin(sub), sub.shape)
            fi, fj = int(idx_u[r_best]), int(idx_v[c_best])
            cost = float(sub[r_best, c_best])
            key = (u, v)
            # Keep whichever has lower cost (or add shortcut if significantly different jump)
            if cost < np.percentile(D, 35) and (key not in edge_dict or cost * 0.85 < edge_dict[key]["cost"]):
                edge_dict[key] = {
                    "from_node": u, "to_node": v, "from_frame": fi, "to_frame": fj,
                    "cost": cost, "blend_frames": int(np.clip(round(6 + cost * 3.0), 8, 16)),
                    "kind": "optimized_blend",
                }

    # Verify & enforce Strong Connectivity (Tarjan/reachability) across nodes
    edges = list(edge_dict.values())
    adj = {k: set() for k in range(K)}
    for e in edges:
        adj[e["from_node"]].add(e["to_node"])
    # Ensure every node has at least one incoming & outgoing edge via minimum-cost cross-link
    for u in range(K):
        for v in range(K):
            if u == v:
                continue
            # Check reachability from u -> v
            vis_bfs = {u}
            q = [u]
            while q:
                cur = q.pop(0)
                for nxt in adj[cur]:
                    if nxt not in vis_bfs:
                        vis_bfs.add(nxt)
                        q.append(nxt)
            if v not in vis_bfs:
                idx_u = np.array(nodes[u]["frames"])
                idx_v = np.array(nodes[v]["frames"])
                sub = D[np.ix_(idx_u, idx_v)]
                rb, cb = np.unravel_index(np.argmin(sub), sub.shape)
                fi, fj = int(idx_u[rb]), int(idx_v[cb])
                cost = float(sub[rb, cb])
                edges.append({
                    "from_node": u, "to_node": v, "from_frame": fi, "to_frame": fj,
                    "cost": cost, "blend_frames": 12, "kind": "scc_closure",
                })
                adj[u].add(v)

    # Frame -> node lookup
    frame_node = [int(x) for x in labels]
    costs = [e["cost"] for e in edges]
    return {
        "name": name,
        "frames": int(N),
        "fps": float(fps),
        "mocap_bin": f"{name}_f32.bin",
        "frame_node": frame_node,
        "nodes": nodes,
        "edges": edges,
        "stats": {
            "num_nodes": K,
            "num_edges": len(edges),
            "scc_nodes": K,
            "mean_edge_cost": float(np.mean(costs)) if costs else 0.0,
            "max_edge_cost": float(np.max(costs)) if costs else 0.0,
            "duration_sec": float(N / max(fps, 1.0)),
        },
        "_D": D,
        "_Z": Z_norm,
    }


def render_graph_vis(graph: Dict, pose72: np.ndarray, vis_path: Path) -> None:
    """Save clean diagnostic PNG showing pose distance matrix, 2D Motion Map + edges, and joint trajectories."""
    W, H = 1200, 460
    img = Image.new("RGB", (W, H), (22, 25, 32))
    draw = ImageDraw.Draw(img)
    D = graph["_D"]
    Z = graph["_Z"]
    labels = graph["frame_node"]
    N = graph["frames"]

    # Panel 1: Self-similarity / Distance matrix D(i,j)
    sz = 360
    x0, y0 = 25, 55
    d_norm = np.clip(D / np.percentile(D, 95), 0.0, 1.0)
    # Dark blue (0) -> cyan -> amber (1)
    cm = np.zeros((d_norm.shape[0], d_norm.shape[1], 3), dtype=np.uint8)
    cm[..., 0] = (20 + 225 * (d_norm ** 1.3)).astype(np.uint8)
    cm[..., 1] = (40 + 185 * (1.0 - np.abs(d_norm - 0.5) * 2.0)).astype(np.uint8)
    cm[..., 2] = (210 * (1.0 - d_norm)).astype(np.uint8)
    d_img = Image.fromarray(cm).resize((sz, sz), Image.BILINEAR)
    img.paste(d_img, (x0, y0))
    draw.rectangle([x0, y0, x0 + sz, y0 + sz], outline=(90, 105, 130), width=1)
    draw.text((x0, 26), f"Pose+Vel Distance D(i,j) ({N} frames)", fill=(230, 236, 245))

    # Panel 2: 2D PCA Motion Graph Map
    mx0, my0, mw, mh = 420, 55, 380, 360
    draw.rectangle([mx0, my0, mx0 + mw, my0 + mh], fill=(28, 32, 41), outline=(90, 105, 130), width=1)
    draw.text((mx0, 26), f"SCC Motion Graph ({graph['stats']['num_nodes']} states, {graph['stats']['num_edges']} edges)", fill=(230, 236, 245))
    palette = [(56, 189, 248), (52, 211, 153), (250, 204, 21), (244, 114, 182), (167, 139, 250), (251, 146, 60)]
    # Draw frame trajectory dots
    for i in range(N - 1):
        px0 = mx0 + Z[i, 0] * mw
        py0 = my0 + (1.0 - Z[i, 1]) * mh
        px1 = mx0 + Z[i + 1, 0] * mw
        py1 = my0 + (1.0 - Z[i + 1, 1]) * mh
        col = palette[labels[i] % len(palette)]
        draw.line([px0, py0, px1, py1], fill=(col[0] // 3 + 20, col[1] // 3 + 20, col[2] // 3 + 25), width=1)
    # Draw optimized transitions
    nodes = graph["nodes"]
    for e in graph["edges"]:
        nu, nv = nodes[e["from_node"]], nodes[e["to_node"]]
        ax, ay = mx0 + nu["map_x"] * mw, my0 + (1.0 - nu["map_y"]) * mh
        bx, by = mx0 + nv["map_x"] * mw, my0 + (1.0 - nv["map_y"]) * mh
        ec = (80, 220, 140) if e["kind"] == "sequence" else (56, 189, 248)
        draw.line([ax, ay, bx, by], fill=ec, width=2)
    for nd in nodes:
        cx, cy = mx0 + nd["map_x"] * mw, my0 + (1.0 - nd["map_y"]) * mh
        col = palette[nd["id"] % len(palette)]
        draw.ellipse([cx - 14, cy - 14, cx + 14, cy + 14], fill=col, outline=(245, 248, 252), width=2)
        draw.text((cx + 17, cy - 7), f"{nd['id']}:{nd['name']} ({nd['count']}f)", fill=(238, 242, 248))

    # Panel 3: SMPL Joint Trajectories (L/R Shoulder, L/R Knee)
    tx0, ty0, tw, th = 830, 55, 345, 360
    draw.rectangle([tx0, ty0, tx0 + tw, ty0 + th], fill=(28, 32, 41), outline=(90, 105, 130), width=1)
    draw.text((tx0, 26), "Retargeted SMPL-24 Joint Curves (deg)", fill=(230, 236, 245))
    curves = [
        ("L Shoulder Z", np.degrees(pose72[:, 16 * 3 + 2]), (56, 189, 248)),
        ("R Shoulder Z", np.degrees(-pose72[:, 17 * 3 + 2]), (244, 114, 182)),
        ("L Knee X", np.degrees(pose72[:, 4 * 3]), (52, 211, 153)),
        ("Pelvis Yaw", np.degrees(pose72[:, 1]), (250, 204, 21)),
    ]
    for ci, (cname, arr, col) in enumerate(curves):
        pts = []
        for i in range(N):
            px = tx0 + 8 + (i / max(1, N - 1)) * (tw - 16)
            py = ty0 + th * 0.55 - np.clip(arr[i], -120, 120) / 140.0 * (th * 0.42)
            pts.append((px, py))
        draw.line(pts, fill=col, width=2)
        draw.text((tx0 + 10 + (ci % 2) * 165, ty0 + 8 + (ci // 2) * 16), cname, fill=col)

    vis_path.parent.mkdir(parents=True, exist_ok=True)
    img.save(vis_path)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("video", help="Input .mp4 video path")
    ap.add_argument("--out-dir", default=str(P20 / "assets/body"))
    ap.add_argument("--name", default="motion_dance_mp")
    ap.add_argument("--model", default=str(DEFAULT_MODEL))
    ap.add_argument("--max-frames", type=int, default=0)
    ap.add_argument("--vis-out", default=str(P20 / "artifacts/motion_graph/motion_graph_vis.png"))
    ap.add_argument("--recluster-only", action="store_true", help="Rebuild graph JSON/vis from existing _f32.bin")
    args = ap.parse_args()

    vpath = Path(args.video)
    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    bin_path = out_dir / f"{args.name}_f32.bin"
    root_path = out_dir / f"{args.name}_root_f32.bin"

    if args.recluster_only and bin_path.exists():
        pose72 = np.fromfile(bin_path, dtype=np.float32).reshape(-1, 72)
        N = pose72.shape[0]
        R_local = np.zeros((N, 24, 3, 3), dtype=np.float64)
        for j in range(24):
            R_local[:, j] = Rotation.from_rotvec(pose72[:, j * 3: j * 3 + 3]).as_matrix()
        root_off = np.fromfile(root_path, dtype=np.float32).reshape(-1, 3) if root_path.exists() else np.zeros((N, 3), dtype=np.float32)
        fps = 30.0
    else:
        world_xyz, vis, fps = extract_mediapipe_pose(vpath, Path(args.model), args.max_frames)
        pose72, root_off, R_local = retarget_mp33_to_smpl24(world_xyz, vis, fps)
        pose72.tofile(bin_path)
        root_off.astype(np.float32).tofile(root_path)

    graph = build_and_optimize_motion_graph(pose72, R_local, fps, args.name)
    render_graph_vis(graph, pose72, Path(args.vis_out))
    del graph["_D"]
    del graph["_Z"]
    graph["root_bin"] = root_path.name

    graph_path = out_dir / f"{args.name}_graph.json"
    graph_path.write_text(json.dumps(graph, indent=2))
    print(json.dumps({
        "ok": True,
        "frames": graph["frames"],
        "fps": graph["fps"],
        "bin": str(bin_path),
        "graph_json": str(graph_path),
        "vis_png": str(args.vis_out),
        "stats": graph["stats"],
    }, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
