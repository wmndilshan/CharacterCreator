"""CMU Graphics Lab motion capture (BVH release by B. Hahne, mocap.cs.cmu.edu: free to use, not to resell) -> SMPL-24
motion on the mean body, for training the 2D-to-3D lifter (lifter.py) and for more ground-truth benchmark takes.

    python -m mocap.cmu convert [--src artifacts/datasets/cmu-mocap/data] [--out artifacts/datasets/cmu_smpl]

Each BVH is resampled to 30 fps and fitted: SMPL bone directions follow the CMU bone directions (pelvis, spine, neck,
clavicles, arms, hands, legs, feet) inside the editor's joint limits; knees and elbows are hinges, which also fixes the
twist of the thigh and upper arm. Output: <subject>_<trial>.npz with pose72 (axis-angle), root (metres, mean-body scale).
The data stays outside Git."""
from __future__ import annotations

import argparse
import json
import re
import sys
import time
from pathlib import Path

import numpy as np
import torch
from scipy.spatial.transform import Rotation

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from cc_paths import OUTPUT  # noqa: E402

from .body import mat_to_aa, mean_body  # noqa: E402
from .solve import E_JOINTS, R6_JOINTS, Model, _limits, euler_mat, mat_euler_np, mat_r6, r6_mat  # noqa: E402

SRC = OUTPUT / "datasets" / "cmu-mocap" / "data"
DST = OUTPUT / "datasets" / "cmu_smpl"
# (CMU joint a, CMU joint b) -> (SMPL joint a, SMPL joint b): the bone directions that are matched
PAIRS = [("LeftUpLeg", "RightUpLeg", 1, 2), ("Hips", "Spine1", 0, 9), ("LowerBack", "Spine", 3, 6), ("Spine", "Spine1", 6, 9),
         ("Spine1", "Neck1", 9, 12), ("Neck1", "Head", 12, 15),
         ("Spine1", "LeftArm", 9, 16), ("LeftArm", "LeftForeArm", 16, 18), ("LeftForeArm", "LeftHand", 18, 20),
         ("Spine1", "RightArm", 9, 17), ("RightArm", "RightForeArm", 17, 19), ("RightForeArm", "RightHand", 19, 21),
         ("LeftUpLeg", "LeftLeg", 1, 4), ("LeftLeg", "LeftFoot", 4, 7), ("LeftFoot", "LeftToeBase", 7, 10),
         ("RightUpLeg", "RightLeg", 2, 5), ("RightLeg", "RightFoot", 5, 8), ("RightFoot", "RightToeBase", 8, 11)]
PAIR_W = {(1, 2): 2.0, (0, 9): 2.0, (16, 18): 1.5, (17, 19): 1.5, (18, 20): 1.5, (19, 21): 1.5, (1, 4): 1.5, (2, 5): 1.5,
          (4, 7): 1.5, (5, 8): 1.5}


def parse_bvh(path: Path):
    """-> names, parents, offsets [J,3], channels [(joint, kind, axis)], motion [F, C], frame_time"""
    names, parents, offsets, chans = [], [], [], []
    stack = []
    lines = path.read_text(errors="replace").splitlines()
    i = 0
    while i < len(lines):
        t = lines[i].split()
        i += 1
        if not t:
            continue
        if t[0] in ("ROOT", "JOINT"):
            names.append(t[1])
            parents.append(stack[-1] if stack else -1)
            offsets.append(None)
        elif t[0] == "End":
            names.append(None)   # end site: kept for the tree, never matched
            parents.append(stack[-1])
            offsets.append(None)
        elif t[0] == "{":
            stack.append(len(names) - 1)
        elif t[0] == "}":
            stack.pop()
        elif t[0] == "OFFSET":
            offsets[stack[-1]] = [float(v) for v in t[1:4]]
        elif t[0] == "CHANNELS":
            j = stack[-1]
            for c in t[2:]:
                chans.append((j, c[1:], c[0].lower()))
        elif t[0] == "MOTION":
            break
    nf = int(lines[i].split()[-1])
    ft = float(lines[i + 1].split()[-1])
    motion = np.loadtxt(lines[i + 2:i + 2 + nf], dtype=np.float64, ndmin=2)
    return names, np.asarray(parents), np.asarray(offsets, np.float64), chans, motion, ft


