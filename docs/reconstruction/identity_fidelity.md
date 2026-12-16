# Identity fidelity

How closely the shipped heads match their subjects, measured with the tools that exist, and what this branch changed.

**Summary:** face geometry is unchanged in this branch. Girl's head reprojects onto her front photograph with an RMS
landmark error of 3.9 % of the outer-canthus distance. The largest structured errors are the brows (tails low and inward
by roughly 45-50 px). Face5 cannot be measured the same way: its rig has no landmark overlay and its photos are not on
this machine. No geometry refit was attempted, because the photographs needed to constrain one are absent.

## Method

`face.landmarks.report` (bridge `cmd.apply`) projects the 68 embedded surface landmarks (triangle + barycentric points on
the evaluated mesh) through the photo camera stored in the rig, in the photo's own expression (`PhotoMatchN15`), and
compares them with the landmarks detected on the photograph. Jaw-contour points are silhouettes (they slide over the
surface with view) and are excluded from the RMS. Errors are in pixels of the photograph. No metric (mm) accuracy is
claimed, since the camera is a fitted hypothesis (`n15_calibration_status: NO_CALIBRATED_SESSION`, f = 7300 px nominal).

Run on 2026-12-16 with the frozen baseline binary (d52e2b1); geometry is identical in the candidate.
Raw output: `artifacts/identity/landmarks_report.json` (local, git-ignored: it contains coordinates from a personal photo).

## Girl (front photo, 1536x2752)

| Region | n | mean px | median px | max px |
|---|---|---|---|---|
| Eyes | 12 | 9.8 | 8.2 | 19.2 |
| Inner lips | 8 | 12.2 | 13.8 | 18.8 |
| Outer lips | 12 | 19.6 | 14.2 | 56.9 |
| Nostrils / nose base | 5 | 25.4 | 24.7 | 29.3 |
| Nose bridge | 4 | 30.2 | 43.6 | 74.2 |
| Brows | 10 | 38.5 | 38.9 | 64.0 |
| **All surface points** | 51 | RMS 27.3 (3.9 % IOD) | 16.4 (2.4 % IOD) | 74.2 |

IOD here is the outer-canthus distance in the photo, 693.6 px. Jaw contour (17 silhouette points): mean 48.2 px.
With the current (neutral) expression instead of the photo expression the RMS rises to 31.4 px, almost all of it in the
lips (inner-lip mean 30.9 px): the photo expression fit accounts for the smile.

Structured errors, model minus photo (x right, y down):

| Landmark | dx | dy | Reading |
|---|---|---|---|
| 17 right brow tail | -39.7 | +50.2 | brow tail lower and further in than the photo |
| 26 left brow tail | +39.1 | +44.7 | same, mirrored: brows are shorter and flatter than hers |
| 21 / 22 brow heads | +35.3 / -33.3 | +17.1 / +20.1 | brow heads further apart and lower |
| 29 lower nasal dorsum | +3.2 | +74.1 | dorsum points slide along the ridge in a frontal view; weak evidence |
| 33 subnasale | -3.9 | -25.1 | nose base slightly high |
| 30 nose tip, 48 / 54 mouth corners | within 8 px | | well placed |

The brow error is the one identity-relevant finding: a brow that is too low and too short changes the expression read
of the face. It is partly the brow mesh landmark and partly the brow groom (the hair strip is placed on the mesh). It
was not corrected here: with an uncalibrated camera, part of a vertical offset at the brow can be pitch or focal error,
and moving the brows without a second constraining view would trade one unverified shape for another.

## Face5

`face.landmarks.report` returns `UNAVAILABLE: this head has no photo landmark overlay`. Face5's rig carries fitted
cameras for eight fit sheets and records two sealed held-out sheets (style_08, style_10); none of the sheets is on this
machine, so neither a fit-sheet nor a held-out reprojection could be run.

## What rendering changed

Rendering does not move landmarks, but it changes how the identity reads. The key-light shadow map adds the nose's cast
shadow on the cheek and lip, lid shadows on the eyeball and the chin shadow on the neck. These are the main shape cues
for nose projection and eye depth in a photograph; the baseline had none of them. The legacy renderer also showed a
bright patch on Girl's nose tip under side light that is gone. See
[../validation/photo_render_comparison.md](../validation/photo_render_comparison.md).

## Readiness

| Item | State |
|---|---|
| Girl landmark fidelity measured | done, 3.9 % IOD RMS |
| Face5 landmark fidelity | BLOCKED: no overlay, no photos |
| Held-out view validation | BLOCKED: held-out sheets absent |
| Geometry refit | not attempted (would be unconstrained without photos) |
| Metric (mm) accuracy | not claimable: no calibrated camera |
