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
        cv2.imwrite(str(out / f"{view}_parsing.png"), lab)
        obs["panels"][view] = {"source": path, "mediapipe": {"detected": L is not None,
                                                             "landmarks_px": L.tolist() if L is not None else None},
                               "parse_box": list(box), "labels_present": np.unique(lab).tolist()}
        print(view, "landmarks", L is not None, "labels", np.unique(lab).tolist())
    (out / "obs.json").write_text(json.dumps(obs))


if __name__ == "__main__":
    main()
