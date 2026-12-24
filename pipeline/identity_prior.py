#!/usr/bin/env python3
"""Learned identity prior for the photo fit: MICA (Zielon et al., ECCV 2022, "Towards Metrical Reconstruction of
Human Faces") run on the CPU, written as a cc_identity_prior_v1 JSON for photo_to_character.py --identity-prior.

MICA maps an ArcFace identity embedding of the face to 300 FLAME-2020 generic shape coefficients. ArcFace is trained
to ignore pose, expression and lighting, so its estimate is stable across photos and carries the shape cues 68 sparse
landmarks miss (nose, brow ridge, chin depth). The landmark fit then starts at it and is regularised toward it.

Test-time path only (no insightface package; SCRFD decoding and the ArcFace similarity crop are re-implemented with
insightface's constants): SCRFD-10G-BNKPS face + 5 keypoints -> 112 px ArcFace crop -> MICA's iResNet-100 ArcFace
-> L2 normalise -> MICA's mapping MLP -> shape[300]. MICA's own network classes are imported from its checkout.

Not redistributable research assets (MPG non-commercial licence for MICA; FLAME licence), all optional:
  CC_MICA_SRC      MICA source checkout (https://github.com/Zielon/MICA)        default assets/external/mica/src
  CC_MICA_WEIGHTS  mica.tar (MICA README link)                                    default assets/external/mica/mica.tar
  CC_MICA_SCRFD    scrfd_10g_bnkps.onnx (insightface antelopev2)                  default assets/external/mica/scrfd_10g_bnkps.onnx
Missing assets or a failure are reported, never raised into the build: the fit then uses the mean-face prior.

Several photos (CC_IDENTITY_FUSION=on, the default): the front photo, its mirror image and any --extra photo with its
mirror are fused into one embedding before decoding (identity_fusion.py). CC_IDENTITY_FUSION=off uses the front photo
alone, exactly as before phase 12.

usage: identity_prior.py <image> <out.json> [--extra <name> <yaw_deg> <image>]...     (exit 0 = prior written; 3 = assets missing; 4 = no face; 1 = error)
"""
from __future__ import annotations

import functools
import json
import os
import sys
import time
from pathlib import Path

# numerical execution contract (numerics.py): fixed before the numerical libraries load
sys.path.insert(0, str(Path(__file__).resolve().parent))
import numerics  # noqa: E402
numerics.configure(strict=__name__ == "__main__")   # strict when run as a program
import cv2  # noqa: E402
import numpy as np  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent))
from cc_paths import EXTERNAL   # noqa: E402

MICA_SRC = Path(os.environ.get("CC_MICA_SRC", EXTERNAL / "mica" / "src"))
MICA_WEIGHTS = Path(os.environ.get("CC_MICA_WEIGHTS", EXTERNAL / "mica" / "mica.tar"))
MICA_SCRFD = Path(os.environ.get("CC_MICA_SCRFD", EXTERNAL / "mica" / "scrfd_10g_bnkps.onnx"))
ARCFACE_DST = np.array([[38.2946, 51.6963], [73.5318, 51.5014], [56.0252, 71.7366],
                        [41.5493, 92.3655], [70.7299, 92.2041]], dtype=np.float32)
MIN_DET_SCORE = 0.5
RETRY_BORDER = 0.25         # border of the second detection attempt, as a fraction of the longer image side
FUSION = os.environ.get("CC_IDENTITY_FUSION", "on") != "off"


def missing_assets() -> list[str]:
    need = {"MICA source (CC_MICA_SRC)": MICA_SRC / "models" / "arcface.py",
            "MICA weights (CC_MICA_WEIGHTS)": MICA_WEIGHTS, "SCRFD detector (CC_MICA_SCRFD)": MICA_SCRFD}
    return [k for k, p in need.items() if not Path(p).is_file()]


@functools.lru_cache(maxsize=1)
def _scrfd_session(path: str, threads: int):
    import onnxruntime as ort
    so = ort.SessionOptions()
    so.intra_op_num_threads = threads
    return ort.InferenceSession(path, so, providers=["CPUExecutionProvider"])