def bvh_positions(names, parents, offsets, chans, motion):
    """global joint rotations [F, J, 3, 3] and positions [F, J, 3] (BVH rotations are intrinsic, in channel order)"""
    F, J = len(motion), len(names)
    rot_order = {}
    pos = np.zeros((F, J, 3))
    rot = {j: [] for j in range(J)}
    for c, (j, kind, ax) in enumerate(chans):
        if kind == "position":
            pos[:, j, "xyz".index(ax)] = motion[:, c]
        else:
            rot[j].append((ax, c))
    for j, lst in rot.items():
        if lst:
            seq = "".join(a.upper() for a, _ in lst)
            rot_order[j] = Rotation.from_euler(seq, np.stack([motion[:, c] for _, c in lst], 1), degrees=True).as_matrix()
    G = np.zeros((F, J, 3, 3))
    P = np.zeros((F, J, 3))
    for j in range(J):
        Rl = rot_order.get(j, np.broadcast_to(np.eye(3), (F, 3, 3)))
        p = parents[j]
        if p < 0:
            G[:, j] = Rl
            P[:, j] = pos[:, j] + offsets[j]
        else:
            G[:, j] = G[:, p] @ Rl
            P[:, j] = P[:, p] + np.einsum("fab,b->fa", G[:, p], offsets[j])
    return G, P


def fit_smpl(tgt: np.ndarray, R0: np.ndarray, iters: int = 120, model: Model | None = None):
    """target SMPL bone directions [N, len(PAIRS), 3] (world) and pelvis rotation [N, 3, 3] -> R [N, 24, 3, 3]"""
    body = mean_body()
    M = model or Model(body)
    dt = torch.float64
    N = len(tgt)
    lo, hi = (torch.tensor(a, dtype=dt) for a in _limits())
    E = torch.zeros(N, len(E_JOINTS), 3, dtype=dt, requires_grad=True)
    r6i = np.tile(mat_r6(np.eye(3)), (N, len(R6_JOINTS), 1))
    r6i[:, 0] = mat_r6(R0)
    R6 = torch.tensor(r6i, dtype=dt, requires_grad=True)
    smp = [(sa, sb) for _, _, sa, sb in PAIRS]
    w = torch.tensor([PAIR_W.get(x, 1.0) for x in smp], dtype=dt)
    tgt = torch.tensor(tgt, dtype=dt)
    e_idx, r6_idx = torch.tensor(E_JOINTS), torch.tensor(R6_JOINTS)
    sa = torch.tensor([s[0] for s in smp])
    sb = torch.tensor([s[1] for s in smp])

    def build():
        R = torch.eye(3, dtype=dt).repeat(N, 24, 1, 1)
        R = R.index_put((torch.arange(N)[:, None], e_idx[None]), euler_mat(E))
        return R.index_put((torch.arange(N)[:, None], r6_idx[None]), r6_mat(R6))

    opt = torch.optim.Adam([E, R6], lr=0.03)
    for it in range(iters):
        opt.zero_grad()
        _, Pm = M.fk(build())
        d = Pm[:, sb] - Pm[:, sa]
        d = d / d.norm(dim=-1, keepdim=True).clamp_min(1e-9)
        loss = (w * ((d - tgt) ** 2).sum(-1)).mean() * 10.0
        loss = loss + 5.0 * ((torch.relu(lo - E) ** 2) + (torch.relu(E - hi) ** 2)).sum(-1).mean()
        loss = loss + 1e-3 * (E ** 2).sum(-1).mean()
        if N >= 3:
            loss = loss + 0.5 * ((E[2:] - 2 * E[1:-1] + E[:-2]) ** 2).sum(-1).mean()
        loss.backward()
        opt.step()
        if it == iters // 2:
            for g in opt.param_groups:
                g["lr"] = 0.01
    with torch.no_grad():
        R = build().numpy()
        _, Pm = M.fk(build())
        d = Pm[:, sb] - Pm[:, sa]
        d = d / d.norm(dim=-1, keepdim=True)
        err = torch.rad2deg(torch.arccos((d * tgt).sum(-1).clamp(-1, 1))).mean(0).numpy()
    return R, err


