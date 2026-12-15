"""Where the pipeline finds its data.

Code and outputs are resolved relative to the repository, so a checkout works wherever it is cloned. Runtime assets
are looked up through the same layers as the editor (``asset_layers``): FB_ASSET_ROOT, the sibling
CharacterCreatorAssets checkout, then the repository's own ``assets/``. External models and datasets that cannot be
redistributed live under ``assets/external`` (see ``assets/external/README.md``); every location can be overridden
with an environment variable.
"""
from __future__ import annotations

import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]                 # repository root
ASSETS = ROOT / "assets"                                   # the repository's own layer (fonts, README stubs, a restored copy)
OUTPUT = ROOT / "artifacts"                                # build outputs (git-ignored)


def asset_layers() -> list[Path]:
    """Runtime asset folders in the editor's order (cc::assets): FB_ASSET_ROOT (os.pathsep list; a folder or its
    parent containing assets/), the sibling CharacterCreatorAssets checkout, then the repository's assets/."""
    layers = []
    for r in filter(None, os.environ.get("FB_ASSET_ROOT", "").split(os.pathsep)):
        r = Path(r)
        layers.append(r / "assets" if (r / "assets").is_dir() else r)
    layers += [ROOT.parent / "CharacterCreatorAssets" / "assets", ASSETS]
    return [l for l in layers if l.is_dir()]


def asset(rel: str | os.PathLike) -> Path:
    """First layer that has ``rel`` (a path below assets/); the repository path when none does, so errors name it."""
    for layer in asset_layers():
        if (layer / rel).exists():
            return layer / rel
    return ASSETS / rel


EXTERNAL = Path(os.environ.get("CC_EXTERNAL_DIR", asset("external")))

# FLAME 2020 (https://flame.is.tue.mpg.de): generic/female/male_model.pkl, landmark_embedding.npy, FLAME_masks.pkl
FLAME_DIR = Path(os.environ.get("CC_FLAME_DIR", EXTERNAL / "flame"))
# MediaPipe Face Landmarker (https://developers.google.com/mediapipe/solutions/vision/face_landmarker)
FACE_LANDMARKER = Path(os.environ.get("CC_FACE_LANDMARKER", EXTERNAL / "mediapipe" / "face_landmarker_v2_with_blendshapes.task"))
POSE_LANDMARKER = Path(os.environ.get("CC_POSE_LANDMARKER", asset("models/pose_landmarker_full.task")))
# BiSeNet face parsing (https://github.com/zllrunning/face-parsing.PyTorch) with res/cp/79999_iter.pth
FACE_PARSING_DIR = Path(os.environ.get("CC_FACE_PARSING_DIR", EXTERNAL / "face-parsing.PyTorch"))
# Optional: AE-SSM real-scan ear research code (real_ears.py); without it the FLAME ears are kept
EAR_RESEARCH_SRC = Path(os.environ.get("CC_EAR_RESEARCH_SRC", EXTERNAL / "ear_research" / "src"))
# Optional: scanned base head for skin micro-detail (scan_wrap.py / scan_detail_bake.py)
SCAN_HEAD_DIR = Path(os.environ.get("CC_SCAN_HEAD_DIR", asset("third_party/scanstore_female_head")))


def flame_model(name: str) -> Path:
    """FLAME model pickle: generic_model.pkl / female_model.pkl / male_model.pkl"""
    return FLAME_DIR / name
