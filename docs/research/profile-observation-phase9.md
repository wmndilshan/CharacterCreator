# Phase 9: profile observations, camera-constrained fitting and 3D identity

**Verdict: PROFILE_OBSERVATION_ADVANCE_WITH_LIMITATIONS.** The identity part is BASELINE_RETAINED.

- **Observations: an advance.** CharacterCreator can now tell many wrong side-profile points from right ones, and it reports why.
  - On the 13 benchmark side views, wrong required points the fit would use (nasion, pronasale, menton) fall from 15 to 2.
  - Profiles whose required points are all correct rise from 3 to 7.
  - This does not pass the frozen "verified" rule: 2 wrong required points are still accepted.
- **Camera: an advance, with a caveat.** The side-camera prior fixes the side camera without reading any calibration: median yaw error 8.1° → 3.6–4.0°.
  - The benchmark's true sides are exactly at the prior's centre (±90°), so this test favours the prior.
- **Identity: no advance.** No variant beats the baseline's 3D accuracy.
  - Neither better observations nor a better camera turn into lower ground-truth (GT) face error.
  - The Stage 2b profile objective still makes the face worse whenever it actually moves it.
- **Numerics.** E (smoothed silhouette + camera prior) is the most stable profile solve measured so far: it converges from perturbed starts, and its thread spread is at most 1e-4 mm on 20 of 21 rows.
- **Defaults are unchanged.** Every switch is opt-in and off by default. A default build is byte-identical to Phase 5 on all 21 benchmark rows.

## A. What changed

| Piece | File | Switch (default) |
|---|---|---|
| Observation validator, per-point provenance, menton re-derivation | `pipeline/profile_observations.py` | `CC_PROFILE_OBSERVATION_GATE=off\|reject\|correct` (`off`) |
| Side-camera prior relative to the front camera | `pipeline/profile_camera.py` | `CC_PROFILE_CAMERA_PRIOR=on` (off); `CC_PROFILE_CAMERA_PRIOR_SIGMA_DEG` (10) |
| Points validated where alignment.json is read; a rejected profile takes no part in any stage; observation records in `multiview.observations` and `profile_gate.views.<side>.points`; side-camera angles in `multiview.side_cameras` | `pipeline/photo_to_character.py` | follows the switches |
| `profile_status` step `observation_check` (left out), and `profile_outline` when the points pass but no outline is fitted | `pipeline/profile_gate.py` | always (only reachable when the gate is on) |
| 23 deterministic tests | `tests/test_profile_observations.py` (allowlisted) | — |

Two side effects apply only when the gate is on:
- The validator runs before every consumer of the side points: the Stage 1/2 depth ratios, the outline-stage skip, Stage 2b and the cranium stage. A dropped point therefore cannot come back in through another stage.
- The legacy MediaPipe left-profile depth hint (`beta[4]` nudge after Stage 2) is disabled. Otherwise it would bring an examined and rejected profile back into the fit.

## B. Scope, safety, data status

- Branch `feature/deca-guided-face-detail`, continued from 5d4b016. There was no reset, rebase, merge or push. The user's `.gitignore` change stays unstaged.
- `artifacts/photo_builds/studio_photo/` matches its manifest before and after the phase. Every build used its own output directory.
- **Builds.** 7 new variants × 21 rows, plus 2 thread variants × 21 rows, all sequential.
  - Each build ran under systemd-run with a 3–4 GB memory cap, 2 threads by default, and the cached MICA priors in strict mode (`CC_IDENTITY_PRIOR_REQUIRED=1`).
  - Every scored build records the prior coefficient hash and source, the environment, the observation record, the camera-prior provenance and the gate decisions (`recon_research/bench/p9/table.json`).
- **The machine hard-stopped at 21:47 during variant D.**
  - The journal ends with no shutdown sequence, while a docker container was crash-looping and health checks were timing out.
  - Our builds peaked at 1.6 GB.
  - One interrupted run was moved aside (renamed `_interrupted`), not deleted. The queue was resumed one subject per process, under a 3 GB cap, behind a 3 GB free-memory guard.
- **Data status.** All 7 scan subjects have been seen in earlier phases, and the failing views were looked at before the validator was designed. **There is no unseen evaluation in this phase.** The phase-8 dev/eval split is kept only as a label. Protocol, frozen thresholds and revision log: `recon_research/bench/p9/protocol.md`.