def convert(path: Path, out_dir: Path, M: Model) -> dict:
    names, parents, offsets, chans, motion, ft = parse_bvh(path)
    idx = {n: i for i, n in enumerate(names) if n}
    if any(a not in idx or b not in idx for a, b, _, _ in PAIRS):
        return dict(file=path.name, skipped="joints missing")
    step = max(1, int(round((1.0 / 30.0) / ft)))
    G0, P0 = bvh_positions(names, parents, offsets, chans, motion[:1])   # frame 0: the T-pose added to every file
    motion = motion[1::step][:1200]          # at most 40 s of a take: variety matters more than length
    if len(motion) < 20:
        return dict(file=path.name, skipped="short")
    G, P = bvh_positions(names, parents, offsets, chans, motion)
    body = mean_body()
    leg_cmu = np.linalg.norm(P0[0, idx["LeftLeg"]] - P0[0, idx["LeftUpLeg"]]) + np.linalg.norm(P0[0, idx["LeftFoot"]] - P0[0, idx["LeftLeg"]])
    leg_smpl = np.linalg.norm(body.offsets[4]) + np.linalg.norm(body.offsets[7])
    s = leg_smpl / max(leg_cmu, 1e-9)
    # each bone turns from the T-pose as its CMU parent joint does; the SMPL bone starts from its own rest direction, so
    # differences between the two skeletons' rest shapes (neck tilt, leg splay) do not become poses
    tgt = []
    for a, b, sa, sb in PAIRS:
        Q = G[:, idx[a]] @ G0[0, idx[a]].T
        d0 = body.J[sb] - body.J[sa]
        tgt.append(Q @ (d0 / np.linalg.norm(d0)))
    R0 = G[:, idx["Hips"]] @ G0[0, idx["Hips"]].T
    R, err = fit_smpl(np.stack(tgt, 1), R0, model=M)
    root = (P[:, idx["Hips"]] - P[:1, idx["Hips"]]) * s
    root[:, 1] = P[:, idx["Hips"], 1] * s       # height of the hips above the mocap floor (CMU units scaled)
    out = out_dir / (path.stem + ".npz")
    np.savez_compressed(out, pose72=mat_to_aa(R).astype(np.float32), root=root.astype(np.float32), fps=30.0)
    return dict(file=path.name, frames=len(R), dir_err_deg=round(float(err.mean()), 2), worst_pair_deg=round(float(err.max()), 2))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["convert"])
    ap.add_argument("--src", default=str(SRC))
    ap.add_argument("--out", default=str(DST))
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--match", default="", help="regex on the file name")
    ap.add_argument("--shard", default="0/1", help="i/n: this process converts every n-th file from i")
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    files = sorted(Path(a.src).rglob("*.bvh"))
    if a.match:
        files = [f for f in files if re.search(a.match, f.name)]
    if a.limit:
        files = files[:a.limit]
    np.random.default_rng(7).shuffle(files)        # any prefix of the run covers every subject
    si, sn = (int(v) for v in a.shard.split("/"))
    files = files[si::sn]
    torch.set_num_threads(2)
    M = Model(mean_body())
    log = []
    for f in files:
        if (out / (f.stem + ".npz")).exists():
            continue
        t = time.time()
        try:
            r = convert(f, out, M)
        except Exception as e:  # a broken file must not stop the batch
            r = dict(file=f.name, error=str(e)[:200])
        r["s"] = round(time.time() - t, 1)
        log.append(r)
        print(json.dumps(r), flush=True)
    (out / f"convert_log_{si}.jsonl").open("a").write("".join(json.dumps(r) + "\n" for r in log))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
