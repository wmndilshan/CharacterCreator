# Phase 12: identity from ordinary photos, checked on real people

**Result.** The identity estimate now uses every photo it is given instead of the front photo alone.

- **Front photo + both profiles:** complete builds of 10 real people go from 1.072 to **1.012 mm (−5.6 %)**; 8 of 10 improve.
- **Front photo + a three-quarter photo:** −2.4 % on 11 real people (not statistically certain), −5.6 % on 100 synthetic people (certain).
- **One front photo:** −2.1 % on 11 real people, which is within chance.

This is a real but modest gain, not a breakthrough. The larger finding is that the system was already more accurate on
real photographs (about 1.05 mm) than the statue benchmark of Phases 4–11 suggested (1.57 mm). The two methods that looked most
promising on that benchmark made real people worse, and were rejected.

**Verdicts:** MULTI_IMAGE_PRIOR_ADVANCE_CONFIRMED · IDENTITY_GEOMETRY_ADVANCE_WITH_LIMITATIONS ·
OBSERVATION_INFORMATION_LIMIT_CONFIRMED (dense 2D points do not add to the prior on real photos).

## What changed in the product

| Change | Effect |
|---|---|
| **Photo fusion** (`pipeline/identity_fusion.py`) | Averages the identity embedding of the front photo, its mirror image and every accepted side or extra photo (each with its mirror). Weight 1 for the front photo, cos(yaw) for the others, at least 0.3. |
| **Three-quarter photos in a side slot** | Used to be thrown away as "not a profile". Now used as an extra view of the face, and the dialog says so. |
| **Different person** | A photo whose embedding does not match the front photo is left out of the identity estimate, with a warning in the dialog. |
| **Tight portraits** | The face detector misses faces that fill about 70 % or more of the picture. It now retries with a border; every such test photo was found. |
| **Speed** | The published network holds 5.2 million denormal numbers that a CPU processes very slowly. Zeroing them gives bit-identical results about 8× faster (0.7 s instead of 6 s per photo). |
| **Photo dialog** | The slots are called Left/Right *Side* and say that a half-turned face or a full profile both help. |

`CC_IDENTITY_FUSION=off` restores the previous behaviour. The front-photo estimate is then bit-identical on the seven reference photos.

## Why it works

ArcFace, the network under MICA, places photos of one person around a common direction in its embedding space. Pose,
light and expression scatter each photo around it. Averaging several photos cancels part of the scatter. Turned heads
scatter more, because ArcFace saw mostly frontal faces, so they get less weight.

## Validation

All ground truth is used for scoring only. The design was frozen, with a file hash, before the sealed people were opened; every
opening is logged in `recon_research/bench/p12/protocol.md`. The three kinds of data are never averaged together.

| Data | What it is | Role |
|---|---|---|
| Multiface (Meta, CC BY-NC 4.0) | 11 real people: real photographs and tracked face scans | 5 for development, 6 sealed |
| ICT-FaceKit (MIT) | synthetic people from a face model unrelated to FLAME or MICA, rendered | 100 sealed |
| Scan benchmark of Phases 4–11 | 7 rendered scans of 5 people, mostly statues | development only |

### Complete builds from real photographs (mm)

| Photos | People | Before | After | Change | 95 % interval of the change | Better |
|---|---|---|---|---|---|---|
| front + both profiles | sealed 6 | 1.124 | 1.076 | −4.2 % | −0.115 … +0.011 | 4/6 |
| | all 10 | 1.072 | **1.012** | **−5.6 %** | **−0.104 … −0.017** | 8/10 |
| front + three-quarter | sealed 6 | 1.080 | 1.067 | −1.2 % | −0.098 … +0.063 | 3/6 |
| | all 11 | 1.039 | 1.014 | −2.4 % | −0.083 … +0.031 | 6/11 |
| front only | sealed 6 | 1.085 | 1.072 | −1.2 % | −0.065 … +0.024 | 2/6 |
| | all 11 | 1.046 | 1.024 | −2.1 % | −0.057 … +0.008 | 5/11 |

"All" includes the development people, so it is not an independent test. On the six sealed people alone no row reaches the
95 % level, so the criterion fixed beforehand is **not met on real people**. The largest single loss is 0.14 mm.

Before this phase, adding both profiles made the same ten people worse than the front photo alone (1.027 → 1.072). Now it does not (1.016 → 1.012).

### Identity estimate on 100 sealed synthetic people (mm)

| Photos | Before | After | 95 % interval | Better |
|---|---|---|---|---|
| front + mirror | 1.071 | 1.064 | −0.019 … +0.005 | 56 % |
| **+ one three-quarter** | 1.077 | **1.017 (−5.6 %)** | −0.078 … −0.041 | 78 % |
| **+ both three-quarters** | 1.079 | **1.013 (−6.1 %)** | −0.091 … −0.041 | 72 % |
| + both profiles | 1.066 | 1.032 (−3.2 %) | −0.057 … −0.012 | 59 % |

### Which features improve (front + both profiles, 10 real people)