## C. How each side-profile point is obtained (audit)

`photo_points.profile_points` uses no neural keypoints. Every side point is a geometric heuristic on the BiSeNet CelebAMask parse, with no confidence attached.

| Point | Rule | Source class |
|---|---|---|
| pronasale | most forward face-label pixel within the NOSE label's row span. **With no NOSE label, the span silently becomes the whole face.** | parse heuristic, with a silent fallback |
| nasion / glabella | argmin / argmax of the forward contour above the tip | parse heuristic |
| subnasale, stomion | argmin below the tip, or inside the lip spans | parse heuristic; lip fallbacks when lip labels are missing |
| upper / lower lip | lip-label extremes, else fixed fractions | parse heuristic, or interpolated |
| menton | **lowest face-label pixel in the front third** | parse heuristic |
| pogonion, mentolabial | contour extremes near the chin | parse heuristic |
| ear_top / ear_bottom / tragus | extremes of the ear labels | parse heuristic, on any ear-label pixels |
| apex, skull_back, nape, forehead, gonion | head-mask extremes | parse heuristic (not validated) |

The FLAME correspondences in Stage 2b are fixed landmark ids. nasion=27, pronasale=30, subnasale=33, upper_lip=51, lower_lip=57, menton=8 and stomion=62/66 are projected through the side camera.

## D. Why the points fail (benchmark audit)

Ground truth (GT) for the points comes from the scans' 68 landmarks projected with the exact render camera. The projection was checked against the per-pixel position maps: median error 0.71 px. A point is wrong when it is more than 0.15 h from the GT, where h is the GT nasion-to-menton height.

Two notes on the GT:
- iBUG 27 is the top of the bridge, about 0.10 h above the soft-tissue nasion the parser looks for. A threshold of 0.15 h absorbs that definitional difference.
- No scan has ear landmarks. iBUG 0/16 project onto the temple, so **the ear points are not scored**.

**34 of 91 midline points (37 %) were wrong.** Only 3 of 13 views had all three required points right. The failure mechanisms:

1. **No nose label (washington_marble left, washington_plaster right).** The nose span falls back to the whole face.
   - Marble: pronasale on the brow, nasion and glabella in the hair at the top crop, ear points on a 4-pixel ear blob on the chin. Errors 0.66–1.31 h.
   - Plaster right: every point collapses onto the chin.
2. **Skin labelled hat/hair (lincoln_mills left).** The beard and cheek carry the hat label, so the face-label contour has deep notches. The argmin searches put the nasion 0.68 h and the stomion 0.75 h behind the real outline.
3. **Menton under the jaw or in the neck (7 of 13 views).** The jaw and neck carry the skin label, so the "lowest face pixel" is under the chin. It is 0.77 h off on lps left, where it lands in the neck.
4. **Lip points collapse onto the chin when the lip labels are missing (lincoln_volk right).**

All four share one cause: the contour and spans come from semantic labels, and missing or wrong labels trigger silent fallbacks. Nothing is special-cased by subject or file name.

## E. Validator design and provenance

`profile_observations.validate(parse, points)` checks each point against evidence that does not come from the point itself:

- **Label evidence.** Nose points need a nose label that is more than a speck. Lip points need lip labels. The pronasale must lie within 0.06 h of a nose pixel.
- **Outline agreement.** A point may sit at most 0.06 h behind the foreground outline of its row. The outline is any non-background, non-cloth label, so mislabelled skin still counts as head.
- **Order and population proportions** of the profile, measured from the detector's nasion.
- **Nose protrusion.** The pronasale is ahead of the nasion and the subnasale, and is the local front of the outline.
- **Facing.** The facial-feature labels and the pronasale must agree on which way the head faces.
- **Scale.** Eye/brow-to-lip label height divided by nasion-menton.
- **Ears.** The point is on an ear-sized ear component, at least 0.25 h behind the face, at a plausible height.

What happens on failure:
- A failing nasion, pronasale or menton, or a failed facing, scale or protrusion check, **rejects the whole profile**. The view then takes no part in any stage, and the status reports `left_out` / `observation_check` with the reason.
- Any other failing point is **dropped**: it gets no residual term.