def scrfd_faces(img: np.ndarray, size: int = 640) -> list:
    """insightface SCRFD-10G-BNKPS (3 strides, 2 anchors per cell, 5 keypoints): every face NMS keeps, as
    (box xyxy, score, kps 5x2 [image-left eye, image-right eye, nose, mouth left, mouth right]), largest first"""
    sess = _scrfd_session(str(MICA_SCRFD), numerics.requested_threads())
    h, w = img.shape[:2]
    sc = size / max(h, w)
    nh, nw = int(round(h * sc)), int(round(w * sc))
    canvas = np.zeros((size, size, 3), np.uint8)
    canvas[:nh, :nw] = cv2.resize(img, (nw, nh))
    blob = cv2.dnn.blobFromImage(canvas, 1.0 / 128, (size, size), (127.5, 127.5, 127.5), swapRB=True)
    outs = sess.run(None, {sess.get_inputs()[0].name: blob})
    boxes, scores, kpss = [], [], []
    for i, s in enumerate((8, 16, 32)):
        score = outs[i].reshape(-1)
        keep = score >= MIN_DET_SCORE
        n = size // s
        ctr = np.repeat(np.stack(np.mgrid[:n, :n][::-1], axis=-1).reshape(-1, 2).astype(np.float32) * s, 2, axis=0)[keep]
        bb = outs[i + 3].reshape(-1, 4)[keep] * s
        kp = outs[i + 6].reshape(-1, 5, 2)[keep] * s
        boxes.append(np.concatenate([ctr - bb[:, :2], ctr + bb[:, 2:]], 1))
        kpss.append(ctr[:, None] + kp)
        scores.append(score[keep])
    scores = np.concatenate(scores)
    if not len(scores):
        return []
    boxes, kpss = np.concatenate(boxes) / sc, np.concatenate(kpss) / sc
    # NMS as insightface (IoU 0.4): each face keeps its highest-scoring anchor; a portrait = the largest face left
    area = (boxes[:, 2] - boxes[:, 0]) * (boxes[:, 3] - boxes[:, 1])
    keep, order = [], list(np.argsort(-scores))
    while order:
        i = order.pop(0)
        keep.append(i)
        xx0 = np.maximum(boxes[i, 0], boxes[order, 0]); yy0 = np.maximum(boxes[i, 1], boxes[order, 1])
        xx1 = np.minimum(boxes[i, 2], boxes[order, 2]); yy1 = np.minimum(boxes[i, 3], boxes[order, 3])
        inter = np.clip(xx1 - xx0, 0, None) * np.clip(yy1 - yy0, 0, None)
        iou = inter / (area[i] + area[order] - inter + 1e-9)
        order = [j for j, o in zip(order, iou) if o <= 0.4]
    keep.sort(key=lambda k: -area[k])
    return [(boxes[k], float(scores[k]), kpss[k]) for k in keep]


def scrfd_detect(img: np.ndarray, size: int = 640):
    """best face for a portrait (the largest NMS keeps) as (box, score, kps), or None"""
    faces = scrfd_faces(img, size)
    return faces[0] if faces else None


def arcface_crop(img: np.ndarray, kps: np.ndarray) -> np.ndarray:
    """insightface face_align.norm_crop at 112 px: similarity transform of the 5 keypoints onto the ArcFace template"""
    from skimage.transform import SimilarityTransform
    t = SimilarityTransform()
    t.estimate(np.asarray(kps, np.float32), ARCFACE_DST)
    return cv2.warpAffine(img, t.params[0:2], (112, 112), borderValue=0.0)


def detect_portrait(img: np.ndarray):
    """scrfd_detect, and when nothing is found once more with a border around the picture: SCRFD misses a face that
    fills about 70 % or more of the frame (close selfies, tight headshots). Returns (detection or None, bordered?)"""
    det = scrfd_detect(img)
    if det is not None:
        return det, False
    d = int(RETRY_BORDER * max(img.shape[:2]))
    det = scrfd_detect(cv2.copyMakeBorder(img, d, d, d, d, cv2.BORDER_CONSTANT))
    if det is None:
        return None, True
    box, score, kps = det
    return (box - d, score, kps - d), True


def _mappable(path) -> bool:
    """torch maps only its zip format; the older one is read whole"""
    import zipfile
    return zipfile.is_zipfile(path)


