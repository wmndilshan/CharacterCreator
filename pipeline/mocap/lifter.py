"""2D-to-3D lifter: a small temporal convolution network (after VideoPose3D, Pavllo et al. 2019) that sees about one
second of 2D landmarks and predicts the body's 3D landmarks in camera coordinates.

Why: MediaPipe's own 3D landmarks get the depth side of a limb wrong 15-40% of the time (a thigh forward or back, a
forearm towards or away from the camera), and the solver cannot recover depth that its 3D input gets wrong. The 2D
landmarks are accurate; a model that has seen how people move (CMU motion capture, cmu.py) resolves the depth from them
and from their motion over time.

Training data is made on the fly: CMU takes on the SMPL body (mean and random shapes) -> the MediaPipe landmarks as SMPL
joints and surface points (solve.MARKERS) -> random cameras (all around, -10..45 degrees pitch, 2.5-8 m, focal 0.7-1.8 x
image size) -> 2D with MediaPipe-like noise, outliers and dropped points. CPU training, a few minutes per epoch.

    python -m mocap.lifter make     # landmark tracks of every converted CMU take (artifacts/datasets/lifter_data.npz)
    python -m mocap.lifter train    # -> artifacts/models/lifter.pt (not committed: it is derived from SMPL)
"""
from __future__ import annotations

import argparse
import json
import sys
import time
from pathlib import Path

import numpy as np
import torch
from torch import nn

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from cc_paths import OUTPUT  # noqa: E402

LM = [0, 7, 8, 11, 12, 13, 14, 15, 16, 19, 20, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32]   # MediaPipe ids used
K = len(LM)
HALF = 13                                     # receptive field 2*HALF+1 = 27 frames (0.9 s at 30 fps)
DATA = OUTPUT / "datasets" / "lifter_data.npz"
MODEL = OUTPUT / "models" / "lifter.pt"
FLIP = [LM.index(i) for i in [0, 8, 7, 12, 11, 14, 13, 16, 15, 20, 19, 24, 23, 26, 25, 28, 27, 30, 29, 32, 31]]


class Lifter(nn.Module):
    def __init__(self, ch: int = 256, drop: float = 0.15):
        super().__init__()
        self.inp = nn.Sequential(nn.Conv1d(K * 3, ch, 3, dilation=1), nn.BatchNorm1d(ch), nn.ReLU(), nn.Dropout(drop))
        self.blocks = nn.ModuleList()
        for d in (3, 9):
            self.blocks.append(nn.Sequential(nn.Conv1d(ch, ch, 3, dilation=d), nn.BatchNorm1d(ch), nn.ReLU(), nn.Dropout(drop),
                                             nn.Conv1d(ch, ch, 1), nn.BatchNorm1d(ch), nn.ReLU(), nn.Dropout(drop)))
        self.out = nn.Conv1d(ch, K * 3, 1)

    def forward(self, x):                      # x [B, K*3, T] -> [B, K*3, T - 26]
        x = self.inp(x)
        for b, d in zip(self.blocks, (3, 9)):
            x = b(x) + x[:, :, d: x.shape[2] - d]    # the dilated conv trims d frames each side
        return self.out(x)


def normalise_2d(uv: np.ndarray, vis: np.ndarray):
    """uv [N, K, 2] pixels, vis [N, K] -> [N, K, 3] centred on the hips and scaled by the take's torso size"""
    hip = 0.5 * (uv[:, LM.index(23)] + uv[:, LM.index(24)])
    sh = 0.5 * (uv[:, LM.index(11)] + uv[:, LM.index(12)])
    ok = (vis[:, LM.index(23)] > 0.5) & (vis[:, LM.index(11)] > 0.5)
    torso = np.linalg.norm(sh - hip, axis=1)
    s = float(np.median(torso[ok])) if ok.any() else float(np.median(torso) + 1e-6)
    x = (uv - hip[:, None]) / max(s, 1e-6)
    x = np.where(vis[..., None] > 0.5, x, 0.0)
    return np.concatenate([x, (vis[..., None] > 0.5).astype(x.dtype)], -1), s