Each point carries a status (accepted, rejected or unvalidated), its source, the checks it passed, the reason for any failure, and `confidence: "unavailable (uncalibrated)"`. No probability is invented.

**Correction path (`correct`).** `rederive_menton` takes the menton from the head outline.
- The pogonion is the most forward outline point just below the lower lip. The menton is the first outline row below it that has retreated 0.10 h_est, where the chin turns into its underside.
- h_est comes from the nasion-to-lip height, so it never depends on the menton itself.
- When the outline never retreats (neck or cloth hidden, or cropped), the menton is kept and the usual checks apply.

**Disclosure: the validator was revised twice after its first scoring** (protocol revision log).
- R1 fixed a design bug: on bald heads and statues the skin label covers the cranium and neck, so the first facing, scale and area checks were invalid.
- R2 shifted the proportion bands to the detector's nasion convention.
- The correction rule R3 was designed after seeing the menton failures.

All of this is dev work on seen data.

## F. Validator accuracy against GT points (13 side views, 91 midline points)

| Mode | correct kept | correct dropped | wrong kept | wrong dropped | wrong required points kept | profiles accepted | accepted with all required points right |
|---|---|---|---|---|---|---|---|
| off (baseline) | 57 | 0 | 34 | 0 | 15 | 13 | 3 |
| reject | 23 | 34 | 2 | 32 | 2 | 4 | 2 |
| **correct** | 47 | 15 | 3 | 26 | **2** | 9 | **7** |

In `correct` mode, errors are measured at the corrected menton. That changes which points count as wrong: 29 wrong instead of 34.

- `correct` drops 90 % of the wrong points and loses 24 % of the right ones, mostly lip points on heads with no lip labels.
- Two wrong required points are still accepted:
  - lincoln_mills right: menton 0.23 h off, beard;
  - lps right: nasion 0.15 h off, at the threshold.
- The frozen rule required zero such points, so the validator is **not verified**.

The correction itself, as menton error before → after:
- scanstore 0.08 / 0.19 → 0.01 / 0.01;
- lps 0.77 / 0.47 → 0.04 / 0.02;
- volk left 0.25 → 0.02;
- plaster left 0.25 → 0.02;
- mills right 0.33 → 0.23;
- keller 0.07 / 0.12 → 0.12 / 0.10;
- no retreat found on volk right and mills left.

Data: `recon_research/bench/p9/point_gt.json`, `validator_score.json`.

## G. Correction versus rejection, in 3D

| Variant | settings | mean GT error, mm (21 rows) | Δ vs A | subjects improved | subjects worse > 0.02 mm | profiles used |
|---|---|---|---|---|---|---|
| A | baseline (row), current code | 1.5701 | — | — | — | 22 |
| Cr | row + validation `reject` | 1.6163 | +0.046 | 1/7 | 4 | 8 |
| C | row + validation `correct` | 1.5944 | +0.024 | 0/7 | 3 | 18 |

Better observations make the 3D result *worse*, for two measured reasons:
1. **A rejected profile is not neutral.** Without a side view, the build follows the documented front-only path, and that path runs the front outline stage (2a), which Phase 6 found harmful.
   - washington_marble left: A's Stage 2b moved the face 0.0 mm (it stalled), yet A scores 1.333 mm against 1.352 mm front-only.
   - lincoln_volk right: the profile with wrong points still beat front-only, 1.258 vs 1.364 mm.
   - So on this benchmark a supplied profile helps mostly by its presence, not by the points it fits.
2. **Right points let the profile objective move the face, and moving it hurts.** keller's points were already right. Correcting its menton made Stage 2b move the face further (0.26 → 0.41 mm RMS on L) and made it worse (+0.04 to +0.10 mm).
   - This is Phase 8's finding again: the baseline is protected by stalling, and the profile objective does not improve identity when it converges.

## H. Camera observability and the front-informed prior

**Observability.** Jacobian at the Stage 2b solution, camera columns in physical units, after projecting out every identity coefficient: keller left, variant D vs F (`recon_research/bench/p9/observe/`).

