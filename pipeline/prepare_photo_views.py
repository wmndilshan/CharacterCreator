"""Observation cache for full-frame portrait photos (test/girl): copies, BiSeNet parsing, MediaPipe landmarks.

Writes <out>/<view>.png, <view>_parsing.png and obs.json in the layout bake_skin_multisheet.py reads.
Source photos are read-only; the copies are byte-identical decodes (PNG) of the protected JPEGs.

usage: prepare_photo_views.py <out_dir> view=path [view=path ...]
"""
import json
import sys
from pathlib import Path

# numerical execution contract (numerics.py): fixed before the numerical libraries load
sys.path.insert(0, str(Path(__file__).resolve().parent))
import numerics  # noqa: E402
numerics.configure(strict=__name__ == "__main__")   # strict when run as a program
import cv2  # noqa: E402
import numpy as np  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cc_paths import ROOT, FACE_PARSING_DIR   # noqa: E402
from likeness_mp import detect  # noqa: E402

BISENET_DIR = FACE_PARSING_DIR
BISENET_W = BISENET_DIR / "res/cp/79999_iter.pth"
FLIP_PERM = [0, 1, 3, 2, 5, 4, 6, 8, 7, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18]   # swap l/r brow, eye, ear


def load_net():
    import torch
    sys.path.insert(0, str(BISENET_DIR))
    from model import BiSeNet
    net = BiSeNet(n_classes=19)
    net.load_state_dict(torch.load(BISENET_W, map_location="cpu"))
    net.eval()
    return torch, net


def parse(torch, net, bgr, box):
    x0, y0, s = box
    H, W = bgr.shape[:2]
    pad = cv2.copyMakeBorder(bgr, s, s, s, s, cv2.BORDER_REPLICATE)
    crop = cv2.cvtColor(pad[y0 + s:y0 + 2 * s, x0 + s:x0 + 2 * s], cv2.COLOR_BGR2RGB)
    mean = np.array([0.485, 0.456, 0.406], np.float32)
    std = np.array([0.229, 0.224, 0.225], np.float32)
    acc = np.zeros((19, 512, 512), np.float32)
    for flip in (False, True):
        c = crop[:, ::-1] if flip else crop
        x = cv2.resize(c, (512, 512), interpolation=cv2.INTER_AREA).astype(np.float32) / 255.0
        with torch.no_grad():
            out = net(torch.from_numpy(((x - mean) / std).transpose(2, 0, 1)[None].copy()))[0][0].numpy()
        if flip:
            out = out[FLIP_PERM][:, :, ::-1]
        e = np.exp(out - out.max(0, keepdims=True))
        acc += e / e.sum(0, keepdims=True)
    lab_c = cv2.resize(acc.argmax(0).astype(np.uint8), (s, s), interpolation=cv2.INTER_NEAREST)
    lab = np.zeros((H + 2 * s, W + 2 * s), np.uint8)
    lab[y0 + s:y0 + 2 * s, x0 + s:x0 + 2 * s] = lab_c
    return lab[s:s + H, s:s + W]


def profile_quality(lab):
    """(profile usable, number of points kept) of a side-view parse, by the profile validator"""
    import photo_points
    import profile_observations as pobs
    r = photo_points.profile_points(lab)
    if r is None or (lab == photo_points.NOSE).sum() < pobs.NOSE_MIN_AREA * np.isin(lab, photo_points.FACE).sum():
        return False, 0
    v = pobs.validate(lab, r["points"])
    return bool(v["accept"]), len(v["kept"])


def refine_profile(torch, net, bgr, lab):
    """The whole-frame parse of a profile often loses the nose, lips and chin to the background (a small, soft or
    edge-cut face), and the profile line then runs across the cheek. When the validator refuses it, parse again on
    crops around the skin that was found, with and without local contrast, and put the best face into the frame's hair
    and clothes. Returns (labels, report)."""
    ok, kept = profile_quality(lab)
    rep = {"whole_frame_accepted": ok, "crop": None}
    ys, xs = np.nonzero(lab == 1)
    if ok or len(ys) < 500:
        return lab, rep
    y0, y1 = np.percentile(ys, [1, 99])
    cx, cy, h = float(np.median(xs)), 0.5 * (y0 + y1), float(y1 - y0)
    g = cv2.cvtColor(bgr, cv2.COLOR_BGR2LAB)
    g[..., 0] = cv2.createCLAHE(2.0, (8, 8)).apply(g[..., 0])
    versions = {"contrast": cv2.cvtColor(g, cv2.COLOR_LAB2BGR), "plain": bgr}
    best = (False, kept)
    H, W = lab.shape
    base = lab
    for k in (1.35, 1.6, 2.0):
        for dx in (0.0, 0.3, -0.3):
            for name, img in versions.items():
                s = int(k * h)
                x, y = int(cx + dx * h - s / 2), int(cy - s / 2)
                t = parse(torch, net, img, (x, y, s))
                m = np.zeros((H, W), bool)
                m[max(0, y):max(0, y + s), max(0, x):max(0, x + s)] = True
                keep = np.isin(base, [14, 16, 17]) & (t == 0)          # neck, cloth and hair the crop does not see
                cand = np.where(m & ~keep, t, base).astype(np.uint8)
                q = profile_quality(cand)
                if q > best:
                    best, lab = q, cand
                    rep["crop"] = {"box": [x, y, s], "image": name, "accepted": q[0], "points": q[1]}
        if best[0]:
            break
    return lab, rep


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    torch, net = load_net()
    obs = {"panels": {}}
    for a in sys.argv[2:]:
        view, path = a.split("=", 1)
        img = cv2.imread(str(ROOT / path))
        cv2.imwrite(str(out / f"{view}.png"), img)
        L, bs = detect(img)
        H, W = img.shape[:2]
        if view != "front":   # profiles / back: parse the whole frame, a face-sized box cuts the skull off
            c = np.array([W / 2, H / 2])
            s = int(max(H, W))
        elif L is not None:
            c = L.mean(0)
            ext = max(np.ptp(L[:, 0]), np.ptp(L[:, 1]))
            s = int(ext * 2.2)
        else:   # profile/rear: centre on the upper third of the frame
            c = np.array([W / 2, H * 0.36])
            s = int(W * 0.9)
        box = (int(c[0] - s / 2), int(c[1] - s / 2), s)
        lab = parse(torch, net, img, box)
        refined = None
        if view in ("left", "right"):
            lab, refined = refine_profile(torch, net, img, lab)
            print(view, "profile parse", json.dumps(refined))
        cv2.imwrite(str(out / f"{view}_parsing.png"), lab)
        obs["panels"][view] = {"source": path, "mediapipe": {"detected": L is not None,
                                                             "landmarks_px": L.tolist() if L is not None else None},
                               "parse_box": list(box), "labels_present": np.unique(lab).tolist(), "profile_parse": refined}
        print(view, "landmarks", L is not None, "labels", np.unique(lab).tolist())
    (out / "obs.json").write_text(json.dumps(obs))


if __name__ == "__main__":
    main()
