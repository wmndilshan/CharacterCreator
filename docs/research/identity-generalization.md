# Phase 2: does the MICA-guided reconstruction generalise, and does it keep identity?

Base: `9efbe87` (MICA prior, weight 4; jaw fit auto; front parse off) on `feature/deca-guided-face-detail`.
Research code and outputs live outside the repository (`../recon_research/`: `si_scans.py`, `alpha_test.py`,
`bias_test.py`, `detect_study.py`, `p2_summary.py`, `synth_yaw_summary.py`; results under `bench/`).
Builds used `--ears flame --scan-detail off --gender auto`. Hardware: i5-2400, 4 cores, 7.7 GB RAM, no CUDA.

## Verdict: MEASURABLE_MULTI_SUBJECT_IDENTITY_ADVANCE (with limitations)

1. **The MICA prior generalises to identities it was never tuned on.** On 3 new real-scan identities plus the earlier
   held-out one, it beats the legacy fit on every identity and every view. Subject-level mean: 2.07 → 1.40 mm.
2. **It does not collapse faces toward the mean.** The legacy builder's larger "distinctiveness" is mostly a method
   offset shared by every person. Measured against scan ground truth, legacy faces are worse than the plain FLAME
   mean face.
3. **One defect was found and corrected.** As the head turns, the 2D landmarks degrade and the landmark fit drags the
   identity away from the learned estimate. The prior weight now grows with head yaw (`CC_PRIOR_YAW_GAIN`, default 4).
   Results:
   - 3 of 3 new identities improve (−0.10 mm, bootstrap CI [−0.13, −0.08]);
   - real profile photos fitted as front photos move 2.1–2.6 → 0.8–1.2 mm from the person's identity;
   - frontal photos are unchanged.
4. **One held-out identity regresses.** LeePerrySmith gets worse by 0.12 mm (still better than MICA alone and than
   legacy). See *Failure analysis*.

## A. Repository and assets

- **Repository:** HEAD was `9efbe87` with only the pre-existing `.gitignore` and `tests/test_rig_cache.py` changes,
  which are left unstaged.
- **Where MICA is loaded from:** the assets resolve through `pipeline/cc_paths.py` to
  `../CharacterCreatorAssets/assets/external/mica/{src,mica.tar,scrfd_10g_bnkps.onnx}`. Runtime provenance is
  confirmed by every default build's `identity_prior.used = true` and its recorded sha256.

## B. Reproduction of 9efbe87

The default builder, with no flags, reproduced the accepted numbers exactly:

| Case | Error (mm) |
|---|---|
| ScanStore front | 0.982 |
| ScanStore −20° | 0.984 |
| LPS front | 1.308 |
| LPS −20° | 1.091 |

The legacy configuration (`CC_IDENTITY_PRIOR=off CC_JAW_FIT=off`) reproduces the original builder exactly (for
example ScanStore 1.463 / 1.691 / 1.575).

## C. Data and evaluation integrity

| Identity | Ground truth | Role | Source / licence |
|---|---|---|---|
| ScanStore female | real head scan, metric | dev (prior weight chosen here in phase 1; yaw gain checked here) | 3D Scan Store sample |
| LeePerrySmith | real head scan, closed eyes | held out (seen in phase-1 reporting) | three.js example asset |
| Lincoln 1860 (Volk) | life mask (plaster cast of the living face) | held out, new | Smithsonian NPG.71.24, CC0 |
| Helen Keller | plaster head (NPG.75.16) | held out, new | Smithsonian, CC0 |
| Washington (plaster) | portrait bust (NPG.78.1) | held out, new | Smithsonian, CC0 |
| Lincoln 1865 (Mills) | life mask, **bearded**: chin/jaw ground truth is sculpted beard | secondary, not pooled | Smithsonian, CC0 |
| Washington (marble) | second sculpture of a primary identity | secondary, not pooled | Smithsonian, CC0 |

- **Registration-gated datasets.** NoW, Headspace/REALY, Stirling-ESRC, H3DS and FaceScape all need registration or a
  signed licence. They were not accessed.