class Mica:
    """MICA's two networks, loaded once: ArcFace crop -> raw 512-D embedding, unit embedding -> 300 shape coefficients"""

    def __init__(self):
        import torch
        torch.set_num_threads(numerics.requested_threads())
        try:                                   # MICA's modules log through loguru; a stub keeps it optional
            import loguru  # noqa: F401
        except ImportError:
            import logging
            import types
            sys.modules["loguru"] = types.SimpleNamespace(logger=logging.getLogger("mica"))
        sys.path.insert(0, str(MICA_SRC))
        from models.arcface import Arcface
        from models.generator import MappingNetwork
        ck = torch.load(MICA_WEIGHTS, map_location="cpu", weights_only=False, mmap=_mappable(MICA_WEIGHTS))   # 500 MB, half of it unused here
        self.torch = torch
        self.arc = Arcface().eval()
        self.arc.load_state_dict(ck["arcface"])
        # the published weights hold ~5 million denormals (< 1.2e-38): too small to change any float32 result, but the
        # CPU handles them in microcode. Zeroing them makes a photo take ~0.7 s instead of ~6 s, bit-identical output.
        tiny = torch.finfo(torch.float32).tiny
        with torch.no_grad():
            for w in self.arc.parameters():
                w[w.abs() < tiny] = 0.0
        self.mapping = MappingNetwork(512, 300, 300, hidden=3).eval()
        self.mapping.load_state_dict({k[len("regressor."):]: v for k, v in ck["flameModel"].items() if k.startswith("regressor.")})
        del ck

    def embed(self, crop112: np.ndarray):
        blob = cv2.dnn.blobFromImages([crop112], 1.0 / 127.5, (112, 112), (127.5, 127.5, 127.5), swapRB=True)
        with self.torch.no_grad():
            return self.arc(self.torch.from_numpy(blob))

    def decode(self, feat) -> np.ndarray:
        with self.torch.no_grad():
            return self.mapping(feat)[0].numpy().astype(np.float64)

    def shape(self, crop112: np.ndarray) -> np.ndarray:
        return self.decode(self.torch.nn.functional.normalize(self.embed(crop112)))


def photo_embeddings(mica: Mica, img: np.ndarray) -> list[np.ndarray]:
    """raw embeddings of a photo and of its mirror image (each detected and aligned on its own); [] without a face"""
    out = []
    for im in (img, np.ascontiguousarray(img[:, ::-1])):
        det, _ = detect_portrait(im)
        if det is not None:
            out.append(mica.embed(arcface_crop(im, det[2]))[0].numpy())
    return out


def fused_shape(mica: Mica, front: np.ndarray, extras: list) -> tuple[np.ndarray, dict]:
    """extras: [(name, yaw_deg, path)]; an unreadable or faceless extra photo is reported, never an error"""
    import hashlib
    import identity_fusion as fus
    rows = []
    for name, yaw, path in extras:
        img = cv2.imread(str(path))
        rows.append({"name": name, "yaw_deg": yaw, "embeddings": photo_embeddings(mica, img) if img is not None else [],
                     "digest": hashlib.sha256(img.tobytes()).hexdigest() if img is not None else None})
    u, rep = fus.fuse(photo_embeddings(mica, front), rows)
    return mica.decode(mica.torch.from_numpy(u[None].astype(np.float32))), rep


def estimate(image: Path, out_json: Path, extras: list | None = None) -> int:
    t0 = time.time()
    miss = missing_assets()
    if miss:
        print("identity prior: assets missing: " + ", ".join(miss), file=sys.stderr)
        return 3
    img = cv2.imread(str(image))
    if img is None:
        print(f"identity prior: cannot read {image}", file=sys.stderr)
        return 1
    det, bordered = detect_portrait(img)
    if det is None:
        print("identity prior: no face detected", file=sys.stderr)
        return 4
    box, score, kps = det
    t1 = time.time()
    fusion = None
    mica = Mica()
    if FUSION:
        shape, fusion = fused_shape(mica, img, extras or [])
    else:
        shape = mica.shape(arcface_crop(img, kps))
    st = MICA_WEIGHTS.stat()
    out = {"schema": "cc_identity_prior_v1", "model": "generic_flame2020", "shape": shape.tolist(),
           "source": "MICA (Zielon et al. 2022), CPU test-time path, pipeline/identity_prior.py",
           "weights": {"file": MICA_WEIGHTS.name, "bytes": st.st_size},
           "licence": "MICA: MPG non-commercial research licence; FLAME 2020: non-commercial",
           "detection": {"score": score, "box": [float(v) for v in box], "kps": np.asarray(kps).tolist()},
           "timing_s": {"detect": round(t1 - t0, 3), "infer": round(time.time() - t1, 3)}}
    if bordered:
        out["detection"]["retried_with_border"] = True
    if fusion is not None:
        out["fusion"] = fusion
    Path(out_json).write_text(json.dumps(out))
    n = 1 + sum(r["used"] for r in fusion["extras"]) if fusion else 1
    print(f"identity prior: MICA |shape| {np.linalg.norm(shape):.2f}, det {score:.2f}, {n} photo(s), {time.time() - t0:.1f} s", file=sys.stderr)
    return 0


def main(argv: list[str]) -> int:
    import argparse
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("image", type=Path)
    ap.add_argument("out_json", type=Path)
    ap.add_argument("--extra", nargs=3, action="append", default=[], metavar=("NAME", "YAW_DEG", "IMAGE"),
                    help="another photo of the same person, with its head yaw in degrees")
    a = ap.parse_args(argv)
    return estimate(a.image, a.out_json, [(n, float(y), p) for n, y, p in a.extra])


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
