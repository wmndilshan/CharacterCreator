# Seven-subject appearance benchmark

Branch `feature/identity-appearance-reconstruction`.

**Privacy.** Subject photographs, renders, comparison sheets and per-subject outputs stay local under `artifacts/`
(git-ignored). Nothing was uploaded.

**S7.** S7 is **not** a holdout in this phase. It was used while developing the facial-hair and short-hair work, as the
phase brief asked.

## How it was measured

**Tools.**

| Tool | Role |
|---|---|
| `tools/appearance_fit.py artifacts/appearance/fit_v4 S7 S6 S1 S2 S3 S4 S5` | one native editor session, photo build, then the fit stages |
| `tools/appearance_eval.py` | skin measurement |
| `pipeline/facial_hair.py` | beard measurement |
| `tools/appearance/hair_score.py` | hair measurement |

**Shared measurement code.** Photo and render are measured by the same code:

- **skin** (four regions: cheeks, forehead, nose): CIEDE2000 between the photo's median colour and the render's;
- **beard**: mean absolute difference of facial-hair coverage over six regions;
- **hair**: weighted silhouette and hairline error, in scale units. Lower is better for all three.

**Capture conditions.**

- Studio Key lighting, calibrated display mapping, front camera from the reconstruction.
- Neutral expression is enforced, and the mouth gap is recorded on every capture. The largest value in the whole run was
  0.008; an open mouth reads above 0.08.

**Previous phase.** These are the renders from `tools/subject_build_test.py` (`artifacts/<subject>/test/`), measured now
with the same code. They were **hand-styled**: that harness applied hand-written hair fields and colours per subject. They
are not an automatic baseline. Their lighting and display mapping also differ: they used the legacy tone map.

**Automatic start.** This phase's photo build, before the fit stages. It already includes `hair_init` and the photo
beard.

**Geometry.** `tools/appearance/geometry_check.py` refit every subject with this branch's pipeline on the previous
phase's alignment data. The FLAME vertices are **bit-identical** to the previous phase's fits: 0.000 mm mean and max
displacement on all seven subjects. The independent evaluator's numbers are identical too (landmark RMS, face outline,
profiles, cranium). The geometry gains are preserved.

## Skin colour (ΔE00, mean of four regions; lower is better)

| | S1 | S2 | S3 | S4 | S5 | S6 | S7 | mean |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Previous phase render | 7.79 | 11.02 | 6.27 | 5.83 | 6.47 | 7.60 | 8.23 | 7.60 |
| This phase | **3.15** | **2.16** | **3.52** | **5.05** | **4.80** | **2.99** | **3.56** | **3.60** |

**All seven subjects improve.** The controlled experiment is in SKIN_COLOUR_CALIBRATION.md: the same build, with only the
display mapping switched, measured under three lights.

| Light | ΔE00, legacy → calibrated | Hue error, legacy → calibrated |
|---|---|---|
| Studio Key | 6.24 → 3.60 | 12.2° → 1.7° |
| Soft Portrait | 7.43 → 2.96 | 11.1° → 1.9° |
| Golden Hour | 8.14 → 6.98 | – |

**Remaining error:**

- S4 and S5 render 4–6 L* too dark on the forehead and nose; chroma is 8–16 % high.
- S4 under Golden Hour got worse (6.7 → 8.5).

## Facial hair (region coverage error; lower is better)

| | S1 | S2 | S3 | S4 | S5 | S6 | S7 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Photo: detected / peak coverage | yes / 0.50 | no / 0.03 | no / 0.08 | no / 0.07 | no / 0.05 | yes / 0.14 | yes / 0.71 |
| Previous phase render (hand-styled beard) | **0.078** | 0.003 | 0.008 | 0.010 | 0.009 | **0.046** | 0.191 |
| Automatic start (photo beard) | 0.184 | – | – | – | – | 0.083 | 0.207 |
| Fitted | 0.184 | 0.007 | 0.012 | 0.016 | 0.015 | 0.083 | **0.133** |

**S7: improved.** The error fell from 0.191 to 0.133 (density 1.82, 10 mm, 10,366 strands). The coverage now follows the
jaw and the cheeks as in the photo. The moustache is still too sparse: the render measures 0.30 against 0.71 in the
photo.