| | yaw error | sensitivity to 1° yaw, given the shape | smallest singular value | condition |
|---|---|---|---|---|
| no prior (D) | 15.9° | 3.4 px | 0.475 | 25 |
| prior (F) | 2.6° | 1.4 px at the new solution, plus the prior's own 0.8 px/° | 0.788 | 16 |

At the true pose the silhouette barely constrains yaw. The fit without the prior sat 15.9° off.

**Side-camera error over every used view** (`bench/p9/camera_errors.json`). Truth is exactly ±90° yaw and 0° pitch. Compared by magnitude, since the sign conventions differ.

| | A row | C row+val | D smooth+val | E smooth+prior | F smooth+val+prior | H row+prior |
|---|---|---|---|---|---|---|
| median yaw error | 8.1° | 21.9° | 21.2° | **3.6°** | 6.2° | 4.0° |
| max yaw error | 41° | 60° | 61° | 29° | 35° | 35° |
| median pitch | 5.7° | 12.3° | 8.1° | 4.8° | 6.3° | 5.2° |

- Validation alone makes the cameras *worse*. Dropped lip points (no lip labels) remove the constraints that held the camera.
- The prior repairs this, and it uses no calibration and no render camera.
- **Caveat:** the benchmark's sides are exactly at the prior's centre. Off-nominal captures (for example 75° yaw or 8° pitch) were not rendered, so robustness to a wrong centre is **not shown**.

## I. 3D identity: all variants (GT surface error, mm; Δ vs A averaged over 21 rows)

| Variant | mean | Δ | forehead | nose | eye sockets* | central | cheeks | mouth | jaw | chin | p95 | improved | worse > 0.02 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| A row (baseline) | 1.570 | — | | | | | | | | | | | |
| B smooth_anat (P8) | 1.590 | +0.020 | +0.032 | +0.015 | +0.035 | +0.015 | +0.024 | +0.010 | +0.004 | +0.025 | +0.052 | 2/7 | 2 |
| C row + val | 1.594 | +0.024 | +0.015 | +0.055 | +0.019 | +0.011 | +0.051 | +0.034 | +0.026 | −0.018 | +0.051 | 0/7 | 3 |
| Cr row + reject | 1.616 | +0.046 | +0.051 | +0.019 | +0.014 | +0.023 | +0.071 | +0.103 | +0.120 | +0.020 | +0.095 | 1/7 | 4 |
| D smooth + val | 1.595 | +0.025 | +0.020 | +0.061 | +0.023 | +0.010 | +0.050 | +0.029 | +0.030 | −0.020 | +0.057 | 0/7 | 4 |
| E smooth + prior | 1.580 | +0.010 | +0.014 | −0.011 | +0.033 | +0.016 | +0.028 | −0.021 | +0.010 | −0.008 | +0.001 | 4/7 | 1 |
| F smooth + val + prior | 1.593 | +0.022 | +0.020 | +0.035 | +0.015 | +0.008 | +0.045 | +0.026 | +0.039 | −0.009 | +0.052 | 2/7 | 3 |
| H row + prior | 1.577 | +0.007 | +0.001 | −0.002 | +0.012 | +0.008 | +0.012 | −0.001 | +0.010 | +0.005 | +0.020 | 2/7 | 1 |

\* The eye-socket region is scored on 6 subjects: the scanstore scan has open eye holes.

Per-subject Δ (mm) for the two closest variants:

| | scanstore | lps | lincoln_volk | lincoln_mills | keller | washington_plaster | washington_marble |
|---|---|---|---|---|---|---|---|
| E | −0.013 | −0.005 | +0.013 | **+0.060** | −0.001 | −0.003 | +0.016 |
| H | −0.007 | +0.013 | +0.011 | **+0.037** | +0.002 | −0.009 | 0.000 |

- G ("best + gate"): the candidate gate is on in every variant, and no variant meets the frozen advance rule (at least 5/7 improved, no subject worse by more than 0.02 mm). G is therefore A.
- Every |Δ| is near or below the baseline's own start-noise (0.03–0.06 mm per row, Phase 8).
- The camera prior reduces the smoothed term's harm (B +0.020 → E +0.010; marble +0.081 → +0.016) but does not make it useful.
- **No native/editor verification was run, because no candidate qualified.**

## J. Numerical stability

