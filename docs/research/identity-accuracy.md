# Photo → 3D identity accuracy: learned prior, jaw fit, front parse

Branch `feature/deca-guided-face-detail`, base `a074dd7`. The research workspace lives outside the repository
(`../recon_research/`): scripts, rendered ground truth, logs and all build outputs. It holds no weights or photos in git.
Every number below comes from builds run with `--ears flame --scan-detail off --gender auto`, on a 4-core i5-2400 with
7.7 GB of RAM and no CUDA.

## Verdict

**LEARNED_IDENTITY_PRIOR_VERIFIED.** A MICA identity estimate used as the fit's starting point and regulariser lowers
the surface error against scanned ground truth from 1.69 to 1.09 mm (−35 %). It is better on 6 of 6 subject × view
cases, and on the held-out subject it is also better than MICA alone. The jaw fit is kept because it removes most of the
chin lengthening an open mouth used to cause. Front-only face parsing was measured as harmful and stays opt-in.

## Methods investigated

| Method | Outcome here | Why |
|---|---|---|
| MICA (Zielon et al. 2022) | **evaluated and integrated** | CPU inference works: SCRFD + ArcFace + a mapping MLP, ~6 s inference, ~11 s per build, 1.07 GB peak. Its output is FLAME-2020 generic shape: the checkpoint's template and shapedirs equal `generic_model.pkl` to 7e-9 |
| SMIRK | not run | CPU-feasible encoder (shape, expression, jaw), but the checkpoint is a separate Google Drive download and the demo needs pytorch3d. Left as follow-up for expression/jaw only |
| Pixel3DMM | blocked | needs CUDA, nvdiffrast and pytorch3d; its tracking is itself initialised from MICA; CC-BY-NC |
| RealDenseFace | blocked | FLAME 2023 plus a CUDA solver; an NVIDIA GPU is required |
| DECA / EMOCA | not run | no checkpoint present; their coarse shape is weaker than MICA's on NoW, so not prioritised |

## Evaluation protocol

1. **Scan ground truth.** Two real scanned heads, the ScanStore female head (metric) and LeePerrySmith (arbitrary
   units, eyes closed), rendered by a CPU textured rasteriser at 1024 px with a 22° field of view. Three views, front
   and ±20° yaw, give 6 test images. Error is measured NoW-style:
   - 7-landmark similarity alignment followed by trimmed ICP;
   - scan-to-reconstruction point-to-surface distance;
   - only visible surface within 95 mm of the nose tip is scored (mouth-bag and eye-socket interiors are excluded).

   ScanStore was used for tuning and LPS was held out.
2. **Synthetic jaw control.** 3 random 50-PC FLAME identities, each with the jaw opened 0, 6, 12 and 18° through FLAME
   LBS and pose correctives, rendered through the textured studio head. The neutral ground truth is exact, so the
   error is per vertex on the face mask, plus the chin-length error (landmarks 8–27).
3. **Real-photo consistency.** One person, 12 photos with different hairstyles (10 front, 2 three-quarter; private,
   kept local). The score is the spread of the neutral identity after generalised Procrustes. Lower spread is only
   meaningful together with *distinctiveness*, the distance of the mean face from the template, because a method that
   ignores the photo has zero spread.

## Results

### Scan ground truth, similarity-aligned mean surface error (mm)

| Variant | SS front | SS +20 | SS −20 | LPS front | LPS +20 | LPS −20 | Mean | Wins vs A |
|---|---|---|---|---|---|---|---|---|
| A: builder at `a074dd7` | 1.463 | 1.691 | 1.575 | 1.991 | 1.826 | 1.578 | 1.687 | — |
| B: + Workspace parse (prepare_photo_views + photo_points) | 1.695 | 1.439 | 1.581 | 2.456 | 1.977 | 1.513 | 1.777 | 2/6 |
| Front parse in the builder, cranium on | 1.785 | 1.481 | 1.581 | (parse rejected) | | | | |
| Front parse, cranium off | 1.481 | 1.483 | 1.575 | 2.271 | 1.826 | 1.448 | 1.681 | 2/6 |
| MICA alone (no fit) | 0.969 | 1.045 | 1.074 | 1.220 | 1.213 | 1.191 | 1.119 | 6/6 |
| **Prior, weight 4 (new default)** | 0.982 | 1.067 | **0.984** | 1.308 | **1.117** | **1.091** | **1.092** | **6/6** |
| Prior, weight 1 | 1.594 | 2.016 | 1.859 | 1.681 | 1.372 | 1.361 | 1.647 | 3/6 |
| Prior, weight 16 | 0.966 | 1.038 | 1.042 | 1.282 | 1.206 | 1.182 | 1.119 | 6/6 |