- **Rendering of the new scans.** They are rendered *material-neutral*: uniform skin albedo, the same camera model and
  views as phase 1, front and ±20/±40° yaw, at 1024 px. Busts are sculptures (an artist's rendition), not casts.
  Hayes (full beard) and an equestrian Jackson statue were excluded.
- **Leakage.** None of these identities is in MICA's 3D training sets (FaceWarehouse, LYHM, Stirling, D3DFACS, Florence,
  BU-3DFE, FRGC, BP4D, FaceScape). Whether ArcFace's photo training set contains Lincoln, Keller or Washington is
  **unknown**; all three are public figures.
- **Scale and alignment.** All new scans are similarity-aligned. Their native units are mixed (mm, m, inches), so
  errors are expressed in template-equivalent mm.
- **Unit of generalisation.** It is the identity. Views are averaged per identity first; confidence intervals are
  bootstrap intervals over identities.
- **Synthetic development set.** 6 new random FLAME identities (seeds 200–205, unrelated to the jaw set) at yaw 0, ±20,
  ±40 and ±60°, with exact per-vertex ground truth. It is used only for choosing among candidates.

## D. Identity distinctiveness vs mean-face collapse

**Deviation scaled by α, against ground truth.** Each reconstruction's deviation from the FLAME mean face was scaled by
α, and the scan error was measured as α varies (`alpha_test.py`). The error at α = 0 is the plain mean face.

- **Legacy:** worse than the mean face on every subject tested. ScanStore front 1.475 vs 1.081 mm; Keller front
  2.490 vs 2.085; Washington front 1.853 vs 1.178. Its best α is ≤ 0.7, and negative for Keller.
- **MICA and the default fit:**
  - on ScanStore and LPS, best α is 0.5–0.78 (a little noise shrinks away);
  - on the new identities, best α is 1.0–2.1, i.e. slightly *under*-distinct, most of all Keller.
  - There is no systematic collapse, and no evidence that a global rescaling would help.

**Method offset vs person-specific signal** (5 identities × 5 views, `bias_test.py`):

| | Distance from mean (mm) | Share common to all people | Same-person cos | Different-person cos | Nearest-neighbour identification |
|---|---|---|---|---|---|
| Legacy | 2.85 | **0.53** | 0.20 | −0.09 | 0.64 |
| Default (9efbe87) | 1.64 | 0.33 | 0.60 | −0.17 | **1.00** |
| MICA alone | 1.59 | 0.25 | 0.76 | −0.19 | 1.00 |

**Real photos (face5, 10 front photos of one person).**

| | Spread (mm) | Distinctiveness (mm) |
|---|---|---|
| Legacy | 0.23 | 3.23 |
| Default | 0.26 | 1.33 |
| MICA | 0.28 | 1.33 |

- Every method is consistent here. Legacy's extra distinctiveness aligns with its own method offset from the scan set
  (cos +0.54). The default's deviation is orthogonal to its offset (cos +0.02).
- The phase-1 claim that "spread halves" came from two profile images (see E) and is corrected in
  `identity-accuracy.md`.
- With only one real person and no 3D ground truth, this set cannot show between-person discrimination.

## E. Detection failures

The face5 "three-quarter" crops are **side profiles**: every sheet is front / right profile / left profile / back.
There is no three-quarter view, so the phase-1 count of "8 of 10 three-quarter crops" was a labelling error.

Detection on renders with known yaw and on the face5 crops (`detect_study.py`):

| Views | MediaPipe (builder) | SCRFD (prior) | Landmark error vs anatomical points, median / IOD (contour, brows, eyes) |
|---|---|---|---|
| 0° | 7/7 | 7/7 | (reference) |
| ±20° | 14/14 | 14/14 | 0.054, 0.032, 0.024 |
| ±40° | 13/14 (bearded Mills +40°) | 14/14 | 0.154, 0.064, 0.075 |
| ±90° renders | 0/10 | 10/10 | — |
| face5 profiles | 2/10 | 10/10 | — |

The two profiles MediaPipe accepted were fitted as frontal faces (fitted yaw 66–70°) without any warning. Their neutral
identity landed 2.1–2.6 mm from the same person's front-photo identity (legacy 5.1–5.5 mm), against a 0.26 mm spread
between front photos.

## F. Prior and fitting experiments

