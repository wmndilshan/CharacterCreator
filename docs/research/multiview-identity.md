# Phase 4: extra photos as camera views of one FLAME identity

Branch `feature/deca-guided-face-detail`, on top of 731e30b (phase 3: pose-aware photo routing). Research prototype.
All measurements come from the local research bench (`recon_research/`, not in git). No private photos were used
(section H).

**Verdict: AUXILIARY_VIEW_RESEARCH_ONLY.**

**What works.** The builder now fits real multi-view geometry:
- Extra photos given with `--aux-view` become perspective cameras on the one shared FLAME identity.
- Each view has its own 6-DoF camera and its own expression.
- Visibility is checked per landmark.
- A gate decides, from observable quantities only, whether to keep each view. A rejected view falls back to the
  front-only fit.
- On exact synthetic landmarks, two cameras recover identity much better than one (section F).
- On rendered scans, the fitted camera yaw is within 3.0° on average (section G3).

**What does not.** On real detector output the extra views do not measurably improve the 3D face:
- Held-out change: **+0.000 mm** at ±40° (95 % CI −0.014 to +0.018) and **−0.009 mm** at ±20° (CI −0.021 to −0.001),
  against errors of 1.2–3.6 mm.
- Larger weights make 3 of 7 subjects worse, by up to +0.29 mm (corrected 2026-12-22, see the note below).

The cause is measured (section B): MediaPipe's landmarks on a turned face are not consistent with its landmarks on the
frontal face. The drift is different for each subject, so no fixed correction can remove it. The path therefore ships
opt-in, at a weight frozen on development subjects that never made a subject worse by more than 0.033 mm. It does not
change front-only builds, which stay byte-identical (section H).

> **Correction (2026-12-22, phase 5).** Eight phase-4 builds had silently run without the MICA identity prior: the
> builder's automatic prior falls back to none when free memory is short. The affected builds are:
> - LPS: C, D and D-contour-none at λ1;
> - E (`p4F`): LPS, Keller, Washington (plaster) and Lincoln (Volk);
> - one ScanStore bug probe that this report does not use.
>
> They were rebuilt with the prior they should have had. MICA is deterministic, so the cached prior gives byte-identical
> builds. The phase-4 code path is reproduced with `CC_PROFILE_GATE=off`, tags `p4Cv`, `p4Dv`, `p4Dncv` and `p4Fv`.
> Sections G1 and G4 and the summary now carry the corrected values; the old values were wrong. The conclusions do
> not change: the extra views stay opt-in research, and the shipped λ = 0.25 rests on valid runs. The rebuilt LPS E
> build includes phase 5's `photo_points` fix; the phase-4 code crashed on that profile. The research harness now
> refuses any build without its prior. Details: [profile-gate.md](profile-gate.md).

## A. Starting point

Before this phase the builder used one front photo plus, optionally, two side profiles (`--left`/`--right`). A
three-quarter photo had nowhere to go:
- In the front slot it replaced the frontal photo.
- In a side slot, phase 3 left it out, because it had added 0.4–0.9 mm of error there.

The profile path (Stage 2b) fits orthographic side silhouettes and has no accept/reject gate. On the benchmark it is
the largest source of variance: one subject −0.28 mm, another +0.72 mm (variant B, section G).

## B. Why landmark-only multi-view is limited here (measured)

Setup: 7 scanned subjects (2 development, 5 held out) rendered at known poses. For each render, MediaPipe's 68 points
were compared with the scan's ground-truth 3D landmarks projected into the same camera
(`p4_lmk_consistency.py`). Errors are in face-height units (nasion to chin).

| Region | 0° | 35–45° |
|---|---|---|
| eyes | 0.003–0.007 | 0.018–0.031 |
| mouth | 0.003–0.007 | 0.014–0.017 |
| brows | 0.003–0.007 | 0.026–0.032 |
| jaw contour | 0.003–0.007 | 0.049–0.068 |

The turned-view drift is subject-specific:
- Correlation of the drift between subjects: 0.18–0.44.
- Between the left and right turn of the same subject: 0.53–0.78.