# ---------------------------------------------------------------------------------------------------------------- data
def make_data(src: Path, out: Path, shapes_per_take: int = 2) -> None:
    from .body import Body, aa_to_mat
    from .solve import MARKERS, Model
    rng = np.random.default_rng(0)
    files = sorted(src.glob("*.npz"))
    seqs, names = [], []
    bodies = [Body(np.zeros(10))] + [Body(rng.normal(0, 1.0, 10).clip(-2.5, 2.5)) for _ in range(5)]
    models = [Model(b) for b in bodies]
    t0 = time.time()
    for i, f in enumerate(files):
        z = np.load(f)
        R = aa_to_mat(z["pose72"].astype(np.float64))
        root = z["root"].astype(np.float64)
        for k in range(shapes_per_take):
            m = models[0 if k == 0 else 1 + rng.integers(len(models) - 1)]
            with torch.no_grad():
                G, P = m.fk(torch.tensor(R))
                X = m.markers(G, P).numpy()[:, LM]
            seqs.append((X + root[:, None]).astype(np.float32))
            names.append(f"{f.stem}#{k}")
        if i % 100 == 0:
            print(i, len(files), f"{time.time() - t0:.0f}s", flush=True)
    lens = np.array([len(s) for s in seqs])
    np.savez(out, X=np.concatenate(seqs), lens=lens, names=np.array(names))
    print("frames", int(lens.sum()), "takes", len(seqs))


def _look_at(C, T, roll):
    f = T - C
    f /= np.linalg.norm(f)
    r = np.cross(f, np.array([0.0, 1.0, 0.0]))
    r /= np.linalg.norm(r)
    d = np.cross(f, r)
    c, s = np.cos(roll), np.sin(roll)
    return np.stack([c * r + s * d, -s * r + c * d, f])        # rows: right, down, forward


class Windows:
    """random camera views of random windows of the landmark tracks"""

    def __init__(self, X, lens, takes, rng):
        self.X, self.rng = X, rng
        starts = np.concatenate([[0], np.cumsum(lens)[:-1]])
        T = 2 * HALF + 1
        self.idx = np.concatenate([np.arange(starts[t], starts[t] + lens[t] - T + 1) for t in takes if lens[t] >= T])

    def batch(self, B: int):
        rng = self.rng
        T = 2 * HALF + 1
        s = rng.choice(self.idx, B)
        W = self.X[s[:, None] + np.arange(T)[None]].astype(np.float64)     # [B, T, K, 3] world
        m = rng.random(B) < 0.5                                            # mirror: x -> -x, swap left/right
        W[m] = W[m][:, :, FLIP] * np.array([-1.0, 1.0, 1.0])
        c = W[:, HALF, 11:13].mean(1)                                       # hips of the centre frame (LM 23, 24)
        yaw, pitch = rng.uniform(0, 2 * np.pi, B), np.radians(rng.uniform(-10, 45, B))
        dist = rng.uniform(2.5, 8.0, B)
        tp = np.stack([c[:, 0], rng.uniform(0.5, 1.3, B), c[:, 2]], 1) + rng.normal(0, 0.15, (B, 3))
        C = tp + dist[:, None] * np.stack([np.sin(yaw) * np.cos(pitch), np.sin(pitch), np.cos(yaw) * np.cos(pitch)], 1)
        fw = tp - C
        fw /= np.linalg.norm(fw, axis=1, keepdims=True)
        r = np.cross(fw, np.array([0.0, 1.0, 0.0]))
        r /= np.linalg.norm(r, axis=1, keepdims=True)
        d = np.cross(fw, r)
        roll = np.radians(rng.normal(0, 3, B))[:, None]
        Rc = np.stack([np.cos(roll) * r + np.sin(roll) * d, -np.sin(roll) * r + np.cos(roll) * d, fw], 1)   # rows
        Xc = np.einsum("bij,btkj->btki", Rc, W - C[:, None, None])
        z = np.clip(Xc[..., 2:3], 0.3, None)
        f = rng.uniform(0.7, 1.8, B)[:, None, None, None] * 1000.0
        uv = f * Xc[..., :2] / z
        # MediaPipe-like noise: jitter, a few outliers, dropped points
        scale = np.median(np.linalg.norm(0.5 * (uv[:, :, 3] + uv[:, :, 4]) - 0.5 * (uv[:, :, 11] + uv[:, :, 12]), axis=-1), axis=1)
        uv += rng.normal(0, 1, uv.shape) * (rng.uniform(0.005, 0.03, B) * scale)[:, None, None, None]
        out = rng.random((B, T, K)) < 0.02
        uv[out] += rng.normal(0, 1, (int(out.sum()), 2)) * np.repeat(scale, out.reshape(B, -1).sum(1))[:, None] * 0.25
        vis = (rng.random((B, T, K)) >= rng.uniform(0, 0.08, B)[:, None, None]).astype(np.float64)
        inp = np.stack([normalise_2d(uv[i], vis[i])[0] for i in range(B)])
        hc = 0.5 * (Xc[:, HALF, 11] + Xc[:, HALF, 12])
        tgt = Xc[:, HALF] - hc[:, None]
        return (torch.tensor(inp.reshape(B, T, K * 3).transpose(0, 2, 1), dtype=torch.float32),
                torch.tensor(tgt.reshape(B, K * 3), dtype=torch.float32))