All candidates were **selected on development data only**: ScanStore (5 views) and the 42 synthetic images. They were
evaluated once on the held-out identities.

| Candidate | ScanStore (mean of 5 views) | Synthetic, all yaws (Δ vs default) | ±60° synthetic | Decision |
|---|---|---|---|---|
| Default (9efbe87) | 1.054 | — | 2.703 / 2.943 | baseline |
| MICA alone | 1.021 | −0.058 | 2.329 / 2.480 | reference |
| Landmark visibility weighting (normal·view ratio) | 1.008 | −0.034 (≤40°: +0.009) | 2.500 / 2.863 | rejected |
| **Yaw-scaled prior weight, gain 4** | **0.989** | **−0.122** (≤40°: +0.004) | **2.317 / 2.452** | **selected** |

The mechanism behind the selected candidate:
- the fit's departure from the MICA estimate grows with yaw, from 0.7–1.1 mm at front to 2.3–5.2 mm at 40°;
- the damage concentrates in the forehead and cheeks at 40° (Keller −40° forehead: 2.26 mm vs 1.46 for MICA alone);
- this coincides with the 3× growth in landmark error between 20° and 40°.

The gain was fixed at 4 when the candidate was specified and was not tuned afterwards.

## G. Front parsing and the cranium stage (with the prior)

ScanStore, 5 views, mean (mm):

| | Mean | Front |
|---|---|---|
| Default (parse off) | 1.054 | 0.982 |
| Parse, face outline only | 1.061 | — |
| Parse + cranium | 1.184 | 1.369 |

A frontal photo cannot measure cranium depth, and the cranium stage still deforms the forehead from ambiguous
silhouette rows. Parsing **remains opt-in** (`CC_FRONT_PARSE=on`). It was not promoted, because there is no evidence of
a gain.

## H. Expression, pose and camera

- **Jaw.** Behaviour is unchanged from phase 1. All scan subjects have closed mouths, so the jaw stays inactive (gate
  0.08), and `jaw_pose_deg` is 0 in every build.
- **Yaw estimation.** The rigid stage underestimates yaw at 40° (fitted 27–36°). This is a camera/landmark ambiguity,
  and it makes the yaw gain conservative.
- **SMIRK and eyelids/gaze.** SMIRK was not run: its checkpoint is a separate Google Drive download, and the
  demonstrated failures were identity-at-yaw, not expression leakage. Eyelid and gaze leakage was not measured in this
  phase.
- **Multi-view (front + both profiles, existing builder path):**

  | Identity | Legacy (mm) | Default (mm) |
  |---|---|---|
  | ScanStore | 1.443 | 1.000 |
  | LPS | 1.984 | 1.249 |
  | Washington | 1.645 | 1.137 |
  | Keller | 1.290 | 1.432 |
  | Lincoln-Volk | 1.633 | 1.994 |

  The Lincoln-Volk result is invalid: a mask has no profile silhouette. The Keller result suggests the fixed prior
  weight can hold back genuine profile evidence. This is an open question, and no change was made.

## I. Implemented correction

`pipeline/photo_to_character.py`:
- **New function:** `prior_yaw_gain(yaw_rad, gain)` returns 1 + gain·sin²(yaw).
- **Where it applies:** after the rigid stage, the identity-prior regulariser is multiplied by it, using the yaw of
  that stage's rotation. It applies only when a learned prior is used.
- **Setting:** `CC_PRIOR_YAW_GAIN`, default 4. Setting it to 0 restores 9efbe87 exactly; verified, ScanStore −40°
  gives 1.100 mm in both cases.
- **Metadata:** `character_meta.json` records `view_weights: {yaw_deg, prior_yaw_gain}`.

Front-photo behaviour is unchanged (gain ≈ 1). Rejected experiment code (visibility weighting) was removed.

## J. Results (held out; similarity-aligned mean surface error, mm)

