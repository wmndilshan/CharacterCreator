# Face reconstruction audit: photos to rendered head

Scope: how the two reference subjects (Face5, Girl) get from photographs to the pixels the editor renders, what each stage
is constrained by, and where accuracy is lost. This is an audit of the existing code and shipped data, not of new work.
Findings are from the source (`pipeline/`, `app/src/`), the shipped rig and bake reports
(`CharacterCreatorAssets/assets/heads/*_rig.json`, `assets/skin/*_report.json`) and measurements in this branch.

## Data flow

```
 photographs (NOT on this machine: test/face5, test/girl)
   |  MediaPipe 478 -> iBUG 68 (photo_to_character.detect_face)          BiSeNet parsing (skin / hair / lips masks)
   v                                                                       |
 FLAME 2020 fit  (least_squares: pose, then shape beta + expression psi + log focal, priors on beta/psi/f)
   |  multi-view: side-view profile points + silhouettes (build_side_targets, soft_l1)
   |  RBF landmark warp, capped, trusted landmarks only (brows, nose line, eyes)
   v
 head mesh (FLAME topology) ---> production rework in facebuilder_opus_human_production_phase4 (external, not in repo):
   |                              clean-room ears, nasal vestibule, oral cavity (D5), lash geometry, rig arrays
   v
 assets/heads/<subject>_ohp_head.obj + _rig.json (cameras, photo landmark overlay, expression rig) + _regions.json
   |
 skin bake (opus-hp-skin-bake-v1, external): front/left/right sheets projected to UV, parametric de-light
   |  k0 + k1*max(n.l,0) + k2*AO, low-frequency side-sheet gain harmonisation, 3D fill of unseen texels, cast-shadow lift
   v
 assets/skin/skin_<subject>_p13.png (rendered, Studio HD) and _p4_v12.png (photo bake)          eye_<subject>_opushp.png (eye_texture.py style)
   |
 editor: GL_SRGB8_ALPHA8 albedo -> face_pbr.frag (+ eye_pbr, body_skin, garment) -> ACES -> sRGB -> viewport / capture
```

`pipeline/photo_to_character.py` is the in-repo version of the first stages (photo to FLAME head and a frontal skin bake);
the two shipped subjects come from the earlier production project named in their provenance fields
(`opushp_provenance.derived_from = facebuilder_opus_human_production_phase4/...`), whose code is not in this repository.

## Stage by stage

| Stage | What constrains it | Evidence of accuracy | Main loss |
|---|---|---|---|
| Landmarks | MediaPipe 478 mapped to iBUG 68; hand corrections in the Photo workspace | Girl: 68 observed points stored (`n14_landmark_overlay`, 1536x2752 photo) | jaw contour points are silhouettes, nostrils differ anatomically between MediaPipe and FLAME |
| FLAME fit | front landmarks + side profiles; shape/expression priors | in-pipeline RMS after RBF warp (`rms_px` in metadata) | single-view depth (nose projection, chin) comes from priors unless side views exist |
| Residual detail | RBF warp, capped at `RBF_CAP_M`, only brows / nose line / eyes trusted | warp disabled for mouth, nostrils, jaw (they dented the mesh) | no per-vertex photometric refinement; no DECA-style displacement |
| Cameras | fitted per sheet | Girl: `n15_calibration_status = NO_CALIBRATED_SESSION` (f = 7300 px nominal hypotheses); Face5: `face5_cameras_1376x768`, f = 4600 px | metric scale and focal length are not measured, so mm accuracy cannot be claimed |
| Skin bake | 3 sheets (Girl: front 871k, left 309k, right 367k observed texels of 3.64M) | bake report records gains and fit quality | de-light model fit R^2 0.53 (low-pass): about half the photo shading is explained; the rest stays in the albedo |
| Eyes | iris colour profile from the photo, synthetic stroma | colour only; structure is procedural by design | no per-subject iris pattern (none is claimed) |
| Ears | clean-room subdivided ears (`c3_cleanroom_provenance`: AudioEar3D and UHM not used) | shape from the FLAME fit, detail is generic | ear identity only as good as the profile photos constrain |
| Neck seam | head-to-body weld in BodySystem (photo skin patch tone match, `Body: photo skin patch 120 px`) | face/neck OETF mismatch fixed in this branch (`lighting_colour_management.md`) | albedo tone match is a single patch statistic |
| Held-out views | Face5: fit sheets style_01-07, 09; sealed held-out style_08, style_10 | recorded in `c3_cleanroom_provenance` | held-out sheets are not on this machine, so no held-out reprojection was run here |

## Measured in this branch

- Girl landmark reprojection (`face.landmarks.report`, front photo camera, photo expression): 51 surface landmarks,
  RMS 27.3 px = 3.9 % of the outer-canthus distance (693.6 px), median 16.4 px (2.4 %), mean offset (0.0, -1.9) px.
  Details and the per-region breakdown: [../reconstruction/identity_fidelity.md](../reconstruction/identity_fidelity.md).
- Face5 has no landmark overlay in its rig, so the same report is `UNAVAILABLE` for it.
- Broad left/right shading asymmetry of the albedo (mean |log Y|, 48 px low-pass): Girl 0.059 in the default-rendered
  p13 atlas and 0.141 in the p4_v12 photo bake; Face5 0.030 in both. See [../reconstruction/texture_detail.md](../reconstruction/texture_detail.md).

## What cannot be done on this machine

- Refit, re-bake or held-out reprojection: the source photographs are absent (they are personal images and stay off
  shared storage). Any change to geometry would be unconstrained by evidence, so geometry was left unchanged.
- DECA / EMOCA detail: not integrated. Research licence only, model weights not redistributable, and without the
  subject photos there is nothing to run it on. See the research review (row A-series) for the integration path.
