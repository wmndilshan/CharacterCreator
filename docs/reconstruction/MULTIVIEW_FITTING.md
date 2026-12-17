# Multi-view fitting stages

`pipeline/photo_to_character.py`, function `fit_photo_3d`, with helpers in `pipeline/fit_silhouette.py`. Every stage
works on FLAME (5023 vertices); the studio head follows through the lossless FLAME→studio transfer. Topology, UVs, rig,
FACS/visemes and save/reload are untouched: only vertex positions of the neutral identity change.

## Inputs

- **Side photos without an alignment folder.** When side photos come with no alignment folder (bridge `photo.build`,
  scripted builds), `auto_align()` runs `prepare_photo_views.py` and then `photo_points.py` into `<out>/align`. These
  are the same observation steps the Photo Workspace runs. Cost: ~90 s on CPU for 3–4 views. If they fail, the build
  falls back to the front-only fit with a warning. `FB_PHOTO_AUTO_ALIGN=0` disables this.
- **Parsing box.** Profiles and back views are parsed over the whole frame. Each view's `parse_box` is recorded in
  `alignment.json`, so that any outline lying on a crop edge is rejected.

## Stages

| Stage | Variables | Data terms | Gate (closed loop) |
|---|---|---|---|
| 1 rigid | scale, rotation, translation | 68 landmarks | none |
| 2 joint | + focal, 50 shape PCs, 15 expression PCs | landmarks (weighted), shape/expression priors | none |
| **2a face outline** (new) | same as 2 | + the front face's left/right skin edge per row, eye line → above the chin | accepted only if the edge RMS drops and the landmark RMS does not rise > 10 % + 0.5 px |
| 2b multi-view | + per-side orthographic camera and 10 expression PCs | + profile points (nasion, pronasale, subnasale, lips, menton, ear) and the midline profile silhouette, per side | the term from 2a stays in the objective |
| **2c cranium** (new) | skull reshaping (width log-scale + 7 radial arc bumps) and the front camera (incl. focal); identity PCs fixed | head outline rays above the brows in the front and each profile view, plus the landmarks | accepted only if the cranium RMS drops ≥ 10 % and the landmark RMS does not rise > 10 % + 0.5 px |

### Fixed correspondences

The silhouette terms use fixed correspondences, refreshed between solves (3–4 outer iterations). For each target
(a row edge, or a ray from the tragus or ear midpoint), the model vertex reaching furthest along it in the current
projection is chosen. The inner least squares then sees a smooth problem.

### Hair handling

Outline points whose outer pixel is hair constrain the skull one-sidedly. The skull must stay inside the hair outline,
since under hair it is unseen. Skin-bounded rays, such as a bald head, pull both ways. Face-edge rows whose outside
neighbour is hair or an ear are skipped.

### Cranium reshaping (`CraniumDeform`)

- **Region.** Only the skull is deformed. The blend weight is 0 on FLAME's face, eye, nose and lip regions below the
  highest brow landmark, and on the lower face and neck. It is 1 from about 3 cm above the brows and over the back of
  the head. The weight is diffused over the mesh (40 Jacobi steps), so no crease forms where a ramp ends.
- **Basis.** The arc bumps are Gaussians (σ 24°) in the sagittal angle about a left-right axis at ear level, and fade
  near that axis.
- **Regularisation.** The objective is regularised on magnitude and on differences between neighbouring bumps. Bounds
  are −45..+25 mm per bump and −33 %..+22 % width.
- **Front camera.** The front camera is free in this stage. Face landmarks hardly constrain the focal length, which
  decides how far the face projects in front of the skull. Without this, the front and profile views disagreed on skull
  height by ~100 px on S6.

## Switches (environment, for A/B and fallback)

| Variable | Default | Effect |
|---|---|---|
| `FB_PHOTO_AUTO_ALIGN` | 1 | observe side photos automatically when no alignment folder is given |
| `FB_FACE_OUTLINE_FIT` | 1 | stage 2a |
| `FB_CRANIUM_FIT` | 1 | stage 2c |

## Report

`character_meta.json` → `face_outline` (targets, edge RMS before/after, landmark RMS before/after, accepted) and
`multiview.cranium` (rays per view, hair rays, before/after, parameters, accepted). Diagnostic overlays are written to the
build folder:

- `mv_fit_side*.png` (profile fit);
- `crane_fit_<view>.png` (outline targets green/orange, model blue).
