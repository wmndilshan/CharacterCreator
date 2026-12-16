# Photo and render comparison

## What could and could not be validated

| Validation | State | Why |
|---|---|---|
| Render vs the subject's photographs (fit views) | BLOCKED | the original photographs are not on this machine |
| Render vs held-out views (Face5 style_08, style_10) | BLOCKED | held-out sheets are not on this machine |
| Landmark reprojection vs the photo (Girl) | done | uses landmarks stored in the rig; see [../reconstruction/identity_fidelity.md](../reconstruction/identity_fidelity.md) |
| Baseline renderer vs new renderer, matched cameras | done | `tests/render_matrix.py` + `tests/render_compare.py` |
| New renderer in legacy mode vs frozen baseline binary | done | `tests/test_render_features.py` |

All images below come from the application itself (`studio.capture_viewport`). None are generated or retouched. They
show restricted, photo-derived heads and stay local in `artifacts/render_matrix/` (git-ignored).

## Render matrix

Subjects Face5 and Girl, each with 13 views:
- front, three-quarter left and right, profile left and right, rear;
- eyes, left eye, nose, mouth and left-ear close-ups;
- full head, full body.

Lights:
- **studio**: Studio Key, key at azimuth 32 deg, elevation 28 deg;
- **side**: Dramatic Rim;
- **back**: Studio Key with the rig rotated 180 deg.

Raking (Neutral Daylight) is supported by the script but was not part of the final run. There is no outdoor HDR: the
renderer has no image-based lighting.

Conditions:
- Still capture tier, fov 34 deg everywhere.
- Each camera is set by absolute yaw, pitch, distance and target. The reply is recorded in `manifest.json`, together with
  the GPU, the binary's SHA-256 and the git revision.
- Baseline: frozen binary `character-creator-baseline-d52e2b1.exe` with its own shaders.
- Candidate: this branch with default features (shadows 4096, 3 mm penumbra cap, pre-integrated skin, exact sRGB).
- All 78 capture pairs report `cam=ok`: identical camera reply.

### Selected numbers (mean abs diff /255, share of pixels changed by more than 8, mean luma before and after)

| Subject | Light | View | mean abs d | > 8 | luma |
|---|---|---|---|---|---|
| Girl | studio | front | 4.3 | 15.6 % | 65.6 to 61.4 |
| Girl | studio | nose | 11.1 | 44.8 % | 94.1 to 83.0 |
| Girl | studio | mouth | 14.1 | 47.3 % | 99.8 to 85.7 |
| Girl | studio | ear_left | 15.0 | 59.8 % | 124.3 to 109.2 |
| Girl | studio | full_body | 0.6 | 1.5 % | 35.4 to 34.9 |
| Face5 | side | eye_left | 27.0 | 84.2 % | 86.2 to 59.3 |
| Face5 | studio | mouth | 14.1 | 49.4 % | 98.2 to 84.1 |
| Face5 | back | nose | 10.5 | 46.9 % | 72.1 to 61.8 |

Full tables: `artifacts/render_matrix/compare_face5.txt`, `compare_girl.txt`.

## Visual review

Reviewed side by side (baseline above, candidate below) for every close-up and for the front, three-quarter and side-lit
views.

Better than the baseline:
- **Cast shadows exist.** Nose on the cheek under side and three-quarter light, upper lid on the eyeball, brow into the
  socket, lower lip on the chin, chin on the neck, collar on the neck. These are the cues that give a face its depth in a
  photograph; the baseline had none.
- **Skin fall-off.** Surfaces turning away from the light fall off with the skin diffusion profile instead of the
  wrap's flat lift. The baseline's bright, flat patch on Girl's nose tip under side light is gone.
- **One colour pipeline.** The face, eye, body and garment shaders use the same sRGB curve, so the face/neck and
  lid/eyeball seams no longer step in deep shadow.

Worse than, or still short of, a photograph:
- **Close-ups are 10-15 % darker in mean luma.** Part of this is correct (shadowed regions), part is the missing indirect
  light: there is no IBL or bounce, and the legacy wrap had been standing in for it. Inside the nostrils and directly under
  the nose it goes close to black.
- **Hair neither casts nor receives the key-light shadow.** Hair over the forehead or ears casts no shadow on the skin, so
  hair still looks lit separately from the face.
- **Baked lighting in Girl's atlas** is lit again (see [../reconstruction/texture_detail.md](../reconstruction/texture_detail.md)).
- Ears read warmer under front light (the LUT's curvature ceiling).

Fixed during review: the first version's shadow edge in close-ups was hard and streaky, because the penumbra was capped
in shadow-map texels, which shrink with close framing. The cap is now 3 mm in world space; see
[../rendering/lighting_colour_management.md](../rendering/lighting_colour_management.md).