| Identity | Version | Front | +20° | −20° | +40° | −40° | Mean |
|---|---|---|---|---|---|---|---|
| LPS | 9efbe87 | 1.308 | 1.117 | 1.091 | 0.956 | 0.777 | 1.050 |
| LPS | new | 1.308 | 1.157 | 1.132 | 1.157 | 1.104 | 1.172 |
| Lincoln 1860 | 9efbe87 | 1.276 | 1.436 | 1.285 | 1.481 | 1.430 | 1.382 |
| Lincoln 1860 | new | 1.276 | 1.428 | 1.275 | 1.282 | 1.241 | 1.300 |
| Keller | 9efbe87 | 1.715 | 1.653 | 1.705 | 1.796 | 2.156 | 1.805 |
| Keller | new | 1.715 | 1.615 | 1.694 | 1.483 | 1.861 | 1.674 |
| Washington | 9efbe87 | 1.212 | 1.228 | 1.287 | 1.373 | 1.714 | 1.363 |
| Washington | new | 1.220 | 1.228 | 1.157 | 1.379 | 1.392 | 1.275 |

| Group | Δ new − 9efbe87 | Better identities | 95% bootstrap over identities |
|---|---|---|---|
| New identities (3) | −0.100 | 3/3 | [−0.132, −0.081] |
| All held out (4) | −0.045 | 3/4 | [−0.119, +0.069] |
| All primary (5) | −0.049 | 4/5 | [−0.108, +0.040] |
| Legacy → new, all primary | −0.715 | 5/5 | — |

By view across the 5 primary identities:
- the ±40° error falls from 1.349 / 1.436 to 1.269 / 1.302 mm (MICA alone: 1.262 / 1.270);
- the front view is unchanged (1.299 → 1.300).

Secondary identities: Mills (bearded) 3.365 → 3.397; Washington marble 1.359 → 1.344.

**Failure analysis: LPS.** LPS is the one identity where MICA alone is the weakest estimate (1.219 mm, vs the fit's
1.050). At −40° the phase-1 fit corrected MICA's forehead: forehead error 0.79 vs 1.77 mm for MICA. A stronger prior at
yaw keeps more of MICA's error there (−40°: 0.777 → 1.104). The new result is still better than MICA alone (1.219) and
than legacy (1.802). Confidence in this diagnosis: moderate, from region errors at a single view. A per-image MICA
confidence would be the principled next step; there is no such signal yet.

## K. Native results

The Keller +40° builds (9efbe87 vs new) were adopted with `--from-photo-meta` in the native editor without log errors.
Captures cover neutral front, three-quarter and profile, plus PhotoMatch. The new head is longer and narrower in the
face, matching the slender scan.

`tests/test_photo_persistence.py` on the new build: **13/13**, including a fresh-process neutral reload matching the
original geometry.

The grey patch on the turned-away jaw and small neckline intersections appear in both builds. They are pre-existing
skin-projection and garment behaviour, not geometry changes.

## L. Tests and performance

- **Python suites:** reconstruction-fit, photo-expression, photo-orbit, appearance, face-detail, hair-envelope,
  identity-prior (+3 yaw-gain tests) and photo-observations: **43 passed**, plus 7 subtests.
- **Runtime:** unchanged, with one 3×3 rotation per build. The default build takes 34–38 s; the MICA child process
  takes about 11 s and peaks at 1.07 GB. Builder peak RSS is 1.47–1.49 GB.
- **Operations note:** running three heavy jobs at once (two builders, MICA and an ICP evaluation) froze the 7.7 GB
  machine once. All later runs were sequential.

## M. Limitations and next priority

- **Small, unusual ground-truth set.** Five primary identities, two of them sculptures, rendered without skin texture
  and with closed eyes on life masks. The pooled held-out interval still includes zero; only the new-identity interval
  excludes it.
- **No real photographs with 3D ground truth.** The real-photo evidence covers one person.
- **Profiles are still not usable as front photos.** The correction makes the accidental case much less harmful, but a
  build fitted from a profile still sits about 1 mm from the person's identity, compared with 0.26 mm spread between
  front photos. The builder should detect a profile passed as `--front` (fitted |yaw| > 55°) and route it to
  `--left/--right` or warn.
- **Next scientific priority:** per-image confidence for the learned prior, or a profile-aware multi-view weight.
  Keller and LPS show that a single prior weight cannot be right for every subject, and access to a registered
  benchmark (NoW / REALY) is needed to settle it statistically.