**S6: light stubble stays light.** 1.17 mm and 1,517 strands; it does not turn into a dense beard. The stubble is
nearly invisible in the render, though: the detector measures ~0 in it, against 0.14 in the photo. The previous phase
measured better here partly because stubble was painted into its skin texture, and that is exactly the contamination
this phase removes.

**S1: worse than the hand-styled previous render.** The photo beard (5.7 mm, 27 % grey, 3,406 strands) renders too
sparse and too light. The detector measures about 0 in the render. Density ×1.35 and length ±30 % moved the error by
less than 0.005, so the gated search accepted nothing. The cause is a measurement that does not respond, not a search
budget: light, thin strands do not pass the render-side detector's darkness/texture gates. This is a limitation of the
fit; see the final report.

**Women (S2–S5): beard off.** No false beard. Their errors (≤ 0.016) are the detector's noise floor on clean skin.

## Hairstyle (hair score; lower is better)

| | S1 | S2 | S3 | S4 | S5 | S6 | S7 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Class from the photos | short | medium + fringe | medium | long | long | bald | short, curly |
| Previous phase (hand-styled) | **0.93** | 2.20 | 2.64 | **1.37** | 1.71 | bald | 1.60 |
| Automatic start (`hair_init`) | 1.68 | 1.85 | 2.08 | 2.79 | 2.53 | bald | 1.75 |
| Fitted | 1.30 | 1.09 | 1.49 | 1.81 | 1.32 | bald | 1.42 |
| Final capture | 1.25 | 1.25 | 1.47 | 1.73 | 1.24 | bald | 1.42¹ |

¹ The final front hair capture of S7 came out mis-oriented: a capture race left it in profile. The figure shown is the
fit's best score, with the same parameters and views. `hair_views` now refuses a front capture with no face and
retries.

**Against the automatic start, the fit improved every non-bald subject.**

**Against the hand-styled previous renders:**

- **Better:** S2, S3, S5 and S7.
- **Worse:** S1 and S4.
  - S1 was hand-styled with grey, wavy hair.
  - S4's long hair was hand-shaped with a lower crown. The automatic version takes the style hint's preset and moves
    the crown volume and lengths only.

**Hair colour stage.** Each subject's photo/render colour error after the stage:

| | S1 | S2 | S3 | S4 | S5 | S7 |
|---|---:|---:|---:|---:|---:|---:|
| Before → after | 1.22 → 0.23 | 1.22 → 0.28 | 1.45 → 0.17 | 0.60 → 0.17 | 0.54 → 0.05 | 0.39 → 0.26 |

The colour stage does not model grey scalp hair. S1's salt-and-pepper hair renders brown. It matches mean luminance and
warmth, not the visible grey strands.

## Visual check (the assessor's own judgement, not a blind rating)

Comparison sheet: `artifacts/appearance/sheets/sheet_v4.jpg` (local).

- **S1:**
  - Better: skin.
  - Worse: hair colour (brown instead of grey) and beard (too faint) compared with the hand-styled render.
  - About the same: shape.
- **S2:** better colour (darker blonde, as in the photo). The volume and fringe are present. The texture is too spiky.
- **S3:** better. A smooth jaw-length bob, close to the photo's length; the photo's waves are missing.
- **S4:** about the same. Long dark hair; the high, exposed hairline of both phases remains.
- **S5:** better. Dark brown instead of auburn, and the length is right.
- **S6:** better skin colour. Bald is correct. The stubble is barely visible.
- **S7:**
  - Better: skin, beard following the jaw, and short tapered sides instead of an all-round afro.
  - Still off: the top is tight curls, while the photo shows a swept-up wave; the moustache is too sparse.

None of the seven would yet be taken for the person in the photo. Recognisability is still limited by the eye region,
the expression in the photos (S7 smiles; the renders are neutral by design) and the residual hair texture.

## Timing (GTX 950M laptop)

| | S1 | S2 | S3 | S4 | S5 | S6 | S7 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Photo build, s | 156 | 156 | 153 | 144 | 148 | 178 | 168 |
| Fit stages, s | 386 | 339 | 348 | 357 | 378 | 71 | 467 |
