# Photo → head pipeline review (identity fidelity)

A source-level review of the chain from subject photos to the adopted head, written before the multi-view work on
`feature/multiview-identity-reconstruction`. It records what each step did, which steps lose identity, and what changed.
File references are to `pipeline/photo_to_character.py` unless noted otherwise.

## The chain

| Step | Where | What it does | Identity risk found |
|---|---|---|---|
| Image load | `detect_face`, `cv2.imread` | 8-bit BGR, no EXIF orientation handling | Phone photos stored rotated would be fitted sideways. The test subjects are PNG and upright, so not exercised. |
| Face detection / landmarks | MediaPipe Face Landmarker (478) → iBUG-68 via `MP_TO_IBUG68` | One face, confidence 0.2 | The jaw points are 2D silhouette points, not fixed surface points (see "jaw"). |
| Segmentation | `prepare_photo_views.py` (BiSeNet, CelebAMask-HQ classes, CPU, flip-averaged) | Per view: label image inside a square box | **Profiles were parsed inside a face-sized box that cut off the back of the skull.** Fixed: profiles and back views are now parsed over the whole frame, and the box is recorded (`parse_box`). |
| Named view points | `photo_points.py` | Front: iBUG-68. Profile: 18 contour points (nasion … nape) from the parsed silhouette. Back: 9 points. | Profile facing is detected from the silhouette, so a swapped left/right is harmless. |
| Camera | stage 1/2 | Approximate perspective (`project_persp`), focal bounded at 2.5·max(H,W)·e^±0.65 | The focal length is weakly determined by face landmarks alone. It sets how far the face projects in front of the skull. |
| FLAME fit, front | stage 2 `res_joint` | 50 shape PCs + 15 expression PCs + pose + focal, Tikhonov priors, landmark weights (jaw 0.65, nose 1.45, eyes 1.35, lips 1.15) | **Nothing constrained the cheeks or the skull.** The landmarks stop at the brows and the jaw contour is down-weighted. |
| FLAME fit, sides | stage 2b | Per-side orthographic camera, shared identity; profile points and the midline profile silhouette | **It only ran when the Photo Workspace had made an alignment folder.** The bridge's `photo.build`, and every scripted build, passed side photos without one. They got a single-PC (`beta[4]`) depth hack instead. All six baseline subjects were in effect front-only fits. |
| Neutral geometry | `vt + S50·β`, transfer to the studio head | `apply_transfer`: the studio head's first 5023 vertices **are** FLAME's (lossless); extra vertices follow harmonically | None measured. |
| Landmark warp | RBF on trusted landmarks, capped by `FB_RBF_CAP_MM` (default 0 = off) | Disabled by default | None. |
| Texture | `project_frontal_uv_skin` | Frontal projection to UV, frequency-separated de-lighting, broad tone pulled 55 % toward a Lab-shifted neutral base (ΔL clamped −42..+32, Δa ±14, Δb ±18) | Tone dilution toward the base. S4 (light, warm) reads pale and pink in the editor; see the final report. |
| Ears | `real_ears.py` | Replaces FLAME auricles with scan ears | Not identity-fitted (generic). On one offline run it exited with an error and FLAME ears were kept. |
| Scan detail | `bake_scan_detail` | Bakes scan micro-detail into the textures | Textures only, no geometry. |
| Adoption | `main.cpp` `loadPhotoMetaResult` | Loads `head.obj` + rig, `useParametricBase=false` | None. |

## Root causes of the likeness gap (before)

1. **Side photos ignored on the main build path.** The bridge and scripted builds never ran the multi-view stage, as
   described in the table.
2. **No skull constraint.** With landmarks ending at the brows, the cranium stays FLAME's mean skull. FLAME's training
   scans carry hair-cap volume, so on the bald subject (S6) the model skull sat 60–80 px (≈ 10 % of face height)
   outside the real head in both profiles, and above it in the front view.
3. **No cheek/jaw silhouette.** Once the profile constraints were switched on, they pulled shared PCs and widened or
   narrowed the front face outline: S1 width −2 % → −6 %, S2 +8 % → +12 %. The jaw landmarks (a sliding 2D
   contour fitted to fixed 3D points, weight 0.65) did not hold it.
4. **Weak focal constraint.** The front and profile views disagreed on skull height by ~100 px until the focal length
   could move under the skull outline. The stage now moves it there, gated by landmark error.

## What changed (this branch)

See [MULTIVIEW_FITTING.md](MULTIVIEW_FITTING.md) for the stages and [EVALUATION.md](EVALUATION.md) for the
measurements:

- **Auto-align:** side photos without an alignment folder are now observed automatically.
- **Stage 2a, front face outline:** new.
- **Stage 2c, cranium silhouette:** new, with a region-limited, topology-preserving skull reshaping and a front-camera
  refinement.
- **Parse box:** profile parsing now covers the full frame and records its parse box.
- **Evaluation:** an independent evaluator and a benchmark runner.