Notes on the table:
- Metric (rigid) error on ScanStore follows the same pattern: front 1.507 mm for A, 1.000 mm with the prior at weight 16.
- The default builder with parsing off reproduces A exactly on all 6 images. That is the regression check for the
  patched builder.

Per region, on the front views (forehead / lateral cheeks / central face / chin-jaw, mm):

| | ScanStore | LPS |
|---|---|---|
| A | 0.72 / 1.18 / 1.63 / 1.84 | 2.26 / 1.48 / 2.62 / 1.85 |
| MICA | 0.37 / 0.84 / 0.54 / 1.87 | 2.10 / 0.88 / 1.31 / 0.89 |
| Prior, weight 4 | 0.30 / 0.90 / 0.68 / 1.73 | 2.28 / 1.05 / 1.30 / 0.96 |

The gain is concentrated in the central face (nose, eyes, mouth), where landmarks constrain depth poorly. The LPS
forehead stays at about 2.3 mm in every variant, including MICA alone.

**Why the weight matters.** The landmark residual stays at 11–12 px whatever the shape. At weight 1 the fit leaves the
prior by 4.9–6.0 mm RMS to chase it, and accuracy drops below MICA alone. At weight 4 the departure is 0.7–1.7 mm, and
at weight 16 it is 0.05–0.19 mm. The weight was chosen on ScanStore, where 4 and 16 tie (1.011 vs 1.015 mm). On the
held-out LPS subject, weight 4 is the best of all variants (1.172 mm vs 1.208 for MICA alone).

### Synthetic jaw control (mean of 3 identities; face error mm / chin-length error mm)

| Jaw | A | MICA alone | Prior + jaw fit (default) | Prior, jaw fit off | Jaw fit only (no prior) |
|---|---|---|---|---|---|
| 0° | 3.52 / +3.4 | 2.31 / +2.4 | **2.21 / +2.1** | 2.21 / +2.1 | 3.52 / +3.4 |
| 6° | 3.55 / +6.1 | 2.52 / +2.7 | 2.42 / +2.4 | **2.30** / +3.6 | 3.78 / +2.9 |
| 12° | 4.10 / +7.9 | 2.55 / +2.5 | 2.49 / +2.5 | **2.43** / +4.5 | 3.89 / +3.8 |
| 18° | 4.62 / +8.8 | 2.75 / +2.5 | **2.58 / +2.7** | 2.73 / +5.5 | 3.64 / +4.7 |

- The fitted jaw tracks the truth: 0, 4.9–6.6, 10.1–14.5 and 16.9–20.3° for true 0, 6, 12 and 18°.
- With the prior, the jaw fit leaves mean face error unchanged (2.43 vs 2.42 mm) and halves the chin-length error at 12
  and 18°.
- It is gated by MediaPipe `jawOpen ≥ 0.08`, so closed-mouth photos run the old code path unchanged.

### Real photos (12 photos of one person)

> **Correction (phase 2, [identity-generalization.md](identity-generalization.md)).** The "three-quarter" crops are
> side profiles (~90° yaw): each source sheet holds a front, two profiles and a back view. MediaPipe accepted 2 of the 10
> profiles and the builder fitted them as frontal faces. Those two images caused the whole spread difference below.
> On the 10 front photos alone the spread is 0.23 (legacy), 0.26 (default) and 0.28 mm (MICA), and the table below
> should not be read as a consistency gain.