**Threads** (`recon_research/bench/p9/thread_spread.json`). Maximum face-vertex spread of the final head across 1, 2 and 4 threads, for variant E against the accepted baseline (p7t1 / p5G2 / p7t4):

| | rows ≤ 1e-4 mm | rows above |
|---|---|---|
| A (baseline) | 18/21 | volk L 0.95 mm, plaster L and L-R 0.22 mm |
| E (smooth + prior) | 20/21 | mills L 0.84 mm (the profile with the worst automatic points: at 4 threads its camera-check residual is 0.301 face heights against the 0.30 limit, so it is left out, while at 1 and 2 threads it is used; a threshold flip, not solver drift) |

**Start perturbations** (`recon_research/bench/p9/probe/`; the Stage 2b objective re-solved from x0 + 1e-3 relative noise, 3 seeds, 4 views):

| | face change vs unperturbed | GT mean change | solver stop |
|---|---|---|---|
| A | 0.03–0.42 mm | up to 0.009 mm | 3 (xtol: stalls) on 12/12 |
| E | < 0.0005 mm on 12/12 | 0 | 2 (ftol: converged) on 12/12 |

E is the most numerically stable profile solve measured so far. That stability does not make it more accurate (section I).

## K. Independent evaluation

**NO_FRESH_UNSEEN_SCAN_VALIDATION.** A bounded search on 2026-12-22 found no ungated, real-person head scan with landmarks.
- The Ten24 / 3D Scan Store heads need an account and are licensed for non-commercial use only.
- Pixel-Face, Texas 3DFRD and FIDENTIS need signed agreements. Registration and access restrictions were not bypassed.
- A CC0 Michelangelo David bust (SMK) exists, but it is a statue (the failure-prone class seen here), has no landmarks, and would need a new loader plus manual annotation. Listed as a candidate for a future phase.

## L. Tests

`tests/test_profile_observations.py` has 23 tests and is added to the conftest allowlist and `docs/testing.md`. Its synthetic right-facing parse covers:

- a valid profile with full provenance;
- determinism;
- no nose label;
- no feature labels;
- a required point behind the outline (profile rejected);
- an optional point behind the outline (dropped only);
- a menton in the neck;
- missing lip labels;
- an ear blob on the chin;
- a pronasale on the hair side;
- a missing parse or missing required points;
- the menton re-derivation, and its no-retreat refusal;
- `observe` in all three modes;
- the default-off switches and an invalid mode;
- `profile_status` for a rejected profile, for points without an outline, and for a used profile;
- the camera prior: zero at nominal for any front pose, 1σ = f_scale, `log_so3` against OpenCV, relative angles, provenance.

The full allowlisted suite ran after the builds finished: see the commit message.

## M. Reproduction

```
# research builds (recon_research/)
bench/p9/queue_variants.sh, queue_resume.sh, queue_threads.sh, queue_perturb.sh
src/p9_point_gt.py bench/p9/point_gt.json          # GT profile points (offline)
src/p9_validator_score.py bench/p9/validator_score.json
src/p9_table.py bench/p9/table.json A=p9A,B=p8B,C=p9C,Cr=p9Cr,D=p9D,E=p9E,F=p9F,H=p9H
src/p9_observe.py <subject> <L|R|LR> <out> KEY=VAL...
src/p9_threads.py
```

To use the switches in a build: `CC_PROFILE_OBSERVATION_GATE=correct` and/or `CC_PROFILE_CAMERA_PRIOR=on`, with `CC_IDENTITY_PRIOR_REQUIRED=1` for research runs.

## N. Limitations and next steps

- The validator's checks are necessary, not sufficient. It cannot certify a point. Its thresholds were revised on seen data, and nothing was evaluated on unseen data.
- The ear points have no GT and are reported, not scored.
- The camera prior was tested only where its centre is exactly right.
- **The main finding for the next phase:** profile *observations* are not what limits 3D identity on this benchmark.
  - The profile objective itself (FLAME midline against a parsed outline, with a free orthographic camera) does not improve the face when it converges.
  - The front-only fallback (outline stage 2a) is worse than keeping even a badly observed profile.
  - Next steps:
    - separate "profile present" (skip stage 2a) from "profile fitted";
    - measure the profile objective's bias with GT-perfect points and the GT camera, offline, to see whether the objective can help at all before improving its inputs further.
