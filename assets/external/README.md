# External models (not redistributable)

The photo → character pipeline needs these files. Each one needs its own registration or licence, so download them
yourself. To keep them elsewhere, set `CC_EXTERNAL_DIR`, or point to each item with the variable listed below (see
`pipeline/cc_paths.py`).

```
assets/external/
├── flame/                          CC_FLAME_DIR
│   ├── generic_model.pkl           FLAME 2020: register at https://flame.is.tue.mpg.de (non-commercial licence)
│   ├── female_model.pkl
│   ├── male_model.pkl
│   ├── landmark_embedding.npy      from the FLAME / MICA release (FLAME2020/landmark_embedding.npy)
│   └── FLAME_masks.pkl             FLAME vertex masks (FLAME_masks.zip on the FLAME site)
├── mediapipe/                      CC_FACE_LANDMARKER
│   └── face_landmarker_v2_with_blendshapes.task
├── face-parsing.PyTorch/           CC_FACE_PARSING_DIR
│   └── res/cp/79999_iter.pth       BiSeNet face-parsing weights
├── gnm/                            optional dense landmarks of the front photo (without them eyes and mouth fit less closely)
│   └── glr_head_small.tflite       CC_GNM_LANDMARKS
├── mica/                           optional identity prior (without it the fit starts at the mean face)
│   ├── src/                        CC_MICA_SRC      checkout of https://github.com/Zielon/MICA (models/arcface.py, ...)
│   ├── mica.tar                    CC_MICA_WEIGHTS  pretrained MICA checkpoint (README link of the MICA repository)
│   └── scrfd_10g_bnkps.onnx        CC_MICA_SCRFD    face detector from insightface's antelopev2 pack
└── ear_research/src/               CC_EAR_RESEARCH_SRC (optional; without it the FLAME ears are kept)
```

- **MediaPipe Face Landmarker**: `face_landmarker_v2_with_blendshapes.task`, linked from
  https://developers.google.com/mediapipe/solutions/vision/face_landmarker as `face_landmarker.task`. Save it under
  this name.
- **GNM landmarks (optional)**: save `model.tflite` (33 MB) of https://huggingface.co/google/glr-v4, folder
  `v4_0/tflite/glr_head_small`, as `gnm/glr_head_small.tflite`, and `pip install ai-edge-litert`. Apache 2.0.
- **BiSeNet face parsing**: `git clone https://github.com/zllrunning/face-parsing.PyTorch` into this folder. Download
  `79999_iter.pth` from the repository's README link into `res/cp/`.
- **FLAME**: registration is required. FLAME 2020 is non-commercial and may not be redistributed. For commercial use,
  FLAME 2023 Open (CC BY 4.0) is available from the same site.
- **Real-scan ears (optional)**: the AE-SSM ear-attachment code (`aessm.py`, `aeshell.py`, `er2_attach.py`,
  `er1_common.py` and its data). It is a separate research project and not part of this repository.
- **MICA identity prior (optional)**: clone https://github.com/Zielon/MICA into `mica/src`, download `mica.tar` from its
  README and take `scrfd_10g_bnkps.onnx` from insightface's `antelopev2` model pack. MICA's code and checkpoint are under the
  Max Planck non-commercial research licence (no commercial, surveillance or military use) and its ArcFace backbone
  was initialised from a Glint360K-trained model; do not redistribute them. Install it in the same `external/` folder that holds `flame/`: the first asset layer
  (`FB_ASSET_ROOT`, then `../CharacterCreatorAssets/assets`, then this repository) that has an `external/` folder is used
  for every item, so a `mica/` folder here is ignored when a sibling `CharacterCreatorAssets` exists; a build then records
  `MICA assets not installed` under `identity_prior`. It runs on the CPU with the project's torch and onnxruntime; `loguru` is optional.
