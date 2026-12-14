"""Where the pipeline finds its data.

Everything is resolved relative to the repository, so a checkout works wherever it is cloned. External models and
datasets that cannot be redistributed live under ``assets/external`` (see ``assets/external/README.md``); every
location can be overridden with an environment variable.
"""
from __future__ import annotations

import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]                 # repository root
ASSETS = ROOT / "assets"
OUTPUT = ROOT / "artifacts"                                # build outputs (git-ignored)
EXTERNAL = Path(os.environ.get("CC_EXTERNAL_DIR", ASSETS / "external"))

# FLAME 2020 (https://flame.is.tue.mpg.de): generic/female/male_model.pkl, landmark_embedding.npy, FLAME_masks.pkl
FLAME_DIR = Path(os.environ.get("CC_FLAME_DIR", EXTERNAL / "flame"))
# MediaPipe Face Landmarker (https://developers.google.com/mediapipe/solutions/vision/face_landmarker)
FACE_LANDMARKER = Path(os.environ.get("CC_FACE_LANDMARKER", EXTERNAL / "mediapipe" / "face_landmarker_v2_with_blendshapes.task"))
POSE_LANDMARKER = Path(os.environ.get("CC_POSE_LANDMARKER", ASSETS / "models" / "pose_landmarker_full.task"))
# BiSeNet face parsing (https://github.com/zllrunning/face-parsing.PyTorch) with res/cp/79999_iter.pth
FACE_PARSING_DIR = Path(os.environ.get("CC_FACE_PARSING_DIR", EXTERNAL / "face-parsing.PyTorch"))
# Optional: AE-SSM real-scan ear research code (real_ears.py); without it the FLAME ears are kept
EAR_RESEARCH_SRC = Path(os.environ.get("CC_EAR_RESEARCH_SRC", EXTERNAL / "ear_research" / "src"))
# Optional: scanned base head for skin micro-detail (scan_wrap.py / scan_detail_bake.py)
SCAN_HEAD_DIR = Path(os.environ.get("CC_SCAN_HEAD_DIR", ASSETS / "third_party" / "scanstore_female_head"))


def flame_model(name: str) -> Path:
    """FLAME model pickle: generic_model.pkl / female_model.pkl / male_model.pkl"""
    return FLAME_DIR / name
