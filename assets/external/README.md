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
└── ear_research/src/               CC_EAR_RESEARCH_SRC (optional; without it the FLAME ears are kept)
```

- **MediaPipe Face Landmarker**: `face_landmarker_v2_with_blendshapes.task`, linked from
  https://developers.google.com/mediapipe/solutions/vision/face_landmarker as `face_landmarker.task`. Save it under
  this name.
- **BiSeNet face parsing**: `git clone https://github.com/zllrunning/face-parsing.PyTorch` into this folder. Download
  `79999_iter.pth` from the repository's README link into `res/cp/`.
- **FLAME**: registration is required. FLAME 2020 is non-commercial and may not be redistributed. For commercial use,
  FLAME 2023 Open (CC BY 4.0) is available from the same site.
- **Real-scan ears (optional)**: the AE-SSM ear-attachment code (`aessm.py`, `aeshell.py`, `er2_attach.py`,
  `er1_common.py` and its data). It is a separate research project and not part of this repository.