def train(epochs: int = 12, steps: int = 600, B: int = 256, out: Path = MODEL, holdout: str = "") -> None:
    z = np.load(DATA)
    X, lens, names = z["X"], z["lens"], z["names"]
    subj = np.array([n.split("_")[0] for n in names])
    hold = set(holdout.split(",")) if holdout else {s for s in sorted(set(subj)) if int(s) % 9 == 0}
    tr_t = [i for i in range(len(lens)) if subj[i] not in hold]
    va_t = [i for i in range(len(lens)) if subj[i] in hold]
    rng = np.random.default_rng(1)
    tr, va = Windows(X, lens, tr_t, rng), Windows(X, lens, va_t, np.random.default_rng(2))
    vx, vy = va.batch(2048)
    net = Lifter()
    opt = torch.optim.AdamW(net.parameters(), lr=1e-3, weight_decay=1e-4)
    sched = torch.optim.lr_scheduler.OneCycleLR(opt, 2e-3, total_steps=epochs * steps)
    print(json.dumps(dict(train_windows=len(tr.idx), val_windows=len(va.idx), holdout=sorted(hold))), flush=True)
    best = 1e9
    for ep in range(epochs):
        net.train()
        t0, tot = time.time(), 0.0
        for _ in range(steps):
            x, y = tr.batch(B)
            p = net(x)[:, :, 0]
            loss = (p - y).reshape(B, K, 3).norm(dim=-1).mean()
            opt.zero_grad()
            loss.backward()
            opt.step()
            sched.step()
            tot += float(loss)
        net.eval()
        with torch.no_grad():
            pv = net(vx)[:, :, 0].reshape(-1, K, 3)
            yv = vy.reshape(-1, K, 3)
            mpjpe = float((pv - yv).norm(dim=-1).mean()) * 1000
            dz = float((pv[..., 2] - yv[..., 2]).abs().mean()) * 1000
        print(json.dumps(dict(epoch=ep, train_mm=round(tot / steps * 1000, 1), val_mm=round(mpjpe, 1), val_depth_mm=round(dz, 1),
                              s=round(time.time() - t0))), flush=True)
        if mpjpe < best:
            best = mpjpe
            out.parent.mkdir(parents=True, exist_ok=True)
            torch.save({"state": net.state_dict(), "lm": LM, "half": HALF, "val_mm": mpjpe, "holdout": sorted(hold)}, out)


_NET = {}


def available(path: Path = MODEL) -> bool:
    return Path(path).is_file()


def lift(img: np.ndarray, vis: np.ndarray, path: Path = MODEL) -> np.ndarray:
    """tracked image landmarks [N, 33, 2] px and visibility [N, 33] -> [N, 33, 3] camera-frame 3D (x right, y down,
    z away from the camera), hips at 0; landmarks the lifter does not predict are 0"""
    key = str(path)
    if key not in _NET:
        ck = torch.load(path, map_location="cpu", weights_only=False)
        net = Lifter()
        net.load_state_dict(ck["state"])
        net.eval()
        _NET[key] = net
    net = _NET[key]
    x, _ = normalise_2d(img[:, LM], vis[:, LM])
    N = len(x)
    xp = np.concatenate([np.repeat(x[:1], HALF, 0), x, np.repeat(x[-1:], HALF, 0)])
    with torch.no_grad():
        y = net(torch.tensor(xp.reshape(1, -1, K * 3).transpose(0, 2, 1), dtype=torch.float32))[0].numpy().T.reshape(N, K, 3)
    out = np.zeros((N, 33, 3))
    out[:, LM] = y
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["make", "train"])
    ap.add_argument("--src", default=str(OUTPUT / "datasets" / "cmu_smpl"))
    ap.add_argument("--epochs", type=int, default=12)
    ap.add_argument("--steps", type=int, default=600)
    ap.add_argument("--holdout", default="")
    a = ap.parse_args()
    if a.cmd == "make":
        make_data(Path(a.src), DATA)
    else:
        train(a.epochs, a.steps, holdout=a.holdout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