| Variant | Spread (mm) | Pairwise (mm) | Distinctiveness (mm) | Distinct / spread |
|---|---|---|---|---|
| Legacy (prior, jaw and parse off) | 1.473 | 1.831 | 2.569 | 1.74 |
| New default (MICA auto + jaw auto) | 0.727 | 1.000 | 1.256 | 1.73 |
| MICA alone | 0.440 | 0.651 | 1.248 | 2.84 |

- The default halves the spread between photos of the same person, but its distinctiveness also halves, so the ratio is
  unchanged. This is consistency evidence only, not proof of accuracy; the accuracy claim rests on the scan ground
  truth.
- 8 of the 10 profile crops (mislabelled three-quarter at the time) are rejected by MediaPipe ("No human face detected") in every variant. This is a
  limit of the existing input stage, not of this change.

## What was integrated (uncommitted at the time of writing)

| Change | Files | Default |
|---|---|---|
| Learned identity prior: `cc_identity_prior_v1` loader (validated, falls back on any error), generic → gender-basis re-expression (β by least squares plus an exact residual offset), fit initialised at and regularised toward the prior | `pipeline/photo_to_character.py` | on when a prior exists |
| `--identity-prior auto`: MICA on the front photo in a memory-capped child process (`CC_IDENTITY_PRIOR_MEM`, default 1800M); exits 3 (missing assets), 4 (no face), 75 and 137 are recorded and fall back | `pipeline/identity_prior.py`, `photo_to_character.py` | `auto` |
| Jaw rotation in the fit: FLAME LBS about the regressed jaw joint plus pose correctives; the posed mesh feeds `photo_flame_expression`, the neutral mesh stays neutral | `photo_to_character.py` | `CC_JAW_FIT=auto` |
| Shared validated front parse (Workspace crop, agreement / coverage / IOD checks) | `pipeline/photo_observations.py` | opt-in, `CC_FRONT_PARSE=on` |
| Tests | `tests/test_identity_prior.py` (exact generic and gender re-expression, short/zero prior, 8 malformed priors), `tests/test_photo_observations.py` (9) | |

Where the MICA files go and their licence are documented in [../../assets/external/README.md](../../assets/external/README.md).
The external asset root is layered (`pipeline/cc_paths.py`): when a `CharacterCreatorAssets/assets/external` folder exists,
MICA must be installed there, not in the repository's `assets/external`.

## Verification

- Python: the reconstruction-fit, photo-expression, photo-orbit, appearance, face-detail, hair-envelope, identity-prior
  and photo-observations suites pass (40 tests plus 7 subtests).
- Native editor (`--from-photo-meta`, unchanged binary): legacy, prior and prior + 18° jaw builds adopt without log
  errors. Neutral front, three-quarter and profile views and the `photo_flame` expression render. The jaw build opens
  the mouth only in PhotoMatch.
- `tests/test_photo_persistence.py` on the prior + jaw build: 13/13, including fresh-process neutral reload matching
  the original geometry.
- Production `identity_prior.py` reproduces the research inference exactly (max coefficient difference 0.0).

## Cost

| | Legacy | Default with MICA |
|---|---|---|
| Front-only build, median wall time | 22.6 s | 34.5 s (MICA child process 11.2 s median, 13.2 s max) |
| Builder peak RSS | 1.49 GB | 1.49 GB; MICA runs after it, capped, with a 1.07 GB peak |

## Limitations

- Ground truth covers 2 scanned subjects (one tuning, one held out) and 3 synthetic ones; the real-photo set is a
  single person. A larger metric benchmark (NoW or a REALY subset) was not available offline.
- Rendered inputs are cleaner than phone photos: lighting is controlled and there is no lens distortion.
- MICA's licence is non-commercial research only (Max Planck), like FLAME 2020's. Without its assets the builder behaves
  exactly as before.
- Dense UV/normal refinement (Pixel3DMM-style) was not attempted: no CUDA here.
- The front parse is kept as an opt-in research path. Its failure mode is the cranium stage moving forehead parameters
  that a front view cannot observe (about 1 cm, through the smoothness term).
