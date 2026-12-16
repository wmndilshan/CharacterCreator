# Appearance optimisation (analysis by synthesis)

`tools/appearance_fit.py` runs in the native editor through the typed bridge: no screenshot clicking, and no Python-only
appearance model. Every parameter it changes is a real renderer parameter, saved with the project and editable in the
UI.

## Separate objectives, separate parameters

| Stage | Objective | Parameters it may change | Never changes |
|---|---|---|---|
| Beard | Mean absolute per-region facial-hair coverage, render vs photo | beard `density`, `lengthMm` | skin colour, face shape, camera, hair |
| Hair | Hair silhouette / hairline score (`hair_score.py`) | `lengthTopCm`, `lengthSideCm`, `lengthBackCm`, `taper`, `crownVolume`, `sideVolume`, `hairlineOffsetMm`, `curlPattern` | face shape, skin, camera, beard |
| Hair colour | ln(Y_hair/Y_cheek) and ln(R/B) of the hair, render vs photo, each relative to the subject's own cheek | hair `eumelanin` (bisection), `pheomelanin` (two steps); `highlightFraction` held at 0 while matching | skin, beard, shape, camera |
| Skin | measured only | none (the fix is the display mapping, applied to every subject the same way) | – |

This structure enforces the phase rules by construction:

- The optimiser cannot darken skin to make up for a sparse beard (skin is not a parameter).
- It cannot move the camera to hide a wrong hairstyle (the camera is fixed per stage).
- It cannot reshape the head to match hair volume (geometry is not a parameter here; it comes from the
  previous phase's fit and stays fixed).

## Gates

- **No facial hair on the photo** (detector peak region < 0.10): the beard is switched off and never searched.
  Light stubble (S6) is searched within its own estimate, so it cannot grow into a full beard unless the render's
  measured coverage still falls short of the photo's.
- **Bald photo** (S6): hair hidden through `hair.set_bald`, never searched.
- **Acceptance:** a candidate is accepted only if it lowers its own stage's error, by more than 0.005 (beard) or 0.01
  (hair). The final parameters are the best accepted candidate, or the start if nothing beat it.
- **Expression control:** every capture records the mouth opening. Captures with an open mouth are visible in the
  history.

## Search

Bounded coordinate descent from a measured prior:

- **Beard prior:** photo length estimate, melanin from the photo colour, grey share, and the coverage map.
- **Hair prior:** `hair_init` for every length class: short, medium or long from the side views; curl from texture
  coherence; fringe from forehead coverage. For long hair the style hint keeps priority, because its braid and bun
  categories carry information the silhouette cannot see.
- **Steps:** multiplicative for lengths and density, additive for volumes, taper, curl and the hairline.
- **Budget:** 6 beard, 16 hair and 7 hair-colour renders per subject by default. Every candidate is stored with its parameters,
  score, per-term breakdown and status (start / improved / rejected) in `fit.json`.

## Cost

Each candidate needs a groom regeneration (hair) or a beard rebuild, plus captures and the Python measurement. On the
GTX 950M the fit stages took 71 s (S6: bald, stubble only) to 467 s (S7: every stage active) per subject, after a
144–178 s photo build (see `docs/windows/SEVEN_SUBJECT_APPEARANCE_BENCHMARK.md`). This is an offline
build-time step; interactive editing is unaffected.

## Known limitation: measurements that do not respond

A gated search can only move a stage whose measurement responds to its parameters.

- **S1's beard** (light, 27 % grey, 5.7 mm) and **S6's 1 mm stubble** render too faint for the render-side detector,
  which measures about 0 in both. Density ×1.35 or length ±30 % changes their error by less than 0.005, so nothing is
  accepted and the photo prior stays.
- **S7's dark beard** responds normally: 0.207 → 0.128.

Possible fixes, not done in this phase:

- a beard colour/coverage measurement computed on an isolated beard render pass;
- a detector threshold calibrated on renders as well as photos.