So it is not a universal bias that a fixed offset could remove. A fit that treats the turned-view landmarks as exact
correspondences inherits a few percent of face height of per-subject error in exactly the directions (depth) the extra
view was supposed to inform.

## C. Coordinate and camera conventions

- **Yaw.** Positive yaw means the nose points toward image right, the same as phase 3 and the builder's rigid stage.
  Render yaw (`scan_render.py`) has the opposite sign: the true yaw of a render is the head offset minus the camera
  yaw.
- **Cameras.** Each extra view is a perspective camera with the builder's own `project_persp`:
  - parameters [log s, rotation vector (3), tx, ty], with f = 2.5·max(H, W);
  - the camera sits at +z looking down −z, and image y is flipped;
  - crop and scale are absorbed by s and t (tested: distance, perspective, crop and mirroring, section K).
- **Expression.** Each view has its own 15 FLAME expression coefficients (bounded ±3, regularised like the front's).
  The shape β is shared. The front's jaw is not re-fit per view.
- **Weight.** Each view's residual is scaled by λ·(front face height / view face height), so a smaller or larger crop
  of the same face carries the same weight. An early version normalised by eye distance, which is not yaw-invariant
  and weighted 40° views about 1.9× too much (ScanStore 0.982 → 1.930 mm). Removed.

## D. Visibility

- **Inner landmarks** (brows, eyes, nose, mouth) count as visible when the rotated surface normal at the landmark
  points toward the camera: z > τ, with τ = 0.15.
- **Jaw contour.** Its normals are edge-on even in a frontal view, so a normal test cannot decide it. A contour point
  is used only on the near side of the turned face, or near the chin, or when |yaw| < 10°. The far-side contour that
  MediaPipe guesses is ignored.

Visibility is recomputed after each of the two fit rounds.

## E. Implementation

| Piece | Where |
|---|---|
| Camera init, visibility, joint fit (shared β, per-view camera and ψ) | `pipeline/aux_views.py` (`cc_aux_view_fit_v1`) |
| Stage 2d in the builder: per-view detection, gate, fallback; accepted views stay in the joint residual for every later stage | `pipeline/photo_to_character.py` (`fit_aux_stage`, `res_joint`) |
| `--aux-view PATH` (repeatable) | `photo_to_character.py main()` |
| Photo check for the new slot: any non-profile face view; a profile is refused and pointed to `--left`/`--right` (`aux_is_profile`) | `pipeline/photo_view.py route(rec, "aux")` |
| Report | `character_meta.json` → `aux_views`: settings, each view's observed vs fitted yaw, reprojection RMS, visible count, used / reason, front RMS before and after, timing |

**Gate.** It uses only quantities the build can observe; it never sees ground truth:
- the front landmark RMS may rise by at most 10 % + 0.5 px;
- each view's visible-landmark RMS must be ≤ 0.10 × its eye distance;
- each view's fitted camera yaw must be within 25° of the yaw the photo check observed.

A failing view is dropped and the rest are refitted once. If no view is left, or anything raises, the front-only
result stands and the report says why.

**Order and pose source.**
- Stage 2d runs after the front joint fit and before the profile stage (2b), so the profile and cranium stages see
  the accepted views.
- With `CC_VIEW_ROUTING=off` the stage measures each view's pose itself, with the same observer and no SCRFD.

**Unchanged:**
- the `--left`/`--right` profile validation;
- the MICA prior and its weight;
- `CC_PRIOR_YAW_GAIN`;
- phase-3 rejection;
- the rig, UVs, PhotoMatchFLAME, hair, beard, ears and export.

## F. Variants

| Variant | What | Tag |
|---|---|---|
| A | front only (phase-3 build) | `U_p3D` / `U_yg4` |
| B | front + true profiles (existing Stage 2b silhouettes) | `MV_p2default` |
| C | front + ±40° landmarks, no visibility (τ = −1, whole contour), λ = 1 | `p4C` (development only) |
| D | C + visibility (normals τ = 0.15, near-side contour), λ = 1 | `p4D` |
| E | D + silhouettes: ±40° views plus the true-profile silhouettes, λ = 0.25 | `p4F` (5 subjects with profiles) |
| F | selected: D at λ = 0.25 (frozen on development subjects) | `p4L25` (development), `p4cand` (held out) |

**Protocol.**
- Subjects were split before tuning: development = ScanStore and LPS; held out = Keller, Washington (plaster),
  Lincoln (Volk), Lincoln (Mills) and Washington (marble).
- λ, τ, contour mode and landmark set were chosen on the development subjects only. Then F was frozen and run once on
  the held-out subjects, at ±40°, ±20°, +40° only and −40° only.
- Statistics are per subject, not per view: one number per subject and configuration, with a bootstrap over held-out
  subjects.

**Exact synthetic landmarks** (no detector, `tests/test_aux_views.py`), a known identity seen from 0° and 35°:
- the 3D landmark error is < 0.6× that of front-only;
- the fitted yaw is within 1° of the truth;
- the reprojection error is < 1 px.

The mechanism works when the landmarks are consistent.

## G. Results

Errors are face-region surface errors in mm (scan to fitted head, similarity-aligned, closest point). "Δ" is the
change against variant A on the same subject.

### G1. Development (used for tuning)

| Configuration | ScanStore (A 0.982) | LPS (A 1.308) |
|---|---|---|
| C ±40 λ1, no visibility | 1.173 | 1.245 |
| D ±40 λ1 | 1.124 | 1.249 |
| D ±40 λ1, contour none | 1.149 | 1.258 |
| D ±40 λ0.5 | 1.001 | 1.157 |
| D ±40 λ0.5, inner landmarks only | 1.003 | 1.260 |
| **F: D ±40 λ0.25** | **0.981** | **1.249** |
| D ±20 λ1 | 1.097 | 1.128 |
| D ±20 λ0.25 | 0.986 | 1.276 |
| D +40 only λ0.25 | 0.983 | 1.289 |

- Visibility (D vs C) helps ScanStore by 0.05 mm and leaves LPS unchanged (+0.004 mm).
- The weight dominates. At λ = 1 the extra views hurt ScanStore (+0.14 mm) and help LPS (−0.06 mm). At λ = 0.25 they help LPS by 0.06 mm and
  leave ScanStore unchanged.
- No setting helped both development subjects by more than a few hundredths of a mm without hurting at another yaw.
  λ = 0.25 was chosen because it was never worse than +0.004 mm on development.

### G2. Held out (F frozen)

| Subject | A | F ±40 | F ±20 | F +40 | F −40 | D ±40 λ1 |
|---|---|---|---|---|---|---|
| Keller | 1.715 | 1.748 | 1.715 | 1.727 | 1.736 | 2.006 |
| Washington (plaster) | 1.220 | 1.218 | 1.219 | 1.218 | 1.220 | 1.189 |
| Lincoln (Volk) | 1.276 | 1.275 | 1.273 | 1.276 | 1.273 | 1.401 |
| Lincoln (Mills) | 3.566 | 3.544 | 3.534 | 3.566 | 3.544 | 3.433 |
| Washington (marble) | 1.330 | 1.323 | 1.323 | 1.330 | 1.323 | 1.274 |
| **mean Δ** | | **+0.000** | **−0.009** | +0.002 | −0.002 | +0.039 |
| 95 % CI (subject bootstrap) | | −0.014 … +0.018 | −0.021 … −0.001 | −0.001 … +0.007 | −0.015 … +0.011 | −0.082 … +0.188 |
| better / 5 | | 4 | 4 | 2 | 3 | 3 |

**Per region (F ±40, held out).** Forehead, central face, cheeks and chin/jaw each change by at most ±0.08 mm, with
no consistent sign. Median and p95 track the mean.

Interpretation:
- **F ±20.** Its interval excludes zero, but the effect is 0.009 mm on 1.2–3.6 mm errors, from 5 subjects, and with
  Keller unchanged. That is not a meaningful geometry improvement and does not justify an accuracy claim.
- **D at λ = 1** helps three subjects by up to 0.13 mm and hurts two by up to 0.29 mm. Without ground truth the gate
  cannot tell which case it is in.

### G3. Camera pose (independent check)

The fitted camera yaw of each extra view was compared with the known render yaw (head offset from
`bench/head_offset.json`, 27 views, 7 subjects):

| | mean abs error | median | max |
|---|---|---|---|
| Stage 2d fitted camera | **3.0°** | 2.1° | 9.6° |
| photo check (MediaPipe rigid pose) | 4.1° | | |

- **Relative yaw between a subject's two extra views** (the head offset cancels): within 1–4° for ScanStore and LPS.
  On the four statues it is consistently too small: −3 to −16° at ±40°, and −1 to −8° at ±20°. The fitted head turns
  less than the camera did, which is consistent with the landmark drift in section B (the far-side points compress
  toward the midline).
- **Reprojection** of accepted views: visible-landmark RMS 0.056–0.074 of the eye distance (mean), at most 0.094.
- **Front landmark RMS** after the stage: at most +1.7 % (D) and unchanged (F).
- **Gate.** It refused 2 of 9 held-out ±40° views (Washington plaster −40: fitted yaw +63°, high-yaw; Washington marble
  +40: RMS over the limit).
- **Departure from the MICA prior.** The extra views move the shape 0.03–0.18 mm RMS further from the prior (fit
  departure 0.64–1.19 → 0.68–1.37 mm). The identity does move; it just does not move consistently toward the scan.

### G4. Profiles together with extra views (E vs B)

| Subject | A | B (profiles) | E (profiles + ±40 at λ0.25) |
|---|---|---|---|
| ScanStore | 0.982 | 1.000 | 0.961 |
| LPS | 1.308 | 1.249 | 1.231 |
| Keller | 1.715 | 1.432 | 1.457 |
| Washington (plaster) | 1.220 | 1.137 | 1.266 |
| Lincoln (Volk) | 1.276 | 1.994 | 1.889 |

True profiles carry far more information than three-quarter landmarks: Keller improves by 0.28 mm with B and 0.26 mm
with E. But the ungated profile stage is unstable: up to +0.72 mm with B and +0.61 mm with E (both Lincoln Volk).
Adding the extra views changes which subjects it breaks without making it safe. E beats B on 3 of 5 subjects and is
worse on 2, by up to 0.13 mm. Neither is promoted. Phase 5 stabilised Stage 2b with a quality gate:
[profile-gate.md](profile-gate.md).

### G5. Same-person check (investigated, not integrated)

Setup: MICA's ArcFace trunk, already loaded for the identity prior. Each render was compared with every subject's front
render by cosine similarity (35 images; `p4_same_person.py`).

| Pair | n | cosine |
|---|---|---|
| same scan, another view (0 → ±20, ±40) | 28 | 0.573–0.856 (mean 0.716) |
| same person, different scan (Lincoln ×2, Washington ×2) | 16 | 0.268–0.666 |
| different person | 152 | −0.131–0.357 (mean 0.111) |

- **Within one capture:** a threshold around 0.45 would separate a genuine extra view from a different person here.
- **Across captures of the same person** (two sculptures of Washington) it overlaps with different people.
- With 5 distinct people the threshold cannot be calibrated, and the check would add an ArcFace model load to every
  aux build that runs without the identity prior.

Not integrated. Until it is calibrated, a different person given as `--aux-view` is caught only indirectly, by the
reprojection and yaw gate.

## H. Regression and safety

- **Front-only builds are byte-identical** to the phase-3 output: `flame_neutral.npy` max |ΔV| = 0, identical bytes,
  for ScanStore front, Washington (plaster) front and Keller at +40° as the front photo.
- **Profile builds (B):** max |ΔV| = 1.0e-7 m against their phase-2 build (float noise).
- **No ground truth at runtime.** The gate reads only the build's own landmark fits and the photo check's observed
  yaw.
- **Failure modes fall back** to the front-only fit with a reason: a crash inside the stage (found and fixed during
  held-out runs: dropping one of two views raised), a gated view, no face, or a profile given as an extra view.
- **Persistence.** An aux build (Keller, two accepted views) passes the native PhotoMatchFLAME and fresh-process
  save/reload test, 13/13: Neutral reload matches the original neutral geometry, and PhotoMatch state does not leak.
- **Native.** The editor's own `photo.build` does not pass extra views, so its builds are unchanged. No editor UI was
  added.
- **No real-photo validation.** The private photo set has fronts, profiles and backs but no three-quarter views. No
  private photo was used or committed.

## I. Performance

- **Stage 2d:** 0.5–2.2 s for one or two views, including MediaPipe per view.
- **Builds:** 43–50 s against 44–49 s front-only. Peak memory 1.59 GB against 1.53 GB.
- **Profile + aux builds:** 46–72 s, 1.65 GB.

All runs were sequential under `pipeline/safe_run.sh`, with 2 BLAS threads.

## J. Default and promotion

- `--aux-view` is opt-in, with `CC_AUX_LAMBDA = 0.25` as the default (the frozen F setting).
- Builds without `--aux-view` are unaffected.
- The front-only path, PRIOR_WEIGHT, `CC_PRIOR_YAW_GAIN` and the profile stage are unchanged.
- Research switches: `CC_AUX_TAU`, `CC_AUX_CONTOUR=near|all|none`, `CC_AUX_SET=all|inner`, `CC_AUX_GATE=on|off`,
  `CC_AUX_MAX_RMS_IOD`.

## K. Tests

`tests/test_aux_views.py`, 8 tests, plus the phase-3 suite (71 passed + 7 subtests in total):
- two cameras on one known identity: identity and camera recovered;
- yaw sign, camera distance, mirroring;
- perspective identical to the builder's projection;
- far-side occlusion: hidden landmarks cannot drag the identity, and corrupting them has no effect when masked;
- per-view expression stays out of the shared identity;
- the builder gate drops an inconsistent view and keeps the front fit;
- `CC_VIEW_ROUTING=off`: the stage observes the pose itself and accepts a consistent 30° view;
- the photo check's `aux` slot accepts any face view but a profile, refuses a profile toward its side slot, and leaves
  the side slots unchanged.

Already covered by existing tests: front-only unchanged (byte identity, section H), missing MICA weights and
segmentation fallbacks (phase 1–3 tests), PhotoMatchFLAME and native save/reload (section H). Disabling the gate
(`CC_AUX_GATE=off`) fails the gate test.

## L. Limitations

- Landmark-only extra views are limited by detector view-inconsistency (section B). A real improvement needs
  view-consistent evidence:
  - dense correspondence or photometric terms;
  - a learned multi-view identity estimator;
  - a detector trained for turned faces.
- Seven scanned subjects (5 people). Two are statues seen through two sculptures each, all rendered under one
  lighting setup. There are no real three-quarter photos with ground truth.
- No silhouette term for three-quarter views. Silhouette evidence exists only through the profile path (E).
- No same-person gate (section G5).
- The profile stage remains ungated and is the largest source of variance.

## M. Reproduce

From `recon_research/`, sequentially, each build under
`FB_MEM_MAX=2300M ../CharacterCreator/pipeline/safe_run.sh`:

```
../venv/bin/python src/run_variants.py bench/runs AUX_p40-m40 --subjects <s> --views front --tag <t> --env CC_AUX_LAMBDA=0.25
../venv/bin/python src/run_variants.py bench/runs AUX_p40-m40-L-R --subjects <s> --views front --tag p4F --env CC_AUX_LAMBDA=0.25
../venv/bin/python src/p4_summary.py bench/p4_summary.json AUX_p40-m40_p4cand,AUX_p20-m20_p4cand,...
../venv/bin/python src/p4_lmk_consistency.py           # section B
../venv/bin/python src/p4_same_person.py bench/p4_same_person.json   # section G5
```

Builder usage:

```
python pipeline/photo_to_character.py --front front.jpg --aux-view left_3q.jpg --aux-view right_3q.jpg --out out/
```

Accepted and refused views, with reasons, are listed under `aux_views` and `photo_views` in `character_meta.json`.
