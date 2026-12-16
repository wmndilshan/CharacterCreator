# Appearance baseline audit

Branch `feature/identity-appearance-reconstruction`, starting at `b608e83`. That commit is the unmerged
`feature/multiview-identity-reconstruction` branch, so this branch depends on it. The baseline renders are the previous
phase's `tools/subject_build_test.py` captures (`artifacts/<subject>/test/front.png`, legacy tone map).

**Caveat:** that harness hand-styled the hair per subject: written `scratch_hair` fields and colours, e.g. S2's blonde.
Its hair and beard look is therefore not an automatic baseline. The automatic start of this phase (photo build plus
`hair_init`, before any fit) is reported separately in SEVEN_SUBJECT_APPEARANCE_BENCHMARK.md. Measured numbers are local; the subject photos and renders live
under the git-ignored `artifacts/` tree.

## Method

- **Skin colour.** `tools/appearance_eval.py skin <photo> <render>` compares four facial regions: right cheek, left
  cheek, forehead and nose.
  - Regions are placed from MediaPipe landmarks and restricted to BiSeNet skin/nose labels.
  - Each region keeps its 10–90 % luminance band and takes the median in linear light.
  - It reports the CIELAB (D65) difference, CIEDE2000, the chroma ratio and the hue-angle difference.
- **Facial hair.** `pipeline/facial_hair.py` measures coverage per anatomical region on the front photo (see
  FACIAL_HAIR_SEGMENTATION.md).
- **Hair.** `pipeline/hair_analysis.py` measures the hairline and silhouette on the front and side photos (see
  HAIRLINE_RECONSTRUCTION.md).

## Skin colour error, photo vs. render (front view, mean of four regions)

| Subject | dL* | C* ratio | dh (deg) | dE00 |
|---|---:|---:|---:|---:|
| S1 | +7.1 | 0.76 | +9.6 | 7.8 |
| S2 | +9.3 | 0.65 | +17.8 | 11.0 |
| S3 | +4.5 | 0.73 | +10.4 | 6.3 |
| S4 | +1.9 | 0.67 | +8.1 | 5.8 |
| S5 | +2.4 | 0.67 | +12.1 | 6.5 |
| S6 | +7.2 | 0.93 | +10.9 | 7.6 |
| S7 | +5.2 | 0.76 | +15.4 | 8.2 |

All seven subjects show the same three errors:

- rendered skin is lighter;
- it is desaturated, keeping only 0.65–0.93 of the photo's chroma;
- its hue is rotated toward yellow by 8–18°.

Because the error is systematic, it comes from the render chain, not from a subject's texture.

## Error classes and the code paths responsible

| # | Observation | Class | Code path |
|---|---|---|---|
| 1 | Skin hue rotated toward yellow, chroma lost | Display mapping | Narkowicz ACES applied per channel in every character shader (`face_pbr.frag`, `body_skin.frag`, `eye_pbr.frag`, `garment.frag`, hair/brow/beard vertex shaders). Skin's red channel sits on the curve's shoulder while green and blue are on the steep part. |
| 2 | Rendered skin +2..+9 L* lighter | Exposure / lighting + display mapping | Rig irradiance (`applyLightingPreset`), grading, specular. See SKIN_COLOUR_CALIBRATION.md for the stage-by-stage decomposition. |
| 3 | Moustache/beard baked into the skin texture (S7, S1), then lit as skin | Texture layering | `pipeline/photo_to_character.py` `project_frontal_uv_skin`: the photo is projected wholesale, so facial hair becomes "skin albedo". |
| 4 | Beard reads grey, not dark | Beard render | `FBBeardRenderer::draw` shadow pass alpha-blends a fixed grey (0.20, 0.18, 0.19). Strokes are ~0.17 px wide at portrait distance, so per-hair alpha is ~0.2. |
| 5 | Beard extent unrelated to the subject | Beard coverage | `FBBeardRenderer::rebuild` uses only preset zone weights. Nothing measured on the photo reaches it. |
| 6 | S7's short, tapered sides and curly top render as a round, uniform shell | Hairstyle model | `fbhair/Groom.hpp`: the length field blends only side/back/top; the shell offset is uniform over the scalp, and `bulkK` grows with curl everywhere, so the sides bulge like the top. |
| 7 | Hairline not fitted | Hairstyle fit | `hairlineOffsetMm` is only ever set from presets. |
| 8 | S4's eye makeup and S7's smile not represented | Eye region / expression | No makeup layer; the comparison uses the neutral expression. |

## Facial hair on the photos (front, coverage in the beard ROI)

| Subject | coverage mean | peak region | Note |
|---|---:|---:|---|
| S1 | 0.19 | moustache 0.50 | salt and pepper |
| S2 | 0.009 | 0.03 | clean |
| S3 | 0.052 | 0.08 | clean |
| S4 | 0.038 | 0.07 | clean |
| S5 | 0.039 | 0.05 | clean |
| S6 | 0.05 | moustache 0.14 | light stubble |
| S7 | 0.43 | moustache 0.71 | full short beard |

## Hair on the photos (IOD units, front; side over skin-box height)

| Subject | bald | hairline_h | top_h | width_top | back_ext | top_ext (side) |
|---|---|---:|---:|---:|---:|---:|
| S1 | no | 0.67 | 1.20 | 0.93 | 0.63 | 0.25 |
| S2 | no | 0.12 (fringe) | 1.35 | 1.49 | 0.86 | 0.56 |
| S3 | no | 0.65 | 1.28 | 1.09 | 0.58 | 0.37 |
| S4 | no | 0.62 | 1.30 | 1.04 | 0.76 | 0.30 |
| S5 | no | 0.60 | 1.16 | 0.87 | 0.63 | 0.24 |
| S6 | yes | – | – | – | – | – |
| S7 | no | 0.44 | 1.36 | 1.19 | 0.67 | 0.55 |