| | Forehead | Nose | Central | Cheeks | Jaw | Chin |
|---|---|---|---|---|---|---|
| Change (mm) | −0.12 | −0.14 | +0.04 | −0.02 | −0.04 | −0.10 |

The nose, forehead and chin gain most. The area between eyes and mouth gets slightly worse.

## What was tried and rejected

| Idea | On the statue scans | On real people | Decision |
|---|---|---|---|
| Correction learned from 1,208 synthetic people | 1.57 → 1.50 | 0.98 → 1.05 or worse | rejected: it learned rendering artefacts |
| Pixel3DMM dense points, front photo, calibrated | 1.52 → 1.44 | 0.94 → 1.03 or worse | rejected |
| Pixel3DMM dense points, 2–5 photos together | — | 0.89 → 0.92–1.26 | rejected: worse the more it is trusted |
| Averaging small crop changes | 1.475 → 1.467 | −0.017 on 4 people, 0.000 on 60 synthetic people | rejected: noise |
| Trusting the 2D landmarks more (prior weight 1) | worse (Phase 1) | 0.97 → 1.42 | rejected |
| Full weight for profiles | about equal to 0.3 | worse | weight 0.3 |

Pixel3DMM runs on this CPU in about 25 s per photo and locates some 1,500 face points very precisely by eye. Its released
mirror-averaging constant is wrong for its own UV template (1.0075 against a measured 0.993), which shifts all points by
about 4 pixels; this was corrected first. After removing the error that all people share, its points still agree only partly
with the correction each person needs (correlation 0.38 on average, 0.17 for MediaPipe in Phase 11).

## How close is the likeness?

The average surface error on real people is about 1.0 mm in the face area. Using the average face for everybody
scores 2.0 mm on the development people and 1.3 mm on the sealed ones; the best fit the head model can represent scores 0.2 to 0.4 mm. The proportions therefore follow the person, while
fine individual shape is still softened: side by side with the scans, heavy brows, jowls and double chins are
missing or too weak, and the change from before to after is hard to see without the error maps. For 2 of the 11 real people the average face scores better than the estimate.
Skin, eyes and hair carry much of the perceived likeness and did not change in this phase. No study with human raters was made.

## Check in the native editor

A head was built through the photo dialog from a front, a three-quarter and a profile photo of one development person. The build
took 76 s with the editor open, and the dialog named the three-quarter photo as an extra view. On that head:

| Check | Result |
|---|---|
| Sliders, expression, return to neutral, mesh validity | pass |
| Save, change, reload | the edit is kept |
| Hair change, walk motion | pass |
| GLB export, redistributable mode | pass; by design this file holds only the clothes and shoes |
| GLB export of the full character | **not tested**: the editor asks the user to acknowledge the FLAME/SMPL research licence first |
| Persistence test (`tests/test_photo_persistence.py`) | 13/13 |
| Undo of a slider | **the face returns exactly; the neck edge sometimes does not** |

**Open bug: undo.** In some runs, up to 6 mm of drift remains after an undo at a few vertices on the lower neck edge, where the head
is welded to the body. It was seen only in the first edits after loading, does not add up over repeated edits, and also happens on the default head, so it does not come
from this phase. Three undo cycles checked over all 26,000 vertices were exact on both heads. The cause is not known.

**Seen on this head:** some skin shows through the shirt collar at the shoulders, which the default head does not show. Whether this is
new was not tested. The optional reconstructed ears and the scan detail were skipped in this build: the ear research code is not installed on this
machine, and memory was short with the editor open.

## Status

- **Independently verified:** gains from three-quarter photos and profiles on 100 unseen synthetic people; bit-identical estimates with fusion off.
- **Ready to use:** everything under "What changed in the product". It never needs extra photos and falls back as before.
- **Open problems in the editor:** the neck edge after undo, and skin showing through the collar (see above).
- **Not verified:** a gain from a single photo; different ages, strong expressions, poor image quality and children. Multiface is a studio
  recording of 11 adults with good light.
- **Licences:** MICA and FLAME remain non-commercial research assets, as before. Nothing from Multiface or Pixel3DMM is used by the product or stored in the repository.

## Next priority

The limit is now the identity network, not the fit: 2D evidence no longer improves on it. The most promising step is a better
estimator trained on real photographs with scans. That needs a licensed dataset and a GPU. Until then, more real
people with scans would show which of these small gains are certain.

## Reproduction

The research workspace `recon_research/` is not part of this repository.

```bash
../venv/bin/python src/p12_mf_fetch.py meta|index|mesh|photos    # Multiface, public download
../venv/bin/python src/p12_mf_eval.py feats
../venv/bin/python src/p12_sealed.py report bench/p12/sealed/ict_full_a.json bench/p12/sealed/ict_full_b.json
../venv/bin/python src/p12_mf_build.py test autooff_FLR,autoon_FLR && ../venv/bin/python src/p12_pool.py
bench/p12/verify_off.sh                                          # 21 reference builds with fusion off
```
